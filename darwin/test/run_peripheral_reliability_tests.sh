#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")/../.."
flutter_root="${FLUTTER_ROOT:-$(cd "$(dirname "$(command -v flutter)")/.." && pwd)}"
engine="$flutter_root/bin/cache/artifacts/engine"
frameworks=""
for dir in "$engine"/darwin-x64 "$engine"/darwin-arm64; do
  [ -d "$dir" ] || continue
  found="$(find "$dir" -maxdepth 3 -type d -name FlutterMacOS.framework -print -quit)"
  if [ -n "$found" ]; then
    frameworks="$(dirname "$found")"
    break
  fi
done
if [ -z "$frameworks" ]; then
  echo "FlutterMacOS.framework not found under $engine" >&2
  exit 1
fi
test_dir="$(mktemp -d)"
trap 'rm -rf "$test_dir"' EXIT
swiftc -F "$frameworks" -framework FlutterMacOS -framework CoreBluetooth \
  -Xlinker -rpath -Xlinker "$frameworks" \
  darwin/universal_ble/Sources/universal_ble/*.swift \
  darwin/test/peripheral_reliability_test.swift -o "$test_dir/peripheral-tests"
"$test_dir/peripheral-tests"
