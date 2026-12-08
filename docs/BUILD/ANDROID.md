# Generals Vanguard on Android

The Android build packages the Vanguard engine for `arm64-v8a` with SDL3, OpenAL Soft (OpenSL ES), FFmpeg for Bink movies, and Direct3D 8 translated to Vulkan by [the Android DXVK fork](https://github.com/molotovgit/dxvk/tree/b77ea3c558a342f1e344a0d1ec5840216eae9b52). It requires Android 9 or newer and a Vulkan 1.3 driver that supports the features used by DXVK 2.6. GPU capabilities vary across devices, including the Snapdragon and Exynos versions of the Galaxy S22 Ultra.

## Install

1. Download `GeneralsVanguard-arm64` from the Artifacts section of the [Android workflow](https://github.com/24freerider/GeneralsVanguard/actions/workflows/android-arm64.yml). Unzip the artifact and open `GeneralsVanguard-arm64.apk` on your device.
2. Copy your own Zero Hour installation folder to the phone, or ZIP its contents. Put `INIZH.big`, the other retail BIG files and `Data/` at the root of the ZIP. To use the Vanguard patch, also put its `GeneralsXPatch/` folder at the root. Keep the directory structure within each folder. The APK contains the engine and dependencies.
3. Tap **Import folder** and select the folder containing `INIZH.big`, or tap **Import game data** to select the ZIP. Once the copy completes, tap **Play**. Android stores the imported data and game profile in separate app-private folders. The original ZIP can be moved off the device once imported.

### Touch

- Tap to click or select. Drag with one finger to box-select or drag a UI element.
- Hold with one finger for a right click. Pinch to zoom. Move two fingers together or drag with three to pan the camera.
- Use Android Back for Escape. A two-finger gesture scrolls lists in menus.

## Build on Linux

Install a JDK 17, Gradle 8.10.2, Meson, Ninja, glslangValidator, pkg-config, curl and GNU Make. Install Android SDK Platform 35, Build Tools 35.0.0, NDK 27.2.12479018 and CMake 3.31.5. Set `ANDROID_HOME` and put the SDK CMake and Ninja tools on `PATH`.

```sh
git submodule update --init references/fbraz3-dxvk
git -C references/fbraz3-dxvk submodule update --init include/native/directx include/vulkan include/spirv
scripts/build/android/build-native.sh
scripts/build/android/build-dxvk.sh
scripts/build/android/build-apk.sh
```

The output is `build/android-arm64/GeneralsVanguard-arm64.apk`, signed with a development key. The build verifies the APK signature, ZIP alignment, exported native entry points and ARM64 ELF dependencies, including 16 KiB page alignment. A separate CI test installs the APK on an emulator, checks the data import screen and reaches the native SDL/Vulkan startup checkpoint. It uses an empty data marker and stops verification before the game loads its assets.

For gameplay verification, import the retail data on a physical ARM64 device. Verify the main menu, a skirmish, touch input, sound, and background/resume. Test multiplayer and replays against peers running the same simulation build and game data. Vanguard checks the simulation source digest at join, and the Android build configuration changes files covered by that digest. Desktop releases built from earlier source revisions will therefore have a different source ID.
