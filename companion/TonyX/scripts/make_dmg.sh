#!/bin/sh
# Builds TonyX.app and packs it into build/TonyX-<version>.dmg
# (drag TonyX into Applications). Run: scripts/make_dmg.sh
set -eu
cd "$(dirname "$0")/.."
scripts/build_app.sh
VER=$(/usr/libexec/PlistBuddy -c "Print CFBundleShortVersionString" Resources/Info.plist)
STAGE=build/dmg
DMG="build/TonyX-$VER.dmg"
rm -rf "$STAGE" "$DMG"
mkdir -p "$STAGE"
cp -R build/TonyX.app "$STAGE/"
ln -s /Applications "$STAGE/Applications"
hdiutil create -volname "TonyX" -srcfolder "$STAGE" -fs HFS+ -format UDZO -ov "$DMG" >/dev/null
rm -rf "$STAGE"
# Sign the image too when an identity is available
ID="${CODESIGN_IDENTITY:-$(security find-identity -v -p codesigning 2>/dev/null | sed -n 's/.*"\(\(Developer ID Application\|Apple Development\)[^"]*\)".*/\1/p' | head -1)}"
[ -n "$ID" ] && codesign --force --sign "$ID" "$DMG"
echo "Built $DMG"
