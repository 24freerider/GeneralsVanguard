#!/usr/bin/env bash
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)
build=${1:-"$root/build/android-arm64"}
: "${ANDROID_HOME:?Set ANDROID_HOME to the Android SDK}"
ndk=${ANDROID_NDK_HOME:-"$ANDROID_HOME/ndk/27.2.12479018"}
ndk_bin="$ndk/toolchains/llvm/prebuilt/linux-x86_64/bin"

version=7.1.6
sha256=d1406dea139dba8b99409d78222272fe25fe30cc5dad7e11c70874f45e4ed17f
archive="$build/ffmpeg-$version.tar.xz"
prefix="$build/ffmpeg"
ffmpeg_build="$build/ffmpeg-build"
mkdir -p "$ffmpeg_build"
if [[ ! -f "$archive" ]]; then
    curl -fsSL --retry 3 "https://ffmpeg.org/releases/ffmpeg-$version.tar.xz" -o "$archive.tmp"
    mv "$archive.tmp" "$archive"
fi
echo "$sha256  $archive" | sha256sum --check
if [[ ! -f "$build/ffmpeg-$version/configure" ]]; then
    tar -xf "$archive" -C "$build"
fi

cd "$ffmpeg_build"
if [[ ! -f ffbuild/config.mak ]]; then
    "$build/ffmpeg-$version/configure" \
        --prefix="$prefix" --target-os=android --arch=aarch64 --enable-cross-compile \
        --cc="$ndk_bin/aarch64-linux-android28-clang" --ar="$ndk_bin/llvm-ar" \
        --nm="$ndk_bin/llvm-nm" --ranlib="$ndk_bin/llvm-ranlib" --strip="$ndk_bin/llvm-strip" \
        --disable-autodetect --disable-network --disable-programs --disable-doc --enable-pic \
        --disable-everything --disable-avdevice --disable-avfilter --disable-swresample \
        --enable-swscale --enable-avformat --enable-avcodec \
        --enable-demuxer=bink --enable-decoder=bink,binkaudio_dct,binkaudio_rdft
fi
make -j "${CMAKE_BUILD_PARALLEL_LEVEL:-2}" install
cp "$build/ffmpeg-$version/COPYING.LGPLv2.1" "$prefix/FFmpeg-LGPL-2.1.txt"
