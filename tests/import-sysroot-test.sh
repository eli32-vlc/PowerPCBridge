#!/bin/sh
# Tests the Leopard importer with a synthetic package payload. The fixture
# contains only placeholder files, never Apple system content.
set -eu

here=$(cd "$(dirname "$0")" && pwd)
work=$(mktemp -d /tmp/powerpcbridge-import-test.XXXXXX)
trap 'rm -rf "$work"' EXIT

payload=$work/payload
xarstage=$work/xarstage
dvd=$work/dvd
root=$work/root
mkdir -p "$payload/usr/lib" "$payload/System/Library/CoreServices" \
  "$xarstage" "$dvd/System/Installation/Packages"

echo placeholder-dyld > "$payload/usr/lib/dyld"
cat > "$payload/System/Library/CoreServices/SystemVersion.plist" <<'EOF'
<?xml version="1.0" encoding="UTF-8"?>
<plist version="1.0"><dict><key>ProductVersion</key><string>10.5.8</string></dict></plist>
EOF

(cd "$payload" && find . | cpio -o -c 2>/dev/null | gzip -c > "$xarstage/Payload")
(cd "$xarstage" && bsdtar -cf "$dvd/System/Installation/Packages/BaseSystem.pkg" --format xar Payload)

output=$work/import.out
sh "$here/../tools/import-sysroot.sh" "$dvd" "$root" > "$output" 2>&1 || {
  cat "$output"
  echo "synthetic sysroot import failed"
  exit 1
}

[ "$(cat "$root/usr/lib/dyld")" = "placeholder-dyld" ] || {
  echo "imported dyld placeholder did not round trip"
  exit 1
}
grep -q "Mac OS X 10.5.8" "$output" || {
  cat "$output"
  echo "import did not report the fixture version"
  exit 1
}
echo "synthetic sysroot import passed"
