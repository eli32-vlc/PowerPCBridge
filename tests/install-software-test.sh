#!/bin/sh
# Checks the bottle software installer with synthetic package and app inputs.
set -eu
here=$(cd "$(dirname "$0")/.." && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT

root=$work/root
mkdir -p "$root"

# A bundle-style Leopard package: Contents/Archive.pax.gz with a cpio tree.
mkdir -p "$work/payloadtree/Applications" "$work/Bundle.pkg/Contents"
echo bundle-package-ok >"$work/payloadtree/Applications/BundleResult.txt"
(cd "$work/payloadtree" && bsdtar -cf "$work/archive.pax" .)
gzip -c "$work/archive.pax" >"$work/Bundle.pkg/Contents/Archive.pax.gz"
"$here/tools/install-software.sh" "$root" "$work/Bundle.pkg" >/dev/null
cmp "$work/payloadtree/Applications/BundleResult.txt" "$root/Applications/BundleResult.txt"

# A flat xar package whose Payload member is a gzip-compressed cpio tree.
mkdir -p "$work/flatroot/Library"
echo flat-package-ok >"$work/flatroot/Library/FlatResult.txt"
(cd "$work/flatroot" && bsdtar -cf - .) | gzip -c >"$work/Payload"
(cd "$work" && xar -cf Flat.pkg Payload)
"$here/tools/install-software.sh" "$root" "$work/Flat.pkg" >/dev/null
cmp "$work/flatroot/Library/FlatResult.txt" "$root/Library/FlatResult.txt"

# A disk image containing an application bundle is copied into Applications.
mkdir -p "$work/dmgroot/Test App.app/Contents/MacOS"
echo app-ok >"$work/dmgroot/Test App.app/Contents/MacOS/Test App"
hdiutil create -volname Software -srcfolder "$work/dmgroot" -ov -format UDRW \
  "$work/software.dmg" >/dev/null
"$here/tools/install-software.sh" "$root" "$work/software.dmg" >/dev/null
cmp "$work/dmgroot/Test App.app/Contents/MacOS/Test App" \
  "$root/Applications/Test App.app/Contents/MacOS/Test App"

echo install-software-test-ok
