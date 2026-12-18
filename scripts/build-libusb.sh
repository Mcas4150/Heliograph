#!/bin/bash
# Builds libusb as a static *universal* (arm64 + x86_64) library into deps/libusb/ (lib/libusb-1.0.a, include/).
# CMake picks it up automatically and then builds the app for both architectures. Needs only Xcode's command line tools.
set -euo pipefail
cd "$(dirname "$0")/.."

VERSION=1.0.27
SHA256=ffaa41d741a8a3bee244ac8e54a72ea05bf2879663c098c82fc5757853441575
URL="https://github.com/libusb/libusb/releases/download/v$VERSION/libusb-$VERSION.tar.bz2"
DEPLOY=11.0
ROOT="$PWD/deps/libusb"
WORK=$(mktemp -d)
trap 'rm -rf "$WORK"' EXIT

curl -fsSL -o "$WORK/libusb.tar.bz2" "$URL"
echo "$SHA256  $WORK/libusb.tar.bz2" | shasum -a 256 -c - > /dev/null || { echo "libusb download does not match its checksum"; exit 1; }
tar -xjf "$WORK/libusb.tar.bz2" -C "$WORK"

for arch in arm64 x86_64; do
  mkdir -p "$WORK/build-$arch"
  ( cd "$WORK/build-$arch"
    "$WORK/libusb-$VERSION/configure" --host="$arch-apple-darwin" --disable-shared --enable-static \
        --prefix="$WORK/install-$arch" CFLAGS="-arch $arch -mmacosx-version-min=$DEPLOY -O2" LDFLAGS="-arch $arch" > /dev/null
    make -j 8 > /dev/null
    make install > /dev/null )
done

rm -rf "$ROOT"
mkdir -p "$ROOT/lib" "$ROOT/include"
lipo -create "$WORK/install-arm64/lib/libusb-1.0.a" "$WORK/install-x86_64/lib/libusb-1.0.a" -output "$ROOT/lib/libusb-1.0.a"
cp -R "$WORK/install-arm64/include/libusb-1.0" "$ROOT/include/"
lipo -info "$ROOT/lib/libusb-1.0.a"
