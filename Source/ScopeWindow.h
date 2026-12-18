#pragma once

// The XY scope as a component (ScopeDisplay) and as a pop-out window (ScopeWindow): resizable, can stay on top, and can switch to a
// transparent overlay that draws only the beam over whatever is behind it.

#include <juce_gui_basics/juce_gui_basics.h>
#include "PointRing.h"
#include "Spectrum.h"

#include <cmath>
#include <functional>

//==============================================================================================================================
// The scope picture, ported from Cerberus Laser's ScopeComponent (Source/ScopeComponent.h, the Ideal view): every audio sample is a point,
// each segment is drawn in the point's own colour (interpolated along the segment), on an image that fades each frame. The picture is
// the largest square that fits, centred in the component.
//==============================================================================================================================
class ScopeDisplay : public juce::Component
{
public:
    ScopeDisplay()
    {
        setInterceptsMouseClicks (false, false);
        setOpaque (false);
    }

    bool showGrid = true;
    bool framed = true;                          // false: no black background, for the transparent overlay (nothing is ever written over the picture)

    // Full scale (+/-1) maps to this fraction of the half-width, leaving a margin so a full-size shape sits inside the frame.
    static constexpr float fullScale = 0.9f;

    // Call at the frame rate, with whatever points arrived (possibly none): fades the picture, then draws them.
    void consume (const cerberus::LaserPoint* pts, int n)
    {
        if (! phosphor.isValid())
            return;
        phosphor.multiplyAllAlphas (0.78f);   // fade previous frame
        {
            juce::Graphics g (phosphor);
            trace (g, pts, n);
        }
        repaint();
    }

    void resized() override
    {
        const int side = square().getWidth();
        phosphor = side > 8 ? juce::Image (juce::Image::ARGB, side, side, true) : juce::Image();
        pen = {};
    }

    void paint (juce::Graphics& g) override
    {
        const auto sq = square();
        if (sq.isEmpty())
            return;
        const auto bounds = sq.toFloat();
        const auto frame = bounds.withSizeKeepingCentre (bounds.getWidth() * fullScale, bounds.getHeight() * fullScale);

        if (framed)
        {
            g.setColour (juce::Colours::black);
            g.fillRect (bounds);
        }

        if (showGrid)
        {
            const auto minor = framed ? juce::Colour (0xff1c2a24) : juce::Colours::white.withAlpha (0.14f);
            const auto major = framed ? juce::Colour (0xff3a5a4a) : juce::Colours::white.withAlpha (0.32f);
            g.setColour (minor);
            for (int i = 1; i < 8; ++i)
            {
                const float t = (float) i / 8.0f;
                g.drawVerticalLine   ((int) (frame.getX() + frame.getWidth()  * t), frame.getY(), frame.getBottom());
                g.drawHorizontalLine ((int) (frame.getY() + frame.getHeight() * t), frame.getX(), frame.getRight());
            }
            g.setColour (major);
            g.drawVerticalLine   ((int) bounds.getCentreX(), frame.getY(), frame.getBottom());
            g.drawHorizontalLine ((int) bounds.getCentreY(), frame.getX(), frame.getRight());
            g.setColour (framed ? juce::Colour (0xff2c4a3c) : juce::Colours::white.withAlpha (0.22f));
            g.drawRect (frame, 1.0f);                           // full scale
        }

        if (phosphor.isValid())
            g.drawImageAt (phosphor, sq.getX(), sq.getY());

        if (framed && showGrid)
        {
            g.setColour (juce::Colour (0xff3a5a4a));
            g.drawRect (sq);
        }
    }

private:
    struct Pen { float prevX = 0, prevY = 0, prevR = 0, prevG = 0, prevB = 0; bool havePrev = false, prevLit = false; };

    juce::Rectangle<int> square() const
    {
        const int d = std::min (getWidth(), getHeight());
        return getLocalBounds().withSizeKeepingCentre (d, d);
    }

