// Audio To Helios: pick an audio input device, map its channels to X / Y / R / G / B, and stream them to a Helios laser DAC.
// One audio sample = one laser point (resampled to the DAC's points-per-second). Output always starts OFF.

#include <juce_audio_utils/juce_audio_utils.h>
#include "HeliosStreamer.h"
#include "Spectrum.h"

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

            const float rx = std::clamp (v[X], -1.0f, 1.0f), ry = std::clamp (v[Y], -1.0f, 1.0f);
            trackMotion (rx, ry);

            // A beam that is not moving is blanked: a parked beam (silence, a DC offset, a stalled source) is the hazard here.
            const float on = staticBeam.load (std::memory_order_relaxed) ? 0.0f : gain;

            LaserPoint cur;
            cur.x = (flipX ? -rx : rx) * scale;
            cur.y = (flipY ? -ry : ry) * scale;
            cur.r = std::clamp (v[R], 0.0f, 1.0f) * on;
            cur.g = std::clamp (v[G], 0.0f, 1.0f) * on;
            cur.b = std::clamp (v[B], 0.0f, 1.0f) * on;

            // Linear resample from the audio rate to the DAC's points per second.
            while (pos < 1.0)
            {
                const auto t = (float) pos;
                LaserPoint p;
                p.x = prev.x + (cur.x - prev.x) * t;  p.y = prev.y + (cur.y - prev.y) * t;
                p.r = prev.r + (cur.r - prev.r) * t;  p.g = prev.g + (cur.g - prev.g) * t;  p.b = prev.b + (cur.b - prev.b) * t;
                scopeRing.push (p);
                if (send)
                    heliosRing.push (p);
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
    LaserPoint prev;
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
        setSize (670, 402);
        startTimerHz (30);
    }

    ~MainComponent() override
    {
        stopTimer();
        setOutput (false);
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
            { cardRouting, "ROUTING", spectrum::cyan,    "input channel for each signal" },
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
        static const char* names[] = { "X", "Y", "RED", "GREEN", "BLUE" };
        const juce::Colour cols[] = { spectrum::text, spectrum::text, juce::Colour (0xffff6b6b), spectrum::green, juce::Colour (0xff6aa8ff) };
        for (int s = 0; s < AudioToLaser::numSlots; ++s)
        {
            g.setFont (headFont);
            g.setColour (cols[s]);
            g.drawText (names[s], signalLabel[s], juce::Justification::centredLeft);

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

        paintScope (g);

        // status lamp
        spectrum::lamp (g, juce::Rectangle<float> (14.0f, (float) statusLabel.getY() + 7.0f, 6.0f, 6.0f), lampColour);
    }

    void resized() override
    {
        constexpr int pad = 10, leftW = 360, rightW = 280;
        cardInput   = { pad, 10, leftW, 62 };
        cardRouting = { pad, 80, leftW, 82 };
        cardOutput  = { pad, 170, leftW, 134 };
        cardDac     = { pad, 312, leftW, 56 };
        const int rx = pad + leftW + pad;
        cardScope = { rx, 10, rightW, rightW };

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

        blankButton.setBounds (rx, 298, rightW, 30);
        outputButton.setBounds (rx, 336, rightW, 32);
        statusLabel.setBounds (pad + 14, 374, getWidth() - 2 * pad - 14, 20);
    }

private:
    void paintScope (juce::Graphics& g)
    {
        spectrum::plate (g, cardScope.toFloat(), 10.0f);
        const auto screen = cardScope.reduced (7);
        spectrum::recess (g, screen.toFloat(), 6.0f);

        g.setColour (spectrum::panelEdge);
        for (int i = 1; i < 4; ++i)
        {
            const float fx = (float) screen.getX() + (float) screen.getWidth() * (float) i / 4.0f;
            const float fy = (float) screen.getY() + (float) screen.getHeight() * (float) i / 4.0f;
            g.drawLine (fx, (float) screen.getY() + 4.0f, fx, (float) screen.getBottom() - 4.0f, i == 2 ? 1.0f : 0.5f);
            g.drawLine ((float) screen.getX() + 4.0f, fy, (float) screen.getRight() - 4.0f, fy, i == 2 ? 1.0f : 0.5f);
        }

        const auto area = screen.toFloat().reduced (6.0f);
        for (const auto& p : scope)
        {
            const bool lit = p.r > 0.02f || p.g > 0.02f || p.b > 0.02f;
            g.setColour (lit ? juce::Colour::fromFloatRGBA (std::min (1.0f, p.r * 3.0f), std::min (1.0f, p.g * 3.0f),
                                                            std::min (1.0f, p.b * 3.0f), 1.0f)
                             : juce::Colour (0x38808aa0));
            g.fillRect (area.getX() + (p.x * 0.5f + 0.5f) * area.getWidth() - 1.0f,
                        area.getY() + (0.5f - p.y * 0.5f) * area.getHeight() - 1.0f, 2.0f, 2.0f);
        }

        g.setFont (juce::Font (juce::FontOptions (10.0f, juce::Font::bold)).withExtraKerningFactor (0.14f));
        g.setColour (spectrum::label.withAlpha (0.7f));
        g.drawText ("PREVIEW", screen.reduced (10, 7).withHeight (12), juce::Justification::centredLeft);

        const bool noInput = bridge.numInputs.load() == 0;
        if (noInput || bridge.staticBeam.load() || bridge.blank.load())
        {
            const juce::String msg = noInput ? "NO INPUT" : bridge.blank.load() ? "BLANK" : "BLANKED  -  NO MOTION";
            auto badge = screen.reduced (10, 9).removeFromBottom (18).withSizeKeepingCentre (msg.length() * 8 + 22, 18);
            g.setColour (spectrum::background.withAlpha (0.8f));
            g.fillRoundedRectangle (badge.toFloat(), 9.0f);
            g.setColour (spectrum::yellow);
            g.drawText (msg, badge, juce::Justification::centred);
        }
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
        // Pull what the audio thread produced for the preview.
        LaserPoint tmp[2048];
        for (int got; (got = bridge.scopeRing.pop (tmp, 2048)) > 0;)
            for (int i = 0; i < got; ++i)
            {
                if ((int) scope.size() < kScopePoints)
                    scope.push_back (tmp[i]);
                else
                    scope[scopeWrite++ % kScopePoints] = tmp[i];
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
        p->setValue ("dac", dacBox.getSelectedId() <= 1 ? juce::String() : dacBox.getText());
        p->saveIfNeeded();
    }

    static constexpr int kScopePoints = 1500;

    juce::ApplicationProperties settings;
    juce::AudioDeviceManager deviceManager;
    AudioToLaser bridge;

    juce::ComboBox inputBox, channelBox[AudioToLaser::numSlots], dacBox;
    juce::Label statusLabel;
    juce::Slider sizeSlider, brightSlider, ppsSlider;
    juce::TextButton setupButton, flipX, flipY, bipolar, rescan, blankButton, outputButton;
    juce::TooltipWindow tooltips { this, 600 };

    juce::Rectangle<int> cardInput, cardRouting, cardOutput, cardDac, cardScope;
    juce::Rectangle<int> signalLabel[AudioToLaser::numSlots], meter[AudioToLaser::numSlots], sliderLabel[3];
    juce::String sliderName[3], inputInfo, wantedDac, note;
    juce::Colour lampColour { spectrum::label };
    std::vector<LaserPoint> scope;
    size_t scopeWrite = 0;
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
