// Audio To Helios: pick an audio input device, map its channels to X / Y / R / G / B, and stream them to a Helios laser DAC.
// One audio sample = one laser point (resampled to the DAC's points-per-second). Output always starts OFF.

#include <juce_audio_utils/juce_audio_utils.h>
#include "HeliosStreamer.h"
#include "Spectrum.h"
#include "ScopeWindow.h"

#include <array>
#include <atomic>
#include <cmath>

using cerberus::LaserPoint;

//==============================================================================================================================
// Audio side: turns input samples into laser points. The callback never allocates, locks or touches the DAC.
//==============================================================================================================================
class AudioToLaser : public juce::AudioIODeviceCallback
{
public:
    enum Slot { X, Y, R, G, B, numSlots };

    // How colour is made. RGB: inputs 3, 4, 5 are the red, green and blue levels. The other two follow a real oscilloscope or a Vectrex:
    // input 3 is the Z axis (beam on / blanking) and the colour is fixed.
    enum ColourMode { RgbLaser, GreenScope, Vectrex, numColourModes };
    static constexpr bool usesZ (int mode) noexcept { return mode != RgbLaser; }

    AudioToLaser()
        : scopeRing (1 << 14), heliosRing (1 << 16),
          streamer (heliosRing, &outputOn, &pps, cerberus::sharedHeliosHub())
    {
        streamer.start();
    }

    ~AudioToLaser() override { streamer.stop(); }

    // ---- settings, written by the UI thread, read by the audio thread -------------------------------------------------------
    std::atomic<int>   channel[numSlots] { 0, 1, 2, 3, 4 };   // input channel per slot, -1 = none (X/Y: centre, colours: full on)
    std::atomic<float> size { 0.5f }, brightness { 0.25f }, pps { 30000.0f };
    std::atomic<bool>  invertX { false }, invertY { false }, bipolarColour { false }, blank { false };
    std::atomic<int>   colourMode { RgbLaser };
    std::atomic<float> outputOn { 0.0f };                      // read by the streamer as a float parameter

    // ---- state read by the UI ------------------------------------------------------------------------------------------------
    std::atomic<unsigned> heartbeat { 0 };                     // counts audio callbacks
    std::atomic<bool>     staticBeam { true };                 // true while the position is not moving (beam is blanked)
    std::atomic<int>      numInputs { 0 };
    std::atomic<float>    inputPeak[numSlots] {};

    cerberus::PointRing scopeRing;                             // what is being sent, for the preview (UI is the single consumer)
    cerberus::HeliosStreamer& dac() { return streamer; }

    void audioDeviceAboutToStart (juce::AudioIODevice* device) override
    {
        sampleRate = device->getCurrentSampleRate();
        windowLength = std::max (1, (int) (sampleRate * 0.025));
        windowCount = 0;
        resetWindow();
        prev = {};
        pos = 0.0;
        staticBeam = true;
    }

    void audioDeviceStopped() override { numInputs = 0; }

