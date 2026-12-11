#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)
: "${ANDROID_HOME:?Set ANDROID_HOME to the Android SDK}"
ndk=${ANDROID_NDK_HOME:-"$ANDROID_HOME/ndk/27.2.12479018"}
bundle=$(realpath "${1:?Pass the directory created by android/openworld/prepare.py}")
source="$bundle/native-source"
build="$bundle/native-build"
patch="$bundle/engine.patch"
base=$(python3 - "$bundle/versions.json" <<'PY'
import json, re, sys
from pathlib import Path
value = json.loads(Path(sys.argv[1]).read_text())['android']
if not re.fullmatch(r'[0-9a-f]{40}', value):
    sys.exit('Invalid Android commit in versions.json')
print(value)
PY
)

if [[ ! -e "$source" ]]; then
    staging=$(mktemp -d "$bundle/.native-source-XXXXXX")
    trap 'rm -rf -- "$staging"' EXIT
    git clone --quiet --shared --no-checkout -- "$root" "$staging"
    git -C "$staging" checkout --quiet --detach "$base"
    git -C "$staging" apply "$patch"
    mv "$staging" "$source"
    trap - EXIT
else
    if [[ $(git -C "$source" rev-parse HEAD) != "$base" ]] ||
            ! git -C "$source" apply --reverse --check "$patch"; then
        echo "The isolated engine source no longer matches this bundle. Prepare a new bundle directory." >&2
        exit 1
    fi
fi

git -C "$source" submodule update --init --recursive
"$source/scripts/build/android/build-native.sh" "$build"

out="$bundle/apk-libs/arm64-v8a"
mkdir -p "$out"
"$ndk/toolchains/llvm/prebuilt/linux-x86_64/bin/llvm-strip" --strip-unneeded \
    -o "$out/libopenworld.so.tmp" "$build/GeneralsMD/Code/Main/libopenworld.so"
mv "$out/libopenworld.so.tmp" "$out/libopenworld.so"
