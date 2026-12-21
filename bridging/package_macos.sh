#!/bin/bash
# Package the build in build/ as "PrusaSlicer Bridging.app" in a DMG that installs next to a stock PrusaSlicer.
#
# The fork has its own bundle name and identifier (version.inc) and keeps its settings in
# ~/Library/Application Support/PrusaSlicer-Bridging (SLIC3R_APP_FULL_NAME in libslic3r.h). On first start it offers
# to copy the profiles of an installed PrusaSlicer; the PrusaSlicer folder is only read.
#
# Signing: with a "Developer ID Application" identity in the keychain the app and DMG are signed (hardened runtime)
# and, when the notarytool profile $NOTARY_PROFILE (default squishy-notary) exists, notarized and stapled, so the DMG
# opens on another Mac without a Gatekeeper warning. Otherwise the app is signed ad hoc (fine on this Mac only).
#
# Usage: bridging/package_macos.sh            (run `ninja` in build/ first)
# Output: build/package/PrusaSlicer-Bridging-<version>-arm64.dmg
set -euo pipefail

ROOT=$(cd "$(dirname "$0")/.." && pwd)
BUILD=$ROOT/build
NAME="PrusaSlicer Bridging"
VERSION=$(sed -n 's/^set(SLIC3R_VERSION "\(.*\)")/\1/p' "$ROOT/version.inc")
OUT=$BUILD/package
APP="$OUT/$NAME.app"
DMG="$OUT/PrusaSlicer-Bridging-$VERSION-arm64.dmg"
PROFILE=${NOTARY_PROFILE:-squishy-notary}
SIGN_ID=$(security find-identity -v -p codesigning | grep -oE '"Developer ID Application[^"]*"' | head -1 | tr -d '"' || true)

[ -x "$BUILD/src/PrusaSlicer" ] || { echo "No build/src/PrusaSlicer: build first." >&2; exit 1; }

rm -rf "$OUT"
mkdir -p "$APP/Contents/MacOS" "$APP/Contents/Resources"
cp "$BUILD/src/PrusaSlicer" "$APP/Contents/MacOS/PrusaSlicer"
# Started under this name, the same binary opens as the G-code viewer.
ln -s PrusaSlicer "$APP/Contents/MacOS/PrusaGCodeViewer"
cp "$BUILD/src/Info.plist" "$APP/Contents/Info.plist"
printf 'APPL????' > "$APP/Contents/PkgInfo"
# Resources (profiles, icons, shaders, translations), found by the app at Contents/Resources.
rsync -a --exclude '.DS_Store' --exclude '*.po' --exclude '*.pot' "$ROOT/resources/" "$APP/Contents/Resources/"
# Bundle and document icons are looked up at the top of Contents/Resources.
cp "$ROOT/resources/icons/"*.icns "$APP/Contents/Resources/"

if [ -n "$SIGN_ID" ]; then
  echo "Signing with: $SIGN_ID"
  codesign --force --timestamp --options runtime \
    --entitlements "$ROOT/src/platform/osx/entitlements.plist" --sign "$SIGN_ID" "$APP"
else
  echo "No Developer ID identity: signing ad hoc (runs on this Mac only)."
  codesign --force --sign - "$APP"
fi
codesign --verify --strict --deep "$APP"

# DMG with an Applications link to drag the app to.
STAGE=$(mktemp -d)
cp -R "$APP" "$STAGE/"
ln -s /Applications "$STAGE/Applications"
hdiutil create -quiet -volname "$NAME $VERSION" -srcfolder "$STAGE" -ov -format UDZO "$DMG"
rm -rf "$STAGE"

if [ -n "$SIGN_ID" ]; then
  codesign --force --timestamp --sign "$SIGN_ID" "$DMG"
  if xcrun notarytool history --keychain-profile "$PROFILE" >/dev/null 2>&1; then
    echo "Notarizing (profile $PROFILE)..."
    xcrun notarytool submit "$DMG" --keychain-profile "$PROFILE" --wait
    xcrun stapler staple "$DMG"
    spctl --assess --type open --context context:primary-signature -v "$DMG"
  else
    echo "Not notarized: no notarytool profile '$PROFILE'."
  fi
fi
echo "$DMG"