    void audioDeviceIOCallbackWithContext (const float* const* in, int numIn, float* const* out, int numOut, int n,
                                           const juce::AudioIODeviceCallbackContext&) override
    {
        for (int c = 0; c < numOut; ++c)
            if (out[c] != nullptr)
                juce::FloatVectorOperations::clear (out[c], n);

        numInputs = numIn;
        ++heartbeat;

        const bool  send   = outputOn.load() >= 0.5f;
        const float scale  = size.load();
        const float gain   = (blank.load() ? 0.0f : brightness.load());
        const bool  flipX  = invertX.load(), flipY = invertY.load(), bipolar = bipolarColour.load();
        const int   mode   = colourMode.load();
        const double step  = sampleRate / std::clamp ((double) pps.load(), 7.0, 65535.0);   // input samples per laser point
        int ch[numSlots];
        for (int s = 0; s < numSlots; ++s)
        {
            const int c = channel[s].load();
            ch[s] = (c >= 0 && c < numIn && in[c] != nullptr) ? c : -1;
        }

        float peak[numSlots] = {};
        for (int i = 0; i < n; ++i)
        {
            float v[numSlots];
            for (int s = 0; s < numSlots; ++s)
            {
                if (ch[s] < 0)
                    v[s] = (s < R) ? 0.0f : 1.0f;                       // no channel: centred / colour fully on
                else
                {
                    v[s] = in[ch[s]][i];
                    peak[s] = std::max (peak[s], std::abs (v[s]));
                    if (s >= R && bipolar)
                        v[s] = v[s] * 0.5f + 0.5f;
                }
            }

            // X and Y: +/-5 V is full scale. With the usual 10 V = 1.0 sample, that is +/-0.5 of a sample, so the sample is doubled.
            // The scope may overshoot a little (to +/-1.1, as Cerberus's does); the laser never leaves full scale.
            const float sx = v[X] * kPositionGain, sy = v[Y] * kPositionGain;
            const float vx = std::clamp (sx, -1.1f, 1.1f), vy = std::clamp (sy, -1.1f, 1.1f);
            const float rx = std::clamp (sx, -1.0f, 1.0f), ry = std::clamp (sy, -1.0f, 1.0f);
            trackMotion (rx, ry);

            // A beam that is not moving is blanked: a parked beam (silence, a DC offset, a stalled source) is the hazard here.
            const bool  parked = staticBeam.load (std::memory_order_relaxed);
            const float on     = parked ? 0.0f : gain;       // what the laser gets

            std::array<float, 3> seen;
            Frame cur;
            cur.x = (flipX ? -rx : rx) * scale;
            cur.y = (flipY ? -ry : ry) * scale;
            if (usesZ (mode))
            {
                const float z = std::clamp (v[R], 0.0f, 1.0f);
                const auto& tint = mode == GreenScope ? kGreenLaser : kVectrex;
                const auto& view = mode == GreenScope ? kGreenView  : kVectrex;
                cur.laser = { tint[0] * z * on, tint[1] * z * on, tint[2] * z * on };
                seen = { view[0] * z, view[1] * z, view[2] * z };
            }
            else
            {
                const float r = std::clamp (v[R], 0.0f, 1.0f), g = std::clamp (v[G], 0.0f, 1.0f), b = std::clamp (v[B], 0.0f, 1.0f);
                cur.laser = { r * on, g * on, b * on };
                seen = { r, g, b };
            }

            // The scope shows the signal itself, one point per input sample: before Size, Brightness, Blank and the parked-beam guard.
            scopeRing.push ({ vx, vy, seen[0], seen[1], seen[2] });

            // Linear resample from the audio rate to the DAC's points per second.
            while (pos < 1.0)
            {
                const auto t = (float) pos;
                auto mix = [t] (float a, float b) { return a + (b - a) * t; };
                const float x = mix (prev.x, cur.x), y = mix (prev.y, cur.y);
                if (send)
                    heliosRing.push ({ x, y, mix (prev.laser[0], cur.laser[0]), mix (prev.laser[1], cur.laser[1]), mix (prev.laser[2], cur.laser[2]) });
                pos += step;
            }
            pos -= 1.0;
            prev = cur;
        }

        for (int s = 0; s < numSlots; ++s)
            inputPeak[s] = peak[s];
    }

private:
    void resetWindow() { minX = minY = 2.0f; maxX = maxY = -2.0f; }

    // Every 25 ms: did the beam travel anywhere? Less than 1% of full scale in both axes = parked.
    void trackMotion (float x, float y)
    {
        minX = std::min (minX, x);  maxX = std::max (maxX, x);
        minY = std::min (minY, y);  maxY = std::max (maxY, y);
        if (++windowCount >= windowLength)
        {
            staticBeam = (maxX - minX) < 0.01f && (maxY - minY) < 0.01f;
            windowCount = 0;
            resetWindow();
        }
    }

    cerberus::PointRing heliosRing;
    cerberus::HeliosStreamer streamer;

    double sampleRate = 48000.0, pos = 0.0;

    // One input sample as the laser gets it.
    struct Frame { float x = 0, y = 0; std::array<float, 3> laser {}; };
    Frame prev;

    static constexpr float kPositionGain = 2.0f;                       // +/-5 V = full scale (10 V = a sample of 1.0)
    static constexpr float kGreenLaser[3] = { 0.0f, 1.0f, 0.0f };      // the green diode only
    static constexpr float kGreenView[3]  = { 0.25f, 1.0f, 0.4f };     // a P31-style phosphor green
    static constexpr float kVectrex[3]    = { 0.55f, 0.78f, 1.0f };    // the Vectrex's blue-white

    int windowLength = 1200, windowCount = 0;
    float minX = 2, maxX = -2, minY = 2, maxY = -2;
};

