#!/bin/sh
# Installs a Leopard-era application or simple installer package into a bottle.
#
# usage: install-software.sh <system root> <app, package or disk image>
set -eu

root=${1:?usage: install-software.sh <system root> <app, package or disk image>}
src=${2:?usage: install-software.sh <system root> <app, package or disk image>}
apps=$root/Applications
mkdir -p "$apps"

mount=
cleanup() {
  if [ -n "$mount" ]; then
    hdiutil detach "$mount" -quiet || true
    rmdir "$mount" 2>/dev/null || true
  fi
}
trap cleanup EXIT

copy_app() {
  app=$1
  base=$(basename "$app")
  dest=$apps/$base
  if [ -e "$dest" ]; then
    echo "install-software: $base is already installed" >&2
    return 1
  fi
  echo "copying $base"
  ditto "$app" "$dest"
  echo "installed $base in Applications"
}

extract_pax() {
  archive=$1
  gunzip -c "$archive" | bsdtar -x -o -C "$root" -f -
}

install_bundle_pkg() {
  pkg=$1
  archive=
  if [ -f "$pkg/Contents/Archive.pax.gz" ]; then
    archive=$pkg/Contents/Archive.pax.gz
  else
    archive=$(find "$pkg" -name Archive.pax.gz -print | head -1)
  fi
  if [ -z "$archive" ]; then
    echo "install-software: $pkg has no Archive.pax.gz payload" >&2
    return 1
  fi
  echo "unpacking $(basename "$pkg")"
  extract_pax "$archive"
}

install_flat_pkg() {
  pkg=$1
  list=$(mktemp)
  bsdtar -tf "$pkg" 2>/dev/null | grep -E '(^|/)Payload$' >"$list" || true
  if [ ! -s "$list" ]; then
    rm -f "$list"
    echo "install-software: $pkg has no installable payload" >&2
    return 1
  fi
  echo "unpacking $(basename "$pkg")"
  status=0
  while IFS= read -r payload; do
    bsdtar -xOf "$pkg" "$payload" | bsdtar -x -o -C "$root" -f - || status=1
  done <"$list"
  rm -f "$list"
  return $status
}

install_pkg() {
  pkg=$1
  case $(basename "$pkg") in
    *.mpkg|*.mpkg/)
      list=$(mktemp)
      find "$pkg" -name '*.pkg' -print >"$list"
      status=0
      while IFS= read -r subpkg; do
        install_pkg "$subpkg" || status=1
      done <"$list"
      rm -f "$list"
      return $status
      ;;
    *)
      if [ -d "$pkg" ]; then
        install_bundle_pkg "$pkg"
      else
        install_flat_pkg "$pkg"
      fi
      ;;
  esac
  echo "installed $(basename "$pkg")"
}

install_tree() {
  tree=$1
  packages=$(mktemp)
  appsfound=$(mktemp)
  find "$tree" -maxdepth 4 \( -name '*.pkg' -o -name '*.mpkg' \) -print >"$packages" 2>/dev/null || true
  find "$tree" -maxdepth 3 -type d -name '*.app' -print >"$appsfound" 2>/dev/null || true
  installed=0
  while IFS= read -r pkg; do
    install_pkg "$pkg" && installed=1
  done <"$packages"
  if [ ! -s "$packages" ]; then
    while IFS= read -r app; do
      copy_app "$app" && installed=1
    done <"$appsfound"
  fi
  rm -f "$packages" "$appsfound"
  if [ "$installed" -eq 0 ]; then
    echo "install-software: no application or installable package found" >&2
    return 1
  fi
}

case $(printf '%s' "$src" | tr '[:upper:]' '[:lower:]') in
  *.dmg|*.iso|*.cdr|*.img)
    mount=$(mktemp -d)
    hdiutil attach -readonly -nobrowse -noautoopen -noverify -mountpoint "$mount" "$src" >/dev/null
    install_tree "$mount"
    ;;
  *.app)
    copy_app "$src"
    ;;
  *.pkg|*.mpkg)
    install_pkg "$src"
    ;;
  *)
    install_tree "$src"
    ;;
esac