    void trace (juce::Graphics& g, const cerberus::LaserPoint* pts, int n)
    {
        const float w = (float) phosphor.getWidth(), h = (float) phosphor.getHeight();
        auto& [prevX, prevY, prevR, prevG, prevB, havePrev, prevLit] = pen;

        for (int i = 0; i < n; ++i)
        {
            const auto& p = pts[i];
            const float px = (p.x * 0.5f * fullScale + 0.5f) * w;
            const float py = (1.0f - (p.y * 0.5f * fullScale + 0.5f)) * h;
            const bool lit = juce::jmax (p.r, p.g, p.b) > 0.004f;

            // One line strip, colour interpolated along every segment between consecutive samples, so a move that leaves a lit sample
            // and lands on a blanked one is a fade from the lit colour to dark. Dark-to-dark moves are invisible.
            if (havePrev)
            {
                const float dx = px - prevX, dy = py - prevY;
                if (dx * dx + dy * dy > 0.25f)
                {
                    const auto c1 = juce::Colour::fromFloatRGBA (p.r, p.g, p.b, 1.0f);
                    const auto c0 = juce::Colour::fromFloatRGBA (prevR, prevG, prevB, 1.0f);
                    if (lit || prevLit)
                    {
                        const float dr = std::abs (p.r - prevR) + std::abs (p.g - prevG) + std::abs (p.b - prevB);
                        if (dr < 0.02f)
                            g.setColour (c1);
                        else
                            g.setGradientFill (juce::ColourGradient (c0, prevX, prevY, c1, px, py, false));
                        g.drawLine (prevX, prevY, px, py, 1.6f);
                    }
                    prevX = px; prevY = py; prevR = p.r; prevG = p.g; prevB = p.b;
                    prevLit = lit;
                }
            }
            else
            {
                prevX = px; prevY = py; prevR = p.r; prevG = p.g; prevB = p.b; prevLit = lit;
            }
            if (lit && ! prevLit)
            {
                g.setColour (juce::Colour::fromFloatRGBA (p.r, p.g, p.b, 1.0f));
                g.fillEllipse (px - 0.8f, py - 0.8f, 1.6f, 1.6f);   // where the beam switches on
            }
            havePrev = true;
        }
    }

    juce::Image phosphor;
    Pen pen;
};

//==============================================================================================================================
// The pop-out. Window mode: a header with Grid / Pin / Overlay / close, resizable from the corner. Overlay mode: a transparent,
// always-on-top square that draws only the beam; drag it anywhere, resize from the corner; the controls show while the mouse is over it.
//==============================================================================================================================
class ScopeWindow : public juce::Component, private juce::Timer
{
public:
    struct State { bool overlay = false, pinned = false; juce::Rectangle<int> bounds; };

    ScopeWindow (bool grid, State initial, std::function<void (bool)> gridChanged, std::function<void()> closeRequested)
        : onGrid (std::move (gridChanged)), onClose (std::move (closeRequested)), state (initial)
    {
        display.showGrid = grid;
        addAndMakeVisible (display);

        gridBtn.setButtonText ("Grid");
        pinBtn.setButtonText ("Pin");
        pinBtn.setTooltip ("Keep this window above other windows");
        thruBtn.setButtonText ("Click-through");
        thruBtn.setTooltip ("Let mouse clicks pass through the overlay to what is behind it. Close it from the main window's Pop out button.");
        closeBtn.setButtonText ("x");
        for (auto* b : { &gridBtn, &pinBtn, &thruBtn })
            b->setClickingTogglesState (true);
        gridBtn.setToggleState (grid, juce::dontSendNotification);
        pinBtn.setToggleState (state.pinned, juce::dontSendNotification);
        for (auto* b : { &gridBtn, &pinBtn, &modeBtn, &thruBtn, &closeBtn })
        {
            spectrum::setAccent (*b, spectrum::green);
            addChildComponent (*b);
        }

        gridBtn.onClick = [this] { setGrid (gridBtn.getToggleState()); if (onGrid) onGrid (display.showGrid); };
        pinBtn.onClick  = [this] { state.pinned = pinBtn.getToggleState(); setAlwaysOnTop (state.pinned || state.overlay); };
        modeBtn.onClick = [this] { later ([this] { switchMode(); }); };
        thruBtn.onClick = [this] { later ([this] { applyMode(); }); };
        closeBtn.onClick = [this] { if (onClose) onClose(); };

        addChildComponent (corner);
        setBounds (state.bounds);
        applyMode();
        startTimerHz (10);
    }

    ~ScopeWindow() override { stopTimer(); }

    ScopeDisplay display;

    State getState() const { return { state.overlay, state.pinned, getBounds() }; }

    void setBadge (const juce::String& text)
    {
        if (text == badge)
            return;
        badge = text;
        repaint (0, 0, getWidth(), headerH);
    }

    void setGrid (bool on)
    {
        display.showGrid = on;
        gridBtn.setToggleState (on, juce::dontSendNotification);
        display.repaint();
    }

    void paint (juce::Graphics& g) override
    {
        if (! state.overlay)
        {
            g.fillAll (spectrum::background);
            g.setColour (spectrum::panelEdge);
            g.drawRect (getLocalBounds());
            g.drawLine (0.0f, (float) headerH, (float) getWidth(), (float) headerH);
            g.setFont (juce::Font (juce::FontOptions (10.5f, juce::Font::bold)).withExtraKerningFactor (0.14f));
            g.setColour (spectrum::green);
            g.drawText ("SCOPE", 12, 0, 80, headerH, juce::Justification::centredLeft);
            g.setFont (juce::FontOptions (10.5f));
            g.setColour (spectrum::yellow);
            g.drawText (badge, 66, 0, juce::jmax (0, gridBtn.getX() - 72), headerH, juce::Justification::centredLeft);
        }
        else if (hovered)
        {
            g.setColour (juce::Colours::black.withAlpha (0.28f));
            g.fillRoundedRectangle (getLocalBounds().toFloat(), 8.0f);
            g.setColour (juce::Colours::white.withAlpha (0.35f));
            g.drawRoundedRectangle (getLocalBounds().toFloat().reduced (0.5f), 8.0f, 1.0f);
        }
    }

