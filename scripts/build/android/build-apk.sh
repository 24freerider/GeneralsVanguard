#!/usr/bin/env bash
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)
build=${1:-"$root/build/android-arm64"}
: "${ANDROID_HOME:?Set ANDROID_HOME to the Android SDK}"
ndk=${ANDROID_NDK_HOME:-"$ANDROID_HOME/ndk/27.2.12479018"}
sysroot="$ndk/toolchains/llvm/prebuilt/linux-x86_64/sysroot"

mkdir -p "$build/apk-libs/arm64-v8a" "$build/apk-assets"
install -m 755 -t "$build/apk-libs/arm64-v8a" \
    "$build/GeneralsMD/Code/Main/libmain.so" \
    "$build/_deps/sdl3-build/libSDL3.so" \
    "$build/libgamespy.so" \
    "$build/_deps/freetype-build/libfreetype.so" \
    "$build/_deps/sdl3_image-build/libSDL3_image.so" \
    "$build/dxvk-android/src/d3d8/libdxvk_d3d8.so" \
    "$build/dxvk-android/src/d3d9/libdxvk_d3d9.so" \
    "$sysroot/usr/lib/aarch64-linux-android/libc++_shared.so"
install -m 644 "$root/LICENSE.md" "$build/apk-assets/LICENSE.md"
install -m 644 "$build/ffmpeg/FFmpeg-LGPL-2.1.txt" "$build/apk-assets/"
install -m 644 "$build/dxvk-android-src/LICENSE" "$build/apk-assets/DXVK-LICENSE.txt"
install -m 644 "$build/_deps/openal_soft-src/COPYING" "$build/apk-assets/OpenAL-Soft-LGPL.txt"
install -m 644 "$root/android/THIRD_PARTY_ANDROID.txt" "$build/apk-assets/"
install -m 644 "$root/THIRD_PARTY_NOTICES.txt" "$build/apk-assets/THIRD_PARTY_NOTICES.txt"

"$root/scripts/build/android/stage-angle.sh" "$build"

gradle_options=("-PvanguardNativeBuild=$build" --no-daemon --console=plain)
if [[ -n ${VANGUARD_VERSION_CODE:-} ]]; then
    gradle_options+=("-PvanguardVersionCode=$VANGUARD_VERSION_CODE")
fi
if [[ -n ${VANGUARD_VERSION_NAME:-} ]]; then
    gradle_options+=("-PvanguardVersionName=$VANGUARD_VERSION_NAME")
fi
gradle -p "$root/android" "${gradle_options[@]}" assembleDebug assembleRelease
install -m 644 "$root/android/app/build/outputs/apk/debug/app-debug.apk" "$build/GeneralsVanguard-arm64.apk"
install -m 644 "$root/android/app/build/outputs/apk/release/app-release-unsigned.apk" \
    "$build/GeneralsVanguard-arm64-unsigned.apk"

tools="$ANDROID_HOME/build-tools/35.0.0"
"$tools/apksigner" verify --verbose "$build/GeneralsVanguard-arm64.apk"
"$tools/zipalign" -c -P 16 4 "$build/GeneralsVanguard-arm64.apk"
python3 "$root/scripts/build/android/verify-apk.py" "$build/GeneralsVanguard-arm64.apk" "$ndk"
