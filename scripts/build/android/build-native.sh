#!/usr/bin/env bash
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)
build=${1:-"$root/build/android-arm64"}
: "${ANDROID_HOME:?Set ANDROID_HOME to the Android SDK}"
ndk=${ANDROID_NDK_HOME:-"$ANDROID_HOME/ndk/27.2.12479018"}

"$root/scripts/build/android/build-ffmpeg.sh" "$build"
export PKG_CONFIG_LIBDIR="$build/ffmpeg/lib/pkgconfig"
export PKG_CONFIG_PATH=''

# Report the upstream release's source id only when the port's edits to simulation-hashed
# files are the reviewed set (scripts/build/android/simid-pin.py, android/upstream.txt).
simid_args=()
if pin=$(python3 "$root/scripts/build/android/simid-pin.py"); then
    read -r -a simid_args <<< "$pin"
    echo "SimID: pinned to the upstream release (${simid_args[*]})"
else
    echo "WARNING: SimID not pinned. This APK can only join peers built from this same tree." >&2
    simid_args=(-USIMDIGEST_PIN_ZEROHOUR -USIMDIGEST_PIN_GENERALS)
fi

cmake -S "$root" -B "$build" -G Ninja "${simid_args[@]}" \
    -DCMAKE_TOOLCHAIN_FILE="$ndk/build/cmake/android.toolchain.cmake" \
    -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-28 \
    -DANDROID_STL=c++_shared -DANDROID_SUPPORT_FLEXIBLE_PAGE_SIZES=ON \
    -DCMAKE_BUILD_TYPE=Release -DGX_STRIP_BUILD_PATHS=ON \
    -DSAGE_USE_SDL3=ON -DSAGE_USE_OPENAL=ON -DSAGE_USE_GLM=ON \
    -DSAGE_UPDATE_CHECK=OFF -DRTS_BUILD_OPTION_SAGE_PATCH=OFF -DRTS_CRASHDUMP_ENABLE=OFF \
    -DRTS_BUILD_CORE_TOOLS=OFF -DRTS_BUILD_ZEROHOUR_TOOLS=OFF \
    -DRTS_BUILD_ZEROHOUR=ON -DRTS_BUILD_GENERALS=OFF \
    -DSAGE_USE_DETERMINISTIC_MATH=OFF -DGX_LOGIC_60HZ=ON \
    -DRTS_BUILD_OPTION_FFMPEG=ON -DPKG_CONFIG_USE_CMAKE_PREFIX_PATH=OFF \
    -DCMAKE_FIND_ROOT_PATH="$build/ffmpeg"
cmake --build "$build" --target z_generals