//==============================================================================================================================
// The window: flat dark cards in Cerberus Laser's "Spectrum" look (Spectrum.h), one accent colour per area.
//==============================================================================================================================
class MainComponent : public juce::Component, private juce::Timer, private juce::ChangeListener
{
public:
    MainComponent()
    {
        juce::PropertiesFile::Options opts;
        opts.applicationName = "AudioToHelios";
        opts.filenameSuffix = ".settings";
        opts.osxLibrarySubFolder = "Application Support";
        opts.folderName = "AudioToHelios";
        settings.setStorageParameters (opts);

        std::unique_ptr<juce::XmlElement> saved;
        if (auto* props = settings.getUserSettings())
            saved = props->getXmlValue ("audioDevice");
        const auto err = deviceManager.initialise (16, 0, saved.get(), true);
        if (err.isNotEmpty())
            DBG ("Audio init: " << err);
        deviceManager.addAudioCallback (&bridge);
        deviceManager.addChangeListener (this);

        // Input card
        addAndMakeVisible (inputBox);
        inputBox.setTooltip ("Audio input device");
        inputBox.onChange = [this] { chooseInputDevice(); };
        addAndMakeVisible (setupButton);
        setupButton.setButtonText ("Setup");
        setupButton.setTooltip ("Sample rate, buffer size and which channels are enabled");
        setupButton.onClick = [this] { showAudioSetup(); };

        // Routing card
        for (int s = 0; s < AudioToLaser::numSlots; ++s)
        {
            auto& box = channelBox[s];
            box.addItem ("None", 1);
            for (int c = 0; c < 16; ++c)
                box.addItem (juce::String (c + 1), c + 2);
            box.setTooltip (s < AudioToLaser::R ? "Input channel for this axis (None = centred)"
                                                : "Input channel for this colour (None = always on)");
            box.onChange = [this, s] { bridge.channel[s] = channelBox[s].getSelectedId() - 2; };
            addAndMakeVisible (box);
        }

        static const char* modeNames[] = { "RGB laser", "Green scope", "Vectrex" };
        static const char* modeTips[]  = { "Inputs 3, 4, 5 are the red, green and blue levels",
                                           "Input 3 is Z (beam on / blanking); the beam is green, like an oscilloscope",
                                           "Input 3 is Z (beam on / blanking); the beam is blue-white, like a Vectrex" };
        for (int m = 0; m < AudioToLaser::numColourModes; ++m)
        {
            auto& b = modeButton[m];
            b.setButtonText (modeNames[m]);
            b.setTooltip (modeTips[m]);
            b.setRadioGroupId (1);
            b.setClickingTogglesState (true);
            b.onClick = [this, m] { setColourMode (m); };
            addAndMakeVisible (b);
        }
        spectrum::setAccent (modeButton[0], spectrum::cyan);
        spectrum::setAccent (modeButton[1], spectrum::green);
        spectrum::setAccent (modeButton[2], juce::Colour (0xff6aa8ff));

        // Output card
        static const char* sliderNames[] = { "Size", "Brightness", "Rate" };
        juce::Slider* sliders[] = { &sizeSlider, &brightSlider, &ppsSlider };
        for (int i = 0; i < 3; ++i)
        {
            sliderName[i] = sliderNames[i];
            sliders[i]->setSliderStyle (juce::Slider::LinearHorizontal);
            sliders[i]->setTextBoxStyle (juce::Slider::TextBoxRight, false, 54, 18);
            addAndMakeVisible (*sliders[i]);
        }
        sizeSlider.setRange (0.0, 1.0, 0.001);
        brightSlider.setRange (0.0, 1.0, 0.001);
        ppsSlider.setRange (5000.0, 65000.0, 1.0);
        sizeSlider.setNumDecimalPlacesToDisplay (2);
        brightSlider.setNumDecimalPlacesToDisplay (2);
        ppsSlider.setTooltip ("Laser points per second: the DAC's scan rate. Stay within your scanners' limit.");
        sizeSlider.onValueChange   = [this] { bridge.size = (float) sizeSlider.getValue(); };
        brightSlider.onValueChange = [this] { bridge.brightness = (float) brightSlider.getValue(); };
        ppsSlider.onValueChange    = [this] { bridge.pps = (float) ppsSlider.getValue(); };

        for (auto* t : { &flipX, &flipY, &bipolar })
        {
            t->setClickingTogglesState (true);
            addAndMakeVisible (*t);
        }
        flipX.setButtonText ("Flip X");
        flipY.setButtonText ("Flip Y");
        bipolar.setButtonText ("Colour -1..1");
        bipolar.setTooltip ("Colour signals swing between -1 and 1 (default: 0 to 1, negative = off)");
        flipX.onClick   = [this] { bridge.invertX = flipX.getToggleState(); };
        flipY.onClick   = [this] { bridge.invertY = flipY.getToggleState(); };
        bipolar.onClick = [this] { bridge.bipolarColour = bipolar.getToggleState(); };

        // DAC card
        addAndMakeVisible (dacBox);
        dacBox.setTooltip ("Which Helios DAC to use");
        dacBox.onChange = [this]
        {
            bridge.dac().setSelectedDevice (dacBox.getSelectedId() <= 1 ? std::string() : dacBox.getText().toStdString());
        };
        addAndMakeVisible (rescan);
        rescan.setButtonText ("Rescan");
        rescan.onClick = [this] { bridge.dac().requestRescan(); };

        // Buttons
        addAndMakeVisible (blankButton);
        blankButton.setButtonText ("Blank");
        blankButton.setTooltip ("Keep scanning with the beam dark: for aligning the projector");
        blankButton.setClickingTogglesState (true);
        blankButton.onClick = [this] { bridge.blank = blankButton.getToggleState(); };

        addAndMakeVisible (outputButton);
        outputButton.getProperties().set (spectrum::dangerId, true);
        outputButton.setClickingTogglesState (true);
        outputButton.onClick = [this] { setOutput (outputButton.getToggleState()); };
        setOutput (false);

        addAndMakeVisible (statusLabel);
        statusLabel.setJustificationType (juce::Justification::centredLeft);
        statusLabel.setFont (juce::FontOptions (12.0f));
        statusLabel.setColour (juce::Label::textColourId, spectrum::label);

        // Scope: grid toggle and pop-out
        addAndMakeVisible (mainScope);
        addAndMakeVisible (gridButton);
        addAndMakeVisible (popButton);
        gridButton.setButtonText ("Grid");
        gridButton.setTooltip ("Show or hide the scope's grid");
        gridButton.onClick = [this] { setGrid (! gridOn); };
        popButton.setButtonText ("Pop out");
        popButton.setTooltip ("A resizable scope window. It can stay on top, or become a transparent overlay.");
        popButton.onClick = [this] { if (popout != nullptr) closePopout(); else openPopout(); };
        spectrum::setAccent (gridButton, spectrum::green);
        spectrum::setAccent (popButton, spectrum::green);

        // One accent per area
        for (auto* c : std::initializer_list<juce::Component*> { &inputBox, &setupButton })
            spectrum::setAccent (*c, spectrum::green);
        for (auto* c : std::initializer_list<juce::Component*> { &channelBox[0], &channelBox[1], &channelBox[2], &channelBox[3], &channelBox[4] })
            spectrum::setAccent (*c, spectrum::cyan);
        for (auto* c : std::initializer_list<juce::Component*> { &sizeSlider, &brightSlider, &ppsSlider, &flipX, &flipY, &bipolar })
            spectrum::setAccent (*c, spectrum::magenta);
        for (auto* c : std::initializer_list<juce::Component*> { &dacBox, &rescan })
            spectrum::setAccent (*c, spectrum::yellow);
        spectrum::setAccent (blankButton, spectrum::yellow);

        loadSettings();
        refreshInputs();
        setSize (681, 432);
        startTimerHz (60);
    }

