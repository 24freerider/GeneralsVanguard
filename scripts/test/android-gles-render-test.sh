#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)
renderer="$root/android/renderer/d3d8gles"
dxvk="$root/references/fbraz3-dxvk/include/native"
test_dir=$(mktemp -d)
trap 'rm -rf "$test_dir"' EXIT

read -r -a sdl_cflags <<< "$(pkg-config --cflags sdl3)"
read -r -a sdl_libs <<< "$(pkg-config --libs sdl3)"
gles_include=${GLES_INCLUDE_DIR:-/usr/include}
gles_library=${GLES_LIBRARY:-"$(pkg-config --variable=libdir glesv2)/libGLESv2.so"}
ln -s "$gles_library" "$test_dir/libGLESv3.so"

"${CXX:-c++}" -std=c++20 -O1 -pthread -I"$root/Generals/Code/CompatLib/Include" \
    -I"$root/Core/Libraries/Source/WWVegas/WWLib" \
    -I"$dxvk" -I"$dxvk/windows" -I"$dxvk/directx" \
    -I"$renderer/include" -I"$renderer/src" -I"$gles_include" "${sdl_cflags[@]}" \
    "$renderer/src/d3d8gles.cpp" "$renderer/src/gles_dispatch.cpp" "$renderer/src/gles_thread.cpp" \
    "$root/scripts/test/android-gles-render-test.cpp" \
    "${sdl_libs[@]}" -ldl -o "$test_dir/render-test"

cd "$test_dir"
export LD_LIBRARY_PATH="$test_dir${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
export SDL_VIDEODRIVER=offscreen EGL_PLATFORM=surfaceless LIBGL_ALWAYS_SOFTWARE=1
export MESA_SHADER_CACHE_DISABLE=true
ulimit -c 0
./render-test
GX_ANDROID_SOFTWARE_BC=1 ./render-test > software-bc.log 2>&1 || { cat software-bc.log; exit 1; }
cat software-bc.log
grep -Fq 'BC texture decoding=software' software-bc.log
grep -Fq 'decoding BC1-3 texture in software' software-bc.log
