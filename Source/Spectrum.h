#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

// The look of the app, copied from Cerberus Laser ("Spectrum", Source/Spectrum.h): flat dark panels with one colour per area of the window (the app
// icon's) for headings and whatever is switched on; sliders are chrome silver. Drawing helpers for the panels, and the LookAndFeel that styles every standard control.
namespace spectrum
{
    inline const juce::Colour background { 0xff08090d }, panel { 0xff0f1117 }, panelEdge { 0xff1d2029 }, button { 0xff161923 }, buttonEdge { 0xff252a37 },
                              track { 0xff1b1f2a }, text { 0xffeef0f6 }, label { 0xffa3a9ba };
    inline const juce::Colour cyan { 0xff4ff0ff }, green { 0xff6dff7a }, yellow { 0xffffe45c }, magenta { 0xffff5fd2 };
    inline const juce::Identifier accentId { "accent" }, dangerId { "danger" }, tabId { "tab" };

    inline void setAccent (juce::Component& c, juce::Colour colour) { c.getProperties().set (accentId, (juce::int64) colour.getARGB()); }

    // The accent of a component: its own, else its nearest parent's, else cyan.
    inline juce::Colour accentFor (const juce::Component& c)
    {
        for (auto* p = &c; p != nullptr; p = p->getParentComponent())
            if (const auto* v = p->getProperties().getVarPointer (accentId))
                return juce::Colour ((juce::uint32) (juce::int64) *v);
        return cyan;
    }

    // A panel or card.
    inline void plate (juce::Graphics& g, juce::Rectangle<float> r, float radius = 12.0f)
    {
        g.setColour (panel);
        g.fillRoundedRectangle (r, radius);
        g.setColour (panelEdge);
        g.drawRoundedRectangle (r.reduced (0.5f), radius, 1.0f);
    }

    // A display or meter background.
    inline void recess (juce::Graphics& g, juce::Rectangle<float> r, float radius = 7.0f)
    {
        g.setColour (juce::Colour (0xff0a0b10));
        g.fillRoundedRectangle (r, radius);
    }

    // A button's body. on = switched on: a wash and an edge in `accent`. tint colours the body (a warning, a state).
    inline void key (juce::Graphics& g, juce::Rectangle<float> r, float radius, bool on, bool over = false,
                     juce::Colour accent = cyan, juce::Colour tint = {})
    {
        auto body = tint.getAlpha() > 0 ? tint : button;
        if (on)
            body = button.interpolatedWith (accent, 0.2f);
        g.setColour (over ? body.brighter (0.15f) : body);
        g.fillRoundedRectangle (r, radius);
        g.setColour (on ? accent.withAlpha (0.85f) : buttonEdge);
        g.drawRoundedRectangle (r.reduced (0.25f), radius, 1.0f);
    }

    // A glowing line.
    inline void lamp (juce::Graphics& g, juce::Rectangle<float> r, juce::Colour c)
    {
        g.setColour (c.withAlpha (0.22f));
        g.fillRoundedRectangle (r.expanded (2.0f, 2.0f), 3.0f);
        g.setColour (c);
        g.fillRoundedRectangle (r, 1.0f);
    }

    // A domed chrome knob.
    inline void knob (juce::Graphics& g, juce::Point<float> at, float diameter, float alpha = 1.0f)
    {
        const auto r = juce::Rectangle<float> (diameter, diameter).withCentre (at);
        g.setColour (juce::Colours::black.withAlpha (0.55f * alpha));
        g.fillEllipse (r.translated (0.0f, 1.5f).expanded (0.5f));
        juce::ColourGradient fill (juce::Colours::white.withAlpha (alpha), r.getX() + diameter * 0.38f, r.getY() + diameter * 0.26f,
                                   juce::Colour (0xff5b6475).withAlpha (alpha), r.getRight(), r.getBottom(), true);
        fill.addColour (0.22, juce::Colour (0xffd5dbe8).withAlpha (alpha));
        fill.addColour (0.62, juce::Colour (0xff747d90).withAlpha (alpha));
        fill.addColour (0.85, juce::Colour (0xffbcc4d4).withAlpha (alpha));
        g.setGradientFill (fill);
        g.fillEllipse (r);
        g.setColour (juce::Colours::black.withAlpha (0.65f * alpha));
        g.drawEllipse (r, 0.8f);
    }

