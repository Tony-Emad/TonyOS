#!/bin/sh
# Builds "TonyX.app" into ./build (Bluetooth needs the bundle's Info.plist).
# Signing: ad-hoc by default. macOS ties Accessibility / Screen Recording
# permissions and the Keychain item to the signature, so an ad-hoc rebuild may
# ask again. For a stable identity: CODESIGN_IDENTITY="Apple Development: you" scripts/build_app.sh
set -eu
cd "$(dirname "$0")/.."
swift build -c release
APP="build/TonyX.app"
rm -rf "$APP"
mkdir -p "$APP/Contents/MacOS" "$APP/Contents/Resources"
cp "$(swift build -c release --show-bin-path)/TonyX" "$APP/Contents/MacOS/TonyX"
strip -S -x "$APP/Contents/MacOS/TonyX"  # debug symbols hold the builder's home folder path
cp Resources/Info.plist "$APP/Contents/Info.plist"
cp Resources/AppIcon.icns "$APP/Contents/Resources/AppIcon.icns"
# A real identity keeps Keychain access and macOS permissions across rebuilds; ad-hoc otherwise
ID="${CODESIGN_IDENTITY:-$(security find-identity -v -p codesigning 2>/dev/null | sed -n 's/.*"\(Apple Development[^"]*\)".*/\1/p' | head -1)}"
codesign --force --options runtime --sign "${ID:--}" "$APP"
echo "Signed with: ${ID:-ad-hoc}"
echo "Built $APP"
echo "Install: cp -R \"$APP\" /Applications/ && open \"/Applications/TonyX.app\""