    ~MainComponent() override
    {
        stopTimer();
        setOutput (false);
        closePopout();
        saveSettings();
        deviceManager.removeChangeListener (this);
        deviceManager.removeAudioCallback (&bridge);
    }

    void paint (juce::Graphics& g) override
    {
        g.fillAll (spectrum::background);

        const struct { juce::Rectangle<int> card; const char* title; juce::Colour accent; juce::String right; } cards[] =
        {
            { cardInput,   "INPUT",   spectrum::green,   inputInfo },
            { cardRouting, "ROUTING", spectrum::cyan,    AudioToLaser::usesZ (bridge.colourMode.load()) ? "input 3 is Z: beam on / off" : "input channel for each signal" },
            { cardOutput,  "OUTPUT",  spectrum::magenta, {} },
            { cardDac,     "DAC",     spectrum::yellow,  {} },
        };
        const auto headFont = juce::Font (juce::FontOptions (10.5f, juce::Font::bold)).withExtraKerningFactor (0.14f);
        for (const auto& c : cards)
        {
            spectrum::plate (g, c.card.toFloat(), 10.0f);
            auto head = c.card.reduced (12, 0).withTrimmedTop (8).withHeight (14);
            g.setFont (headFont);
            g.setColour (c.accent);
            g.drawText (c.title, head, juce::Justification::centredLeft);
            g.setFont (juce::FontOptions (10.5f));
            g.setColour (spectrum::label.withAlpha (0.8f));
            g.drawText (c.right, head, juce::Justification::centredRight);
        }

        // routing: signal names and input meters
        const int mode = bridge.colourMode.load();
        const bool z = AudioToLaser::usesZ (mode);
        const juce::Colour zColour = mode == AudioToLaser::GreenScope ? spectrum::green : juce::Colour (0xff6aa8ff);
        const char* names[] = { "X", "Y", z ? "Z  (BLANK)" : "RED", "GREEN", "BLUE" };
        const juce::Colour cols[] = { spectrum::text, spectrum::text, z ? zColour : juce::Colour (0xffff6b6b), spectrum::green,
                                      juce::Colour (0xff6aa8ff) };
        for (int s = 0; s < AudioToLaser::numSlots; ++s)
        {
            if (z && s > AudioToLaser::R)
                continue;                                   // Z modes use three inputs only
            g.setFont (headFont);
            g.setColour (cols[s]);
            g.drawText (names[s], signalLabel[s].withWidth (signalLabel[s].getWidth() + (s == AudioToLaser::R && z ? 40 : 0)),
                        juce::Justification::centredLeft);

            g.setColour (spectrum::track);
            g.fillRoundedRectangle (meter[s].toFloat(), 2.0f);
            const float level = std::min (1.0f, peaks[s]);
            if (level > 0.003f)
            {
                g.setColour (cols[s].withAlpha (0.9f));
                g.fillRoundedRectangle (meter[s].toFloat().withWidth (std::max (3.0f, (float) meter[s].getWidth() * level)), 2.0f);
            }
        }

        // slider names
        g.setFont (juce::FontOptions (12.0f));
        g.setColour (spectrum::label);
        for (int i = 0; i < 3; ++i)
            g.drawText (sliderName[i], sliderLabel[i], juce::Justification::centredLeft);

        spectrum::plate (g, cardScope.toFloat(), 10.0f);
        g.setFont (headFont);
        g.setColour (spectrum::text.withAlpha (0.85f));
        g.drawText ("SCOPE", cardScope.getX() + 12, cardScope.getY() + 7, 60, 14, juce::Justification::centredLeft);
        g.setFont (juce::FontOptions (10.5f));
        g.setColour (spectrum::yellow);
        g.drawText (scopeBadgeText, cardScope.getX() + 66, cardScope.getY() + 7, gridButton.getX() - cardScope.getX() - 72, 14,
                    juce::Justification::centredLeft);

        // status lamp
        spectrum::lamp (g, juce::Rectangle<float> (14.0f, (float) statusLabel.getY() + 7.0f, 6.0f, 6.0f), lampColour);
    }

