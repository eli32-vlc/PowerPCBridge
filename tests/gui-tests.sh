#!/bin/sh
# Builds and runs the launcher's architecture and Mach-O inspection tests.
# usage: gui-tests.sh <path to cocaine> [work directory]
set -eu

cocaine=${1:?usage: gui-tests.sh <path to cocaine> [work directory]}
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/.." && pwd)
work=${2:-$(mktemp -d)}
mkdir -p "$work"

swiftc -O -swift-version 5 -target arm64-apple-macos14.0 -parse-as-library \
  "$root/gui/Sources/Shell.swift" \
  "$root/gui/Sources/Model.swift" \
  "$root/gui/Sources/Compatibility.swift" \
  "$root/tests/gui-architectures.swift" \
  -o "$work/gui-tests"
"$work/gui-tests" "$cocaine"
