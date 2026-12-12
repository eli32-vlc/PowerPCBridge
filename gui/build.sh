#!/bin/sh
# Builds PowerPCBridge.app, the compatibility layer launcher, into gui/build/.
#
# usage: gui/build.sh [--zip]     --zip also makes build/PowerPCBridge.zip, for a release
#
# Needs Xcode's command line tools (Swift). Apple Silicon only, macOS 14 or
# later; signed for this Mac only (ad hoc), not by a developer ID.
set -e
here=$(cd "$(dirname "$0")" && pwd)
out=$here/build
app=$out/PowerPCBridge.app

rm -rf "$app" "$out/AppIcon.iconset"
mkdir -p "$app/Contents/MacOS" "$app/Contents/Resources"

root=$(cd "$here/.." && pwd)
if [ ! -x "$root/build/cocaine" ]; then
  cmake -S "$root" -B "$root/build" -G Ninja >/dev/null
  cmake --build "$root/build" >/dev/null
fi
clang -O2 -arch arm64 -mmacosx-version-min=14.0 -framework Foundation \
  "$root/gui/shortcut-launcher.m" -o "$app/Contents/Resources/ShortcutLauncher"
cp "$root/build/cocaine" "$app/Contents/Resources/cocaine"
cp "$root/tools/import-sysroot.sh" "$app/Contents/Resources/import-sysroot.sh"
cp "$root/tools/install-software.sh" "$app/Contents/Resources/install-software.sh"
chmod +x "$app/Contents/Resources/cocaine" "$app/Contents/Resources/import-sysroot.sh" "$app/Contents/Resources/install-software.sh" "$app/Contents/Resources/ShortcutLauncher"

swiftc -O -swift-version 5 -target arm64-apple-macos14.0 -parse-as-library \
  -o "$app/Contents/MacOS/PowerPCBridge" "$here"/Sources/*.swift
cp "$here/Info.plist" "$app/Contents/Info.plist"

swiftc -O -o "$out/make-icon" "$here/make-icon.swift"
"$out/make-icon" "$out/AppIcon.iconset"
iconutil -c icns "$out/AppIcon.iconset" -o "$app/Contents/Resources/AppIcon.icns"

codesign --force --sign - "$app"
echo "built $app"

if [ "$1" = "--zip" ]; then
  rm -f "$out/PowerPCBridge.zip"
  ditto -c -k --keepParent "$app" "$out/PowerPCBridge.zip"
  echo "zipped $out/PowerPCBridge.zip"
fi
