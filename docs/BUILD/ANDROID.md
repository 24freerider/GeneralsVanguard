# Build and test Generals Vanguard for Android

The port targets Android 9 and later on ARM64. The standard APK runs Zero Hour with a native SDL3 engine and the Android launcher. The player supplies their own game data. For entry points, storage and isolation boundaries, see the [Android architecture guide](ANDROID-ARCHITECTURE.md).

## Build the standard APK

Use Linux x86_64 with JDK 17, Gradle 8.10.2, Python 3, Meson, Ninja, glslangValidator, pkg-config, curl and GNU Make. Install Android SDK Platform 35, Build Tools 35.0.0, NDK `27.2.12479018` and CMake `3.31.5`. Set `ANDROID_HOME` and put its CMake and Ninja on `PATH`.

```sh
export PATH="$ANDROID_HOME/cmake/3.31.5/bin:$PATH"
git submodule update --init references/fbraz3-dxvk
git -C references/fbraz3-dxvk submodule update --init include/native/directx include/vulkan include/spirv
scripts/build/android/build-native.sh
scripts/build/android/build-dxvk.sh
scripts/build/android/build-apk.sh
```

The build produces `build/android-arm64/GeneralsVanguard-arm64.apk` (debug signed) and `build/android-arm64/GeneralsVanguard-arm64-unsigned.apk`. `sign-release-apk.sh` uses a maintainer-managed keystore. Always check the certificate when preparing an upgrade.

Reuse a staged native build to iterate on the launcher:

```sh
gradle -p android :app:assembleDebug \
  -PvanguardNativeBuild="$PWD/build/android-arm64" \
  -PvanguardEnableOpenWorld=false
```

The staging directory needs `apk-libs`, `apk-assets` and the SDL Android Java source. Gradle writes the APK to `android/app/build/outputs/apk/debug/app-debug.apk`. See the [Open World build guide](../../android/openworld/README.md) for the optional variant.

## Install game data and reproduce issues

1. Install the APK and use **Import Zero Hour folder** or **Import game data (ZIP)**. The source folder should contain `INIZH.big`, the other retail BIG archives and any required loose data. Android copies the import to private app storage.
2. In **Vanguard data**, choose a writable download folder. **Download Vanguard ZIPs** saves verified archives there. **Load Vanguard data from folder** installs them. **Import Vanguard ZIP files** accepts archives you already have.
3. **Browse Data** shows the installed locations and can export a copy of a selected file. Import custom maps through **Zero Hour Custom Maps**. Open them from **Skirmish → Custom Maps**.
4. In **Graphics diagnostics**, enable **Diagnostic window in game**. Select the backend in Settings, restart the game and reproduce the issue. Back at the launcher, select **Copy last game log**. Include the device, Android version, GPU, renderer, APK variant and reproduction steps.

## Verify the build

```sh
scripts/test/android-map-import-test.sh
scripts/test/android-gles-render-test.sh
python3 scripts/build/android/verify-apk.py \
  build/android-arm64/GeneralsVanguard-arm64.apk \
  "$ANDROID_HOME/ndk/27.2.12479018"
"$ANDROID_HOME/build-tools/35.0.0/apksigner" verify --print-certs \
  build/android-arm64/GeneralsVanguard-arm64.apk
"$ANDROID_HOME/build-tools/35.0.0/zipalign" -c -P 16 4 \
  build/android-arm64/GeneralsVanguard-arm64.apk
```

The renderer test needs SDL3 and Mesa GLES on the host. Add `--openworld` to the APK verifier for an Open World package. Check startup, a custom map, touch and rendering on a real device.

## Desktop compatibility

The historical Android preview was built on Vanguard 0.9.93. `android/upstream.txt` records that release's reviewed source pin. The 0.9.94-based port must use its own source digest unless a new pin is independently reviewed. Run `scripts/build/android/simid-pin.py --check` and inspect changes with `--show-delta`. Compare the runtime Engine, Source, Data and Ordinal IDs against the same desktop revision, then verify a real match before claiming cross-play.

The [Android preview 38 release](https://github.com/24freerider/GeneralsVanguard-Android/releases/tag/android-preview-0.9.93.38) provides the original 0.9.93-based standard and Open World APKs, checksums and the corresponding source. A startup crash was reported for the Open World APK. Its cause and on-device parity are still unverified.