    class LookAndFeel : public juce::LookAndFeel_V4
    {
    public:
        LookAndFeel()
        {
            setColourScheme (getMidnightColourScheme());
            setColour (juce::ResizableWindow::backgroundColourId, background);
            setColour (juce::Label::textColourId, label.brighter (0.25f));
            setColour (juce::TextButton::textColourOffId, text);
            setColour (juce::TextButton::textColourOnId, juce::Colours::white);
            setColour (juce::TextButton::buttonColourId, button);
            setColour (juce::ComboBox::textColourId, text);
            setColour (juce::ComboBox::backgroundColourId, button);
            setColour (juce::ComboBox::outlineColourId, buttonEdge);
            setColour (juce::Slider::textBoxTextColourId, text);
            setColour (juce::Slider::textBoxBackgroundColourId, button);
            setColour (juce::Slider::textBoxOutlineColourId, juce::Colours::transparentBlack);
            setColour (juce::TextEditor::backgroundColourId, juce::Colour (0xff0a0b10));
            setColour (juce::TextEditor::outlineColourId, buttonEdge);
            setColour (juce::TextEditor::focusedOutlineColourId, cyan.withAlpha (0.6f));
            setColour (juce::PopupMenu::backgroundColourId, panel);
            setColour (juce::PopupMenu::textColourId, text);
            setColour (juce::PopupMenu::headerTextColourId, cyan);
            setColour (juce::PopupMenu::highlightedBackgroundColourId, buttonEdge.brighter (0.2f));
            setColour (juce::PopupMenu::highlightedTextColourId, juce::Colours::white);
            setColour (juce::ScrollBar::thumbColourId, juce::Colour (0xff3b4254));
            setColour (juce::ToggleButton::textColourId, text);
        }

        void drawButtonBackground (juce::Graphics& g, juce::Button& b, const juce::Colour&, bool over, bool pressed) override
        {
            const auto r = b.getLocalBounds().toFloat().reduced (0.75f);
            const bool on = b.getToggleState();
            if (b.getProperties().contains (tabId) && ! on)          // an unlit tab is only its name
            {
                if (over || pressed)
                {
                    g.setColour (juce::Colours::white.withAlpha (0.07f));
                    g.fillRoundedRectangle (r, 7.0f);
                }
                return;
            }
            if (b.getProperties().contains (dangerId))
            {
                g.setColour (on ? juce::Colour (0xffe0334a) : juce::Colour (over ? 0xff44192a : 0xff33121f));
                g.fillRoundedRectangle (r, 7.0f);
                return;
            }
            // a button with its own colours (learn, a warning, a state) keeps them
            auto accent = accentFor (b);
            if (b.isColourSpecified (juce::TextButton::buttonOnColourId)
                && b.findColour (juce::TextButton::buttonOnColourId) != juce::Colour (0xff2f6f5a))
                accent = b.findColour (juce::TextButton::buttonOnColourId).brighter (0.4f);
            const auto tint = b.isColourSpecified (juce::TextButton::buttonColourId) ? b.findColour (juce::TextButton::buttonColourId) : juce::Colour();
            key (g, r, 7.0f, on, over || pressed, accent, tint);
        }

        void drawButtonText (juce::Graphics& g, juce::TextButton& b, bool over, bool) override
        {
            g.setFont (getTextButtonFont (b, b.getHeight()));
            auto colour = text;
            if (b.getProperties().contains (tabId) && ! b.getToggleState() && ! over)
                colour = label;
            if (b.getProperties().contains (dangerId) && ! b.getToggleState())
                colour = juce::Colour (0xffff7aa8);
            g.setColour (colour.withMultipliedAlpha (b.isEnabled() ? 1.0f : 0.4f));
            g.drawFittedText (b.getButtonText(), b.getLocalBounds().reduced (3, 1), juce::Justification::centred, 1, 0.7f);
        }

        void drawTickBox (juce::Graphics& g, juce::Component& c, float x, float y, float w, float h, bool ticked, bool enabled, bool over, bool down) override
        {
            const auto r = juce::Rectangle<float> (x, y, w, h).reduced (0.5f);
            const auto accent = accentFor (c).withMultipliedAlpha (enabled ? 1.0f : 0.4f);
            key (g, r, 4.0f, ticked || down, over, accent);
            if (ticked)
            {
                g.setColour (accent);
                g.fillRoundedRectangle (r.reduced (r.getWidth() * 0.28f), 2.0f);
            }
        }

        void drawComboBox (juce::Graphics& g, int width, int height, bool down, int, int, int, int, juce::ComboBox& box) override
        {
            const auto r = juce::Rectangle<float> (0.0f, 0.0f, (float) width, (float) height).reduced (0.75f);
            key (g, r, 7.0f, false, down || box.isMouseOver (true));
            juce::Path chevron;
            const float cx = (float) width - 13.0f, cy = (float) height * 0.5f;
            chevron.startNewSubPath (cx - 4.0f, cy - 2.0f);
            chevron.lineTo (cx, cy + 2.0f);
            chevron.lineTo (cx + 4.0f, cy - 2.0f);
            g.setColour (label.withMultipliedAlpha (box.isEnabled() ? 1.0f : 0.4f));
            g.strokePath (chevron, juce::PathStrokeType (1.5f));
        }