    void resized() override
    {
        constexpr int pad = 10, leftW = 360, rightW = 291;
        cardInput   = { pad, 10, leftW, 62 };
        cardRouting = { pad, 80, leftW, 112 };
        cardOutput  = { pad, 200, leftW, 134 };
        cardDac     = { pad, 342, leftW, 56 };
        const int rx = pad + leftW + pad;
        cardScope = { rx, 10, rightW, rightW + 19 };      // a header row, then the square scope

        auto row = cardInput.reduced (10, 0).withTrimmedTop (28).withHeight (26);
        setupButton.setBounds (row.removeFromRight (70));
        row.removeFromRight (6);
        inputBox.setBounds (row);

        const int colW = (leftW - 20 - 4 * 6) / 5;
        for (int s = 0; s < AudioToLaser::numSlots; ++s)
        {
            const int x = cardRouting.getX() + 10 + s * (colW + 6);
            signalLabel[s] = { x + 2, cardRouting.getY() + 23, colW, 12 };
            channelBox[s].setBounds (x, cardRouting.getY() + 37, colW, 24);
            meter[s] = { x, cardRouting.getY() + 67, colW, 4 };
        }
        auto modes = cardRouting.reduced (10, 0).withTrimmedTop (80).withHeight (24);
        const int mw = (modes.getWidth() - 12) / 3;
        for (int m = 0; m < AudioToLaser::numColourModes; ++m)
        {
            modeButton[m].setBounds (modes.removeFromLeft (mw));
            modes.removeFromLeft (6);
        }

        juce::Slider* sliders[] = { &sizeSlider, &brightSlider, &ppsSlider };
        for (int i = 0; i < 3; ++i)
        {
            auto r = juce::Rectangle<int> (cardOutput.getX() + 12, cardOutput.getY() + 28 + i * 24, leftW - 22, 22);
            sliderLabel[i] = r.removeFromLeft (70);
            sliders[i]->setBounds (r);
        }
        auto toggles = juce::Rectangle<int> (cardOutput.getX() + 10, cardOutput.getY() + 104, leftW - 20, 24);
        const int tw = (toggles.getWidth() - 12) / 3;
        flipX.setBounds (toggles.removeFromLeft (tw));    toggles.removeFromLeft (6);
        flipY.setBounds (toggles.removeFromLeft (tw));    toggles.removeFromLeft (6);
        bipolar.setBounds (toggles);

        row = cardDac.reduced (10, 0).withTrimmedTop (26).withHeight (24);
        rescan.setBounds (row.removeFromRight (70));
        row.removeFromRight (6);
        dacBox.setBounds (row);

        blankButton.setBounds (rx, 328, rightW, 30);
        outputButton.setBounds (rx, 366, rightW, 32);
        statusLabel.setBounds (pad + 14, 406, getWidth() - 2 * pad - 14, 20);
        mainScope.setBounds (cardScope.withTrimmedTop (26).reduced (7, 0).withTrimmedBottom (7));
        popButton.setBounds (cardScope.getRight() - 10 - 62, cardScope.getY() + 5, 62, 18);
        gridButton.setBounds (popButton.getX() - 4 - 42, cardScope.getY() + 5, 42, 18);
    }

private:
    juce::String scopeBadge() const
    {
        if (bridge.numInputs.load() == 0)  return "NO INPUT";
        if (bridge.blank.load())           return "BLANK ON";
        if (bridge.staticBeam.load())      return "NO MOTION";
        return {};
    }

