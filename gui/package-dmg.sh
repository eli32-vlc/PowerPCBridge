#!/bin/sh
# Builds PowerPCBridge.app and packages it as a drag-to-Applications disk image.
set -e
here=$(cd "$(dirname "$0")" && pwd)
out=$here/build
app=$out/PowerPCBridge.app
stage=$out/dmg-stage
raw=$out/PowerPCBridge-raw.dmg
dmg=$out/PowerPCBridge.dmg
volume=PowerPCBridge

sh "$here/build.sh"
rm -rf "$stage" "$raw" "$dmg" "$out/dmg-background" "$out/dmg-mount"
mkdir -p "$stage/.background"
cp -R "$app" "$stage/PowerPCBridge.app"
ln -s /Applications "$stage/Applications"
swiftc -O -o "$out/dmg-background" "$here/make-dmg-background.swift"
"$out/dmg-background" "$stage/.background/background.png"

hdiutil create -srcfolder "$stage" -volname "$volume" -fs HFS+ -format UDRW "$raw" >/dev/null
mkdir -p "$out/dmg-mount"
hdiutil attach -readwrite -noverify -noautoopen "$raw" >/dev/null
if osascript >/tmp/powerpcbridge-dmg-layout.log 2>&1 <<'APPLESCRIPT'
tell application "Finder"
  tell disk "PowerPCBridge"
    open
    delay 1
    set current view of container window to icon view
    set toolbar visible of container window to false
    set statusbar visible of container window to false
    set bounds of container window to {240, 160, 1280, 480}
    set opts to icon view options of container window
    set arrangement of opts to not arranged
    set icon size of opts to 112
    set background picture of opts to file ".background:background.png"
    set position of item "PowerPCBridge.app" of container window to {270, 160}
    set position of item "Applications" of container window to {770, 160}
    update without registering applications
    close
  end tell
end tell
APPLESCRIPT
then
  :
else
  echo "package-dmg: Finder layout could not be automated; icons will use Finder defaults" >&2
  cat /tmp/powerpcbridge-dmg-layout.log >&2
fi
hdiutil detach "/Volumes/$volume" -quiet || hdiutil detach "/Volumes/$volume" -force -quiet
rmdir "$out/dmg-mount" 2>/dev/null || true
hdiutil convert "$raw" -format UDZO -imagekey zlib-level=9 -o "$dmg" >/dev/null
rm -f "$raw"
echo "built $dmg"
