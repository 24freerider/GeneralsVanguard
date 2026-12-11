#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)
build=${1:-"$root/build/android-arm64"}
base=https://raw.githubusercontent.com/MYSOREZ/GeneralsZH-Android-Port/aeaaf33727eef5e4ba4ab11ccc9a3f7a75867a7e/Core/Libraries/Source/d3d8gles/angle-prebuilt/arm64-v8a
mkdir -p "$build/apk-libs/arm64-v8a" "$build/apk-assets"
stage=$(mktemp -d)
trap 'rm -rf "$stage"' EXIT

fetch() {
    local name=$1 hash=$2
    local output="$build/apk-libs/arm64-v8a/$name"
    if ! printf '%s  %s\n' "$hash" "$output" | sha256sum --check --status; then
        curl --fail --location --retry 2 "$base/$name" --output "$stage/$name"
        printf '%s  %s\n' "$hash" "$stage/$name" | sha256sum --check
        install -m 755 "$stage/$name" "$output"
    fi
}
fetch libEGL_angle.so 68bec582dab9f2466ca83d80babbb65a334c09a9e85ef83aa3448ba22990268b
fetch libGLESv2_angle.so f85d6f551069a88757859088a88a3456fdfe4ac54e9c18a3c7fb533e9753efe2
install -m 644 "$root/android/ANGLE-LICENSE.txt" "$build/apk-assets/"