    void resized() override
    {
        auto b = getLocalBounds();
        if (! state.overlay)
        {
            auto head = b.removeFromTop (headerH).reduced (6, 5);
            closeBtn.setBounds (head.removeFromRight (24));
            head.removeFromRight (4);
            modeBtn.setBounds (head.removeFromRight (64));
            head.removeFromRight (4);
            pinBtn.setBounds (head.removeFromRight (38));
            head.removeFromRight (4);
            gridBtn.setBounds (head.removeFromRight (42));
            display.setBounds (b.reduced (6, 0).withTrimmedBottom (6));
        }
        else
        {
            display.setBounds (b);
            auto strip = b.removeFromTop (30).reduced (8, 6);
            closeBtn.setBounds (strip.removeFromRight (24));
            strip.removeFromRight (4);
            modeBtn.setBounds (strip.removeFromRight (64));
            strip.removeFromRight (4);
            thruBtn.setBounds (strip.removeFromRight (92));
            strip.removeFromRight (4);
            gridBtn.setBounds (strip.removeFromRight (42));
        }
        corner.setBounds (getWidth() - 16, getHeight() - 16, 16, 16);
    }

    void mouseDown (const juce::MouseEvent& e) override
    {
        dragging = state.overlay || e.y < headerH;
        if (dragging)
            dragger.startDraggingComponent (this, e);
    }

    void mouseDrag (const juce::MouseEvent& e) override
    {
        if (dragging)
            dragger.dragComponent (this, e, nullptr);
    }

private:
    static constexpr int headerH = 28;

    template <typename F>
    void later (F f)
    {
        juce::MessageManager::callAsync ([safe = juce::Component::SafePointer<ScopeWindow> (this), f] { if (safe != nullptr) f(); });
    }

    // Window <-> overlay: the window is made again with the other kind of native window, so do not do it inside a click.
    void switchMode()
    {
        auto b = getBounds();
        if (state.overlay)
            setBounds (b.withHeight (b.getHeight() + headerH));
        else
            setBounds (b.withHeight (b.getWidth()));
        state.overlay = ! state.overlay;
        thruBtn.setToggleState (false, juce::dontSendNotification);   // never carried over: it would make the window unreachable
        applyMode();
    }

    void applyMode()
    {
        const bool overlay = state.overlay;
        removeFromDesktop();
        setOpaque (! overlay);
        display.framed = ! overlay;
        constrainer.setMinimumSize (180, overlay ? 180 : 180 + headerH);
        constrainer.setFixedAspectRatio (1.0);

        int flags = overlay ? juce::ComponentPeer::windowIsSemiTransparent : juce::ComponentPeer::windowHasDropShadow;
        if (overlay && thruBtn.getToggleState())
            flags |= juce::ComponentPeer::windowIgnoresMouseClicks;
        addToDesktop (flags);
        setAlwaysOnTop (state.pinned || overlay);
        setVisible (true);

        modeBtn.setButtonText (overlay ? "Window" : "Overlay");
        modeBtn.setTooltip (overlay ? "Back to a normal window" : "A transparent, always-on-top overlay that draws only the beam");
        gridBtn.setVisible (! overlay ? true : hovered);
        pinBtn.setVisible (! overlay);
        modeBtn.setVisible (! overlay || hovered);
        closeBtn.setVisible (! overlay || hovered);
        thruBtn.setVisible (overlay && hovered);
        corner.setVisible (! overlay || hovered);
        resized();
        repaint();
    }

    void timerCallback() override
    {
        const bool over = isMouseOver (true);
        if (over == hovered)
            return;
        hovered = over;
        if (state.overlay)
        {
            for (auto* b : { &gridBtn, &modeBtn, &thruBtn, &closeBtn })
                b->setVisible (hovered);
            corner.setVisible (hovered);
        }
        repaint();
    }

    std::function<void (bool)> onGrid;
    std::function<void()> onClose;
    State state;
    bool hovered = false, dragging = false;
    juce::String badge;

    juce::TextButton gridBtn, pinBtn, modeBtn, thruBtn, closeBtn;
    juce::ComponentBoundsConstrainer constrainer;
    juce::ResizableCornerComponent corner { this, &constrainer };
    juce::ComponentDragger dragger;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (ScopeWindow)
};