    void setGrid (bool on)
    {
        gridOn = on;
        mainScope.showGrid = on;
        gridButton.setToggleState (on, juce::dontSendNotification);
        if (popout != nullptr)
            popout->setGrid (on);
        mainScope.repaint();
    }

    void openPopout()
    {
        if (popout != nullptr)
            return;
        auto& displays = juce::Desktop::getInstance().getDisplays();
        if (popState.bounds.isEmpty() || ! displays.getRectangleList (true).intersectsRectangle (popState.bounds))
            popState.bounds = juce::Rectangle<int> (360, 390).withCentre (displays.getPrimaryDisplay()->userArea.getCentre());
        popout = std::make_unique<ScopeWindow> (gridOn, popState, [this] (bool on) { setGrid (on); },
                                                [this] { juce::MessageManager::callAsync ([safe = SafePointer<MainComponent> (this)]
                                                                                          { if (safe != nullptr) safe->closePopout(); }); });
        popButton.setToggleState (true, juce::dontSendNotification);
    }

    void closePopout()
    {
        if (popout != nullptr)
            popState = popout->getState();
        popout.reset();
        popButton.setToggleState (false, juce::dontSendNotification);
    }

    // Turning it on always goes through here; nothing stores the on state.
    void setOutput (bool on)
    {
        bridge.outputOn = on ? 1.0f : 0.0f;
        if (on)
            note.clear();
        outputButton.setToggleState (on, juce::dontSendNotification);
        outputButton.setButtonText (on ? "OUTPUT ON  -  click to stop" : "OUTPUT OFF");
    }

    void setColourMode (int mode)
    {
        bridge.colourMode = mode;
        for (int m = 0; m < AudioToLaser::numColourModes; ++m)
            modeButton[m].setToggleState (m == mode, juce::dontSendNotification);
        const bool z = AudioToLaser::usesZ (mode);      // Z modes use inputs 1 to 3 only
        for (int s = AudioToLaser::G; s <= AudioToLaser::B; ++s)
        {
            channelBox[s].setEnabled (! z);
            channelBox[s].setAlpha (z ? 0.25f : 1.0f);
        }
        repaint();
    }

    void refreshInputs()
    {
        juce::StringArray names;
        if (auto* type = deviceManager.getCurrentDeviceTypeObject())
            names = type->getDeviceNames (true);
        const auto current = deviceManager.getAudioDeviceSetup().inputDeviceName;

        inputBox.clear (juce::dontSendNotification);
        for (int i = 0; i < names.size(); ++i)
            inputBox.addItem (names[i], i + 1);
        inputBox.setSelectedId (names.indexOf (current) + 1, juce::dontSendNotification);

        if (auto* dev = deviceManager.getCurrentAudioDevice())
            inputInfo = juce::String (dev->getCurrentSampleRate() / 1000.0, 1) + " kHz  /  "
                      + juce::String (dev->getActiveInputChannels().countNumberOfSetBits()) + " ch";
        else
            inputInfo = "not running";
        repaint (cardInput);
    }

    void chooseInputDevice()
    {
        auto setup = deviceManager.getAudioDeviceSetup();
        setup.inputDeviceName = inputBox.getText();
        setup.outputDeviceName = {};
        setup.useDefaultInputChannels = true;
        const auto err = deviceManager.setAudioDeviceSetup (setup, true);
        if (err.isNotEmpty())
            note = err;
    }

