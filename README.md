# Heliograph

An XY oscilloscope that is also a laser bridge. Choose an **audio input device**, map its channels to **X, Y, R, G, B** (or X, Y and a Z
blanking input, like a scope or a Vectrex), and Heliograph draws them on a Cerberus-style scope and streams them to a **Helios laser DAC**
(USB or IDN). One audio sample becomes one laser point, resampled to the DAC's points-per-second. Built with JUCE; macOS first, Windows should
follow (see below).

The idea: a DAW or a Eurorack interface sends the laser signals as audio (X Y R G B, the channel order Cerberus Laser uses; X and Y are
+/-5 V full scale), and this app is the bridge to the DAC. The scope works without a DAC.

## Install (Mac)

Works on Apple Silicon and Intel Macs (macOS 11 or later). No driver needed.

1. Open `Heliograph-<version>.dmg` and drag **Heliograph** into Applications.
2. Open it. The first time, macOS asks to use the microphone: click **Allow** (that is how the app reads your audio input).
   If macOS says it can't open the app, see *If macOS will not open it* in the disk image: System Settings > Privacy & Security > **Open Anyway**.
3. Plug in the Helios DAC, pick your audio input, press **OUTPUT**.

## Make the disk image

```bash
scripts/make-dmg.sh                       # dist/Heliograph-<version>.dmg, unsigned
SIGN_ID="Developer ID Application: Name (TEAMID)" NOTARY_PROFILE=my-profile scripts/make-dmg.sh   # signed + notarised: opens with a double-click
```

## Build from source (macOS)

```bash
scripts/build-libusb.sh      # once: builds a universal static libusb into deps/ (downloads libusb 1.0.27, checksum checked) -> universal app
#   or: brew install libusb  # skip the line above: builds for this Mac's architecture only
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j 8
open "build/Heliograph_artefacts/Release/Heliograph.app"
```

JUCE is taken from `~/Downloads/Software/JUCE`; pass `-DJUCE_DIR=...` to use another checkout.

## Use

1. Pick the input device in the Input card; *Setup* opens sample rate, buffer size and the enabled channels (a loopback device such as BlackHole carries a DAW's output in).
2. X and Y follow the Eurorack / Cerberus convention: **+/-5 V is full scale** (with 10 V = 1.0 in the audio, that is +/-0.5 of a sample). Colours and Z: 0..10 V.
   Map **Input n** to X / Y / R / G / B. *Input n* is the n-th **enabled** channel of the device. Defaults: 1 2 3 4 5.
   An unmapped X or Y sits at the centre; an unmapped colour is fully on, so a stereo X/Y source draws a white figure.
3. **Colour mode** (below the routing): *RGB laser* reads inputs 3, 4, 5 as red, green, blue. *Green scope* and *Vectrex* work like a real
   oscilloscope or a Vectrex: input 3 is the **Z axis** (beam on / blanking, 0 = dark) and the beam has a fixed colour (green, or blue-white).
   The preview is an X/Y phosphor scope in the same colours, so the app also works as a plain XY oscilloscope with no DAC attached.
4. Colours (and Z) are read as 0..1 (negative = off). Tick *Colour -1..1* if your source is bipolar.
5. **Scope**: *Grid* shows or hides the graticule. *Pop out* opens the scope in its own resizable window with *Pin* (stay above other windows).
   *Overlay* turns it into a transparent, always-on-top square that draws only the beam over whatever is behind it (a video, a DAW). Drag it
   anywhere, resize from the corner; its buttons (Grid, Click-through, Window, close) appear while the mouse is over it. *Click-through* lets
   clicks pass to the apps underneath; close the overlay with the main window's *Pop out* button.
6. Check the preview, then press **OUTPUT**. It always starts **off** and is never remembered.

Controls: Size, Brightness (applies to all colours), Rate (points per second, the DAC's scan rate; mind your scanners' limit), Flip X / Y, *Blank* (keeps
scanning, beam dark: for aligning), DAC choice and Rescan.

## Safety behaviour

- Output starts off every launch; *Brightness* defaults to 0.25.
- **A beam that is not moving is blanked.** If X/Y move less than 1 % of full scale over 25 ms (silence, a DC offset, a stalled source) the
  colours are forced to zero. The status line says so.
- If the audio device stops delivering while the output is on, the output switches itself off (the DAC would otherwise loop its last frame).
- The DAC is held by this process while output is on; only one copy of the app runs at a time. Other Helios software (including Cerberus
  Laser) cannot open it then.

## Layout

- `Source/Main.cpp`: the app (audio callback, window).
- `Source/Spectrum.h`: the look, copied from Cerberus Laser's `Source/Spectrum.h` (flat dark cards, one accent colour per area).
- `Helios/`: copy of Cerberus Laser's `Core/HeliosHub.h`, `HeliosStreamer.*`, `HeliosDriver.cpp`, `PointRing.h` (standard library only).
- `third_party/helios/`: the Helios SDK (MIT), copy of Cerberus Laser's.

The folder is self-contained: move it anywhere and it builds. The copied Helios files are not kept in sync automatically.

## Windows (built by CI, untested on a real PC)

`.github/workflows/build.yml` builds a Windows `Heliograph.exe` (static libusb from vcpkg, static C runtime, JUCE fetched at a pinned version)
and the macOS disk image on GitHub's runners. Push to `main` (or run the workflow by hand) and download the zip / dmg from the run's
artifacts; push a tag like `v0.1.0` and a GitHub Release is created with both.

To build locally on Windows: install Visual Studio 2022 (Desktop C++), `vcpkg install libusb:x64-windows-static`, then
`cmake -B build -G "Visual Studio 17 2022" -A x64 -DLIBUSB_LIB=<vcpkg>/installed/x64-windows-static/lib/libusb-1.0.lib` and
`cmake --build build --config Release`.

Not yet checked on real hardware: the USB driver (the Helios may need a WinUSB driver installed once with Zadig), multi-channel inputs
(use ASIO or a virtual audio cable such as VB-Cable) and the overlay window. An unsigned `.exe` shows a SmartScreen warning: *More info*, then *Run anyway*.
