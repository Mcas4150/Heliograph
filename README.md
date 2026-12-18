# Audio To Helios

A small standalone app: choose an **audio input device**, map its channels to **X, Y, R, G, B**, and it streams them to a **Helios laser DAC**
(USB or IDN). One audio sample becomes one laser point, resampled to the DAC's points-per-second. Built with JUCE; macOS first, Windows
should follow (see below).

The idea: a DAW or a Eurorack interface sends the five laser signals as audio (the same channel order Cerberus Laser uses: X Y R G B), and
this app is the bridge to the DAC.

## Install (Mac)

Works on Apple Silicon and Intel Macs (macOS 11 or later). No driver needed.

1. Open `AudioToHelios-<version>.dmg` and drag **Audio To Helios** into Applications.
2. Open it. The first time, macOS asks to use the microphone: click **Allow** (that is how the app reads your audio input).
   If macOS says it can't open the app, see *If macOS will not open it* in the disk image: System Settings > Privacy & Security > **Open Anyway**.
3. Plug in the Helios DAC, pick your audio input, press **OUTPUT**.

## Make the disk image

```bash
scripts/make-dmg.sh                       # dist/AudioToHelios-<version>.dmg, unsigned
SIGN_ID="Developer ID Application: Name (TEAMID)" NOTARY_PROFILE=my-profile scripts/make-dmg.sh   # signed + notarised: opens with a double-click
```

## Build from source (macOS)

```bash
scripts/build-libusb.sh      # once: builds a universal static libusb into deps/ (downloads libusb 1.0.27, checksum checked) -> universal app
#   or: brew install libusb  # skip the line above: builds for this Mac's architecture only
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j 8
open "build/AudioToHelios_artefacts/Release/Audio To Helios.app"
```

JUCE is taken from `~/Downloads/Software/JUCE`; pass `-DJUCE_DIR=...` to use another checkout.

## Use

1. Pick the input device in the Input card; *Setup* opens sample rate, buffer size and the enabled channels (a loopback device such as BlackHole carries a DAW's output in).
2. Map **Input n** to X / Y / R / G / B. *Input n* is the n-th **enabled** channel of the device. Defaults: 1 2 3 4 5.
   An unmapped X or Y sits at the centre; an unmapped colour is fully on, so a stereo X/Y source draws a white figure.
3. Colours are read as 0..1 (negative = off). Tick *Colours are -1..1* if your source is bipolar.
4. Check the preview, then press **LASER OUTPUT**. It always starts **off** and is never remembered.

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

## Windows (not built yet)

The CMake file has the Windows branches (IDN `plt-windows.cpp`, Winsock, libusb path via `-DLIBUSB_LIB=...`); nothing in `Main.cpp` is
platform specific. Expect to need libusb (vcpkg or the release zip) and possibly a WinUSB driver for the Helios via Zadig.