    void showAudioSetup()
    {
        auto selector = std::make_unique<juce::AudioDeviceSelectorComponent> (deviceManager, 0, 16, 0, 0, false, false, false, false);
        selector->setSize (440, 330);
        juce::CallOutBox::launchAsynchronously (std::move (selector), setupButton.getScreenBounds(), nullptr);
    }

    void changeListenerCallback (juce::ChangeBroadcaster*) override { refreshInputs(); }

    void timerCallback() override
    {
        // Draw what the audio thread produced for the preview (everything the ring holds).
        const int got = bridge.scopeRing.pop (frame.data(), (int) frame.size());
        if (got == (int) frame.size())
            while (bridge.scopeRing.pop (frame.data(), (int) frame.size()) == (int) frame.size()) {}
        const auto badge = scopeBadge();
        if (badge != scopeBadgeText)
        {
            scopeBadgeText = badge;
            repaint (cardScope.withHeight (26));
        }
        mainScope.consume (frame.data(), std::max (0, got));
        if (popout != nullptr)
        {
            popout->setBadge (badge);
            popout->display.consume (frame.data(), std::max (0, got));
        }

        for (int s = 0; s < AudioToLaser::numSlots; ++s)
            peaks[s] = std::max (bridge.inputPeak[s].load(), peaks[s] * 0.85f);

        // Audio stopped while the laser was on: switch it off rather than let the DAC loop its last frame.
        const auto beat = bridge.heartbeat.load();
        if (beat != lastBeat) { lastBeat = beat; silentTicks = 0; }
        else if (++silentTicks > 10 && bridge.outputOn.load() >= 0.5f)
        {
            setOutput (false);
            note = "output switched off: no audio from the input device";
        }

        refreshDacList();

        using State = cerberus::HeliosStreamer::State;
        juce::String s;
        switch (bridge.dac().getState())
        {
            case State::Off:        s = "DAC idle";                      lampColour = spectrum::label.withAlpha (0.5f); break;
            case State::Scanning:   s = "Looking for a DAC...";          lampColour = spectrum::yellow; break;
            case State::Connected:  s = "Streaming to " + juce::String (bridge.dac().getActiveDeviceName()); lampColour = spectrum::green; break;
            case State::NoDevice:   s = "No Helios DAC found";           lampColour = spectrum::yellow; break;
            case State::Busy:       s = "DAC is in use by another program"; lampColour = spectrum::magenta; break;
            case State::Error:      s = "DAC error (retrying)";          lampColour = spectrum::magenta; break;
            case State::NotFound:
            case State::Unassigned: s = "Selected DAC not found";        lampColour = spectrum::yellow; break;
        }
        if (note.isNotEmpty())
            s << "   |   " << note;
        statusLabel.setText (s, juce::dontSendNotification);

        repaint (cardScope);
        repaint (cardRouting);
        repaint (0, statusLabel.getY(), 24, 20);
    }

    void refreshDacList()
    {
        const auto names = bridge.dac().getDeviceNames();
        if (names == shownDacs)
            return;
        shownDacs = names;
        const auto keep = dacBox.getText();
        dacBox.clear (juce::dontSendNotification);
        dacBox.addItem ("First free DAC", 1);
        int id = 2;
        for (const auto& n : names)
            dacBox.addItem (juce::String (n), id++);
        int pick = 1;
        const auto& wanted = keep.isNotEmpty() ? keep : wantedDac;
        for (int i = 0; i < dacBox.getNumItems(); ++i)
            if (dacBox.getItemText (i) == wanted) pick = dacBox.getItemId (i);
        dacBox.setSelectedId (pick, juce::dontSendNotification);
        bridge.dac().setSelectedDevice (pick <= 1 ? std::string() : dacBox.getText().toStdString());
    }

    void loadSettings()
    {
        auto* p = settings.getUserSettings();
        const int defaults[] = { 0, 1, 2, 3, 4 };
        for (int s = 0; s < AudioToLaser::numSlots; ++s)
        {
            const int c = p->getIntValue ("channel" + juce::String (s), defaults[s]);
            channelBox[s].setSelectedId (juce::jlimit (-1, 15, c) + 2, juce::dontSendNotification);
            bridge.channel[s] = channelBox[s].getSelectedId() - 2;
        }
        sizeSlider.setValue (p->getDoubleValue ("size", 0.5), juce::sendNotification);
        brightSlider.setValue (p->getDoubleValue ("brightness", 0.25), juce::sendNotification);
        ppsSlider.setValue (p->getDoubleValue ("pps", 30000.0), juce::sendNotification);
        flipX.setToggleState (bridge.invertX = p->getBoolValue ("invertX", false), juce::dontSendNotification);
        flipY.setToggleState (bridge.invertY = p->getBoolValue ("invertY", false), juce::dontSendNotification);
        bipolar.setToggleState (bridge.bipolarColour = p->getBoolValue ("bipolar", false), juce::dontSendNotification);
        wantedDac = p->getValue ("dac");
        setColourMode (juce::jlimit (0, (int) AudioToLaser::numColourModes - 1, p->getIntValue ("colourMode", 0)));
        setGrid (p->getBoolValue ("grid", true));
        popState.overlay = p->getBoolValue ("popOverlay", false);
        popState.pinned = p->getBoolValue ("popPinned", false);
        popState.bounds = juce::Rectangle<int>::fromString (p->getValue ("popBounds"));
    }

