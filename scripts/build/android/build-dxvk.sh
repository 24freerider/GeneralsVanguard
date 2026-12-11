#!/usr/bin/env bash
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)
build=${1:-"$root/build/android-arm64"}
: "${ANDROID_HOME:?Set ANDROID_HOME to the Android SDK}"
ndk=${ANDROID_NDK_HOME:-"$ANDROID_HOME/ndk/27.2.12479018"}
ndk_bin="$ndk/toolchains/llvm/prebuilt/linux-x86_64/bin"
dxvk_src="$build/dxvk-android-src"
dxvk_build="$build/dxvk-android"
revision=b77ea3c558a342f1e344a0d1ec5840216eae9b52

if [[ ! -d "$dxvk_src/.git" ]]; then
    git init "$dxvk_src"
    git -C "$dxvk_src" remote add origin https://github.com/molotovgit/dxvk.git
fi
if ! git -C "$dxvk_src" cat-file -e "$revision^{commit}" 2>/dev/null; then
    git -C "$dxvk_src" fetch --depth 1 origin "$revision"
fi
git -C "$dxvk_src" checkout --detach "$revision"
git -C "$dxvk_src" -c submodule.subprojects/libdisplay-info.url=https://github.com/doitsujin/libdisplay-info.git \
    submodule update --init

for patch in dxvk-android-wsi.patch dxvk-android-shaders.patch; do
    cmake "-DSOURCE=$dxvk_src" "-DPATCH=$root/Patches/$patch" \
        -P "$root/cmake/apply-dependency-patch.cmake"
done
# The texture patch extends the BC upload hunk, so check the final patch first
# when reusing an existing DXVK checkout.
if ! git -C "$dxvk_src" apply --reverse --check "$root/Patches/dxvk-android-textures.patch" 2>/dev/null; then
    for patch in dxvk-android-bc-upload.patch dxvk-android-textures.patch; do
        cmake "-DSOURCE=$dxvk_src" "-DPATCH=$root/Patches/$patch" \
            -P "$root/cmake/apply-dependency-patch.cmake"
    done
fi

# Android's APK packager accepts shared libraries with unversioned .so filenames.
# Use those filenames as ELF SONAMEs too, so Bionic can resolve sibling libraries.
if git -C "$dxvk_src" diff --quiet -- meson.build; then
    sed -i '/^  dxvk_so_version = {.*dxvk_abi_version/s/.*/  dxvk_so_version = {}/' "$dxvk_src/meson.build"
fi

mkdir -p "$build/dxvk-pkgconfig"
cat > "$build/dxvk-pkgconfig/SDL3.pc" <<PC
Name: SDL3
Description: SDL3 from the Vanguard Android build
Version: 3.4.2
Libs: -L$build/_deps/sdl3-build -lSDL3
Cflags: -I$build/_deps/sdl3-src/include
PC

cat > "$build/dxvk-android.ini" <<INI
[binaries]
c = '$ndk_bin/aarch64-linux-android28-clang'
cpp = '$ndk_bin/aarch64-linux-android28-clang++'
ar = '$ndk_bin/llvm-ar'
strip = '$ndk_bin/llvm-strip'
pkg-config = 'pkg-config'

[properties]
pkg_config_libdir = '$build/dxvk-pkgconfig'

[host_machine]
system = 'linux'
cpu_family = 'aarch64'
cpu = 'aarch64'
endian = 'little'

[built-in options]
c_args = ['-DVK_ENABLE_BETA_EXTENSIONS']
cpp_args = ['-DVK_ENABLE_BETA_EXTENSIONS']
c_link_args = ['-Wl,-z,max-page-size=16384']
cpp_link_args = ['-Wl,-z,max-page-size=16384']
INI

if [[ ! -f "$dxvk_build/build.ninja" ]]; then
    meson setup "$dxvk_build" "$dxvk_src" --cross-file "$build/dxvk-android.ini" \
        --buildtype=release --wrap-mode=nodownload
fi
ninja -C "$dxvk_build" -j "${CMAKE_BUILD_PARALLEL_LEVEL:-2}" \
    src/d3d8/libdxvk_d3d8.so src/d3d9/libdxvk_d3d9.so
