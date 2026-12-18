#!/usr/bin/env bash
# From the repository root, after building the three documented variants.
set -euo pipefail
tmp="$(mktemp -d)"
trap 'rm -f "$tmp/check"; rmdir "$tmp"' EXIT
clang++ -std=c++17 -O2 Tests/HostRecall/AudioUnit.cpp -framework AudioToolbox -framework CoreFoundation -o "$tmp/check"
for count in 4 9 16 25 36 49 64; do
    "$tmp/check" "Build/AmbVerb_artefacts/Release/AU/AmbVerb.component/Contents/MacOS/AmbVerb" "$count"
    "$tmp/check" "Build-HOA/AmbVerb_artefacts/Release/AU/AmbVerb HOA.component/Contents/MacOS/AmbVerb HOA" "$count" hoa
done
"$tmp/check" "Build-Stereo/AmbVerb_artefacts/Release/AU/AmbVerb Stereo.component/Contents/MacOS/AmbVerb Stereo" 2 stereo