    void saveSettings()
    {
        auto* p = settings.getUserSettings();
        if (auto xml = deviceManager.createStateXml())
            p->setValue ("audioDevice", xml.get());
        for (int s = 0; s < AudioToLaser::numSlots; ++s)
            p->setValue ("channel" + juce::String (s), channelBox[s].getSelectedId() - 2);
        p->setValue ("size", sizeSlider.getValue());
        p->setValue ("brightness", brightSlider.getValue());
        p->setValue ("pps", ppsSlider.getValue());
        p->setValue ("invertX", flipX.getToggleState());
        p->setValue ("invertY", flipY.getToggleState());
        p->setValue ("bipolar", bipolar.getToggleState());
        p->setValue ("colourMode", bridge.colourMode.load());
        p->setValue ("grid", gridOn);
        p->setValue ("popOverlay", popState.overlay);
        p->setValue ("popPinned", popState.pinned);
        p->setValue ("popBounds", popState.bounds.toString());
        p->setValue ("dac", dacBox.getSelectedId() <= 1 ? juce::String() : dacBox.getText());
        p->saveIfNeeded();
    }

    juce::ApplicationProperties settings;
    juce::AudioDeviceManager deviceManager;
    AudioToLaser bridge;

    juce::ComboBox inputBox, channelBox[AudioToLaser::numSlots], dacBox;
    juce::Label statusLabel;
    juce::Slider sizeSlider, brightSlider, ppsSlider;
    juce::TextButton modeButton[AudioToLaser::numColourModes];
    juce::TextButton setupButton, flipX, flipY, bipolar, rescan, blankButton, outputButton;
    juce::TooltipWindow tooltips { this, 600 };

    juce::Rectangle<int> cardInput, cardRouting, cardOutput, cardDac, cardScope;
    juce::Rectangle<int> signalLabel[AudioToLaser::numSlots], meter[AudioToLaser::numSlots], sliderLabel[3];
    juce::String sliderName[3], inputInfo, wantedDac, note, scopeBadgeText;
    juce::Colour lampColour { spectrum::label };
    ScopeDisplay mainScope;
    juce::TextButton gridButton, popButton;
    std::unique_ptr<ScopeWindow> popout;
    ScopeWindow::State popState;
    bool gridOn = true;
    std::vector<LaserPoint> frame = std::vector<LaserPoint> (16384);
    float peaks[AudioToLaser::numSlots] = {};
    std::vector<std::string> shownDacs;
    unsigned lastBeat = 0;
    int silentTicks = 0;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (MainComponent)
};

//==============================================================================================================================
class AudioToHeliosApp : public juce::JUCEApplication
{
public:
    const juce::String getApplicationName() override    { return "Audio To Helios"; }
    const juce::String getApplicationVersion() override { return "0.1.0"; }
    bool moreThanOneInstanceAllowed() override          { return false; }   // one process owns the DAC

    void initialise (const juce::String&) override
    {
        juce::LookAndFeel::setDefaultLookAndFeel (&look);
        window = std::make_unique<Window> (getApplicationName());
    }

    void shutdown() override
    {
        window.reset();
        juce::LookAndFeel::setDefaultLookAndFeel (nullptr);
    }

    void systemRequestedQuit() override { quit(); }

private:
    struct Window : juce::DocumentWindow
    {
        explicit Window (const juce::String& name)
            : DocumentWindow (name, spectrum::background, DocumentWindow::allButtons)
        {
            setUsingNativeTitleBar (true);
            setContentOwned (new MainComponent(), true);
            setResizable (false, false);
            centreWithSize (getWidth(), getHeight());
            setVisible (true);
        }
        void closeButtonPressed() override { juce::JUCEApplication::getInstance()->systemRequestedQuit(); }
    };

    spectrum::LookAndFeel look;
    std::unique_ptr<Window> window;
};

START_JUCE_APPLICATION (AudioToHeliosApp)