        void drawLinearSlider (juce::Graphics& g, int x, int y, int width, int height, float pos, float minPos, float maxPos,
                               juce::Slider::SliderStyle style, juce::Slider& s) override
        {
            if (style != juce::Slider::LinearHorizontal && style != juce::Slider::LinearVertical)
            {
                const bool bar = style == juce::Slider::LinearBar || style == juce::Slider::LinearBarVertical;
                if (bar)                                    // a bar is a tile: its body, the value, then the edge
                {
                    g.setColour (s.findColour (juce::Slider::backgroundColourId));
                    g.fillRoundedRectangle (s.getLocalBounds().toFloat().reduced (0.5f), 6.0f);
                }
                juce::LookAndFeel_V4::drawLinearSlider (g, x, y, width, height, pos, minPos, maxPos, style, s);
                if (bar)
                {
                    g.setColour (panelEdge.brighter (0.15f));
                    g.drawRoundedRectangle (s.getLocalBounds().toFloat().reduced (0.5f), 6.0f, 1.0f);
                }
                return;
            }
            const bool horizontal = style == juce::Slider::LinearHorizontal;
            // Sliders are chrome silver everywhere: a polished bar for the value and a domed knob.
            const float alpha = s.isEnabled() ? 1.0f : 0.35f;
            const float thickness = 4.0f;
            const auto line = horizontal ? juce::Rectangle<float> ((float) x - 2.0f, (float) y + (float) height * 0.5f - thickness * 0.5f, (float) width + 4.0f, thickness)
                                         : juce::Rectangle<float> ((float) x + (float) width * 0.5f - thickness * 0.5f, (float) y - 2.0f, thickness, (float) height + 4.0f);
            g.setColour (track);
            g.fillRoundedRectangle (line, 2.0f);
            const auto filled = horizontal ? line.withRight (pos) : line.withTop (pos);
            if (! filled.isEmpty())
            {
                // bright above, a dark band through the middle, a reflected light below: across the bar's thickness
                juce::ColourGradient metal (juce::Colour (0xfff4f7fc).withAlpha (alpha), filled.getX(), filled.getY(),
                                            juce::Colour (0xffb4bccb).withAlpha (alpha), horizontal ? filled.getX() : filled.getRight(),
                                            horizontal ? filled.getBottom() : filled.getY(), false);
                metal.addColour (0.45, juce::Colour (0xffc3cad8).withAlpha (alpha));
                metal.addColour (0.62, juce::Colour (0xff747d8f).withAlpha (alpha));
                g.setGradientFill (metal);
                g.fillRoundedRectangle (filled, 2.0f);
            }
            const float d = juce::jmin (13.0f, (float) (horizontal ? height : width));
            knob (g, horizontal ? juce::Point<float> (pos, line.getCentreY()) : juce::Point<float> (line.getCentreX(), pos), d, alpha);
        }

        int getSliderThumbRadius (juce::Slider&) override { return 7; }

        void drawCallOutBoxBackground (juce::CallOutBox&, juce::Graphics& g, const juce::Path& outline, juce::Image&) override
        {
            g.setColour (juce::Colours::black.withAlpha (0.5f));
            g.strokePath (outline, juce::PathStrokeType (8.0f));
            g.setColour (panel);
            g.fillPath (outline);
            g.setColour (buttonEdge.brighter (0.35f));
            g.strokePath (outline, juce::PathStrokeType (1.2f));
        }

        // The value boxes beside sliders are rounded.
        void drawLabel (juce::Graphics& g, juce::Label& l) override
        {
            if (dynamic_cast<juce::Slider*> (l.getParentComponent()) != nullptr)
            {
                g.setColour (button);
                g.fillRoundedRectangle (l.getLocalBounds().toFloat().reduced (0.5f), 6.0f);
                if (! l.isBeingEdited())
                {
                    g.setColour (l.findColour (juce::Label::textColourId).withMultipliedAlpha (l.isEnabled() ? 1.0f : 0.4f));
                    g.setFont (getLabelFont (l));
                    g.drawFittedText (l.getText(), l.getLocalBounds().reduced (4, 1), juce::Justification::centred, 1, 0.8f);
                }
                return;
            }
            juce::LookAndFeel_V4::drawLabel (g, l);
        }
    };
}
