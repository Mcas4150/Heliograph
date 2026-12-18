#!/bin/bash
# Builds Release and packs "Audio To Helios" into a disk image: dist/AudioToHelios-<version>.dmg
#
#   scripts/make-dmg.sh                      unsigned (works, but macOS needs the "Open Anyway" step on a downloaded copy)
#   SIGN_ID="Developer ID Application: Your Name (TEAMID)" scripts/make-dmg.sh
#                                            signed with the hardened runtime
#   ... NOTARY_PROFILE=my-profile            also notarised and stapled, so it opens with a double-click
#                                            (one-time setup: xcrun notarytool store-credentials my-profile ...)
set -euo pipefail
cd "$(dirname "$0")/.."

APP_NAME="Audio To Helios"
VERSION=$(grep -E '^project\(' CMakeLists.txt | sed -E 's/.*VERSION ([0-9.]+).*/\1/')
BUILT="build/AudioToHelios_artefacts/Release/$APP_NAME.app"
STAGE=$(mktemp -d)
OUT="dist/AudioToHelios-$VERSION.dmg"
trap 'rm -rf "$STAGE"' EXIT

cmake -B build -DCMAKE_BUILD_TYPE=Release > /dev/null
cmake --build build -j 8

cp -R "$BUILT" "$STAGE/"
APP="$STAGE/$APP_NAME.app"
ln -s /Applications "$STAGE/Applications"

if [ -n "${SIGN_ID:-}" ]; then
  codesign --force --deep --options runtime --timestamp --entitlements scripts/entitlements.plist -s "$SIGN_ID" "$APP"
else
  codesign --force --deep -s - "$APP"        # ad-hoc: a valid signature, but not an identity macOS trusts
  cat > "$STAGE/If macOS will not open it.txt" <<'TXT'
1. Drag "Audio To Helios" into Applications.
2. Double-click it. If macOS says it cannot be opened, click Done.
3. Open System Settings > Privacy & Security, scroll to the bottom, and click "Open Anyway" next to Audio To Helios.
4. Confirm. You only need to do this once.

The first time it starts, macOS asks to use the microphone: click Allow (that is how it reads your audio input).
TXT
fi

mkdir -p dist
rm -f "$OUT"
hdiutil create -volname "$APP_NAME" -srcfolder "$STAGE" -format UDZO -fs HFS+ -ov "$OUT" > /dev/null

if [ -n "${SIGN_ID:-}" ]; then
  codesign --force --timestamp -s "$SIGN_ID" "$OUT"
  if [ -n "${NOTARY_PROFILE:-}" ]; then
    xcrun notarytool submit "$OUT" --keychain-profile "$NOTARY_PROFILE" --wait
    xcrun stapler staple "$OUT"
  fi
fi

echo "Built $OUT ($(du -h "$OUT" | cut -f1))"
