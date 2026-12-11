# Zero Hour Earth – Open World for Android

This module integrates Open World into the Android port. `prepare.py` reads the pinned mod and its engine submodule in temporary local repositories. Android-specific changes live in `patches/` and `python/`. The desktop project supplies the generator, terrain protocol and engine changes.

## Build and update

The Android preview used Vanguard 0.9.93 and Open World engine `9054c56e247ac666854664eb4d218f1170a42e03`. Porting the optional engine to the 0.9.94 source is a separate compatibility task. The [preview release](https://github.com/24freerider/GeneralsVanguard-Android/releases/tag/android-preview-0.9.93.38) links to the exact source bundle used by that APK. Unpack it and pass its directory to `build-engine.sh` to reproduce the preview engine with the original Android base commit available:

```sh
git fetch https://github.com/24freerider/GeneralsVanguard-Android.git refs/tags/android-preview-0.9.93.38
```


1. Set `revision` in [upstream.json](upstream.json) to the full commit ID of the desired Open World release. Use `--revision COMMIT` to try an update before recording it. The script reads the matching engine commit from the mod's `engine` submodule pointer.
2. With Python 3.12 or later, run `python3 android/openworld/prepare.py build/openworld-next`. The bundle contains `versions.json`, the Python sources and an engine patch against the selected Android commit. The preparation step stops on a new merge conflict or protocol change. Review and update the affected patch in `patches/`. Update the optional artwork release URL, byte length and SHA-256 when the revision needs a new set of companion graphics.
3. Run `android/openworld/build-engine.sh build/openworld-next` with the same SDK, NDK and toolchain used for the base port. The script builds `libopenworld.so` in an isolated copy. The regular `libmain.so` and the shared runtime libraries come from the standard Android build.
4. Package both engines with Gradle. Set a higher version code and use the same signing key when updating an installed build.

```sh
gradle -p android :app:assembleDebug \
  -PvanguardNativeBuild="$PWD/build/android-arm64" \
  -PvanguardOpenWorldBundle="$PWD/build/openworld-next" \
  -PvanguardVersionCode=38
```

The `vanguardNativeBuild` directory must contain the staged `apk-libs` and `apk-assets` from the regular Android build. The optional module packages Python 3.13 and its ARM64 dependencies through Chaquopy. Omit `vanguardOpenWorldBundle` for a standard build. Pass `-PvanguardEnableOpenWorld=false` to hide the module and exclude its library, Python runtime and Browse Data locations when a bundle path is already configured.

Run `python3 android/openworld/smoke-server.py build/openworld-next` on a host with NumPy, Pillow and requests. Add `--live` to download public terrain for a small test area and request a segment beyond the starting window. Verify an Open World APK with `scripts/build/android/verify-apk.py APK NDK --openworld`.

## Launch and storage

The **Open World** switch controls the next launch and defaults to off. The Android game process starts the embedded server and checks its `HELLO_OK` response on `127.0.0.1:47800` before entering `libopenworld.so`. A startup failure returns the user to the launcher. With the switch off, the process runs `libmain.so`.

Both engines read the shared `files/GameData` import. The Open World profile, generated base maps and cache use `files/OpenWorld`. The launcher exposes its custom maps, generated maps and cache under **Browse Data**. Import ordinary custom maps under **Open World Custom Maps** to use them in the mod's profile. Open a previously visited place through **World Exploration** to reuse cached terrain. The generated `.map` template is one part of a streamed world. The server also uses its cached elevation, vector and imagery data to fill the window.

The local generator serves segments as the engine requests them. It uses a thread for background generation on Android. The configured budget for generated segments is 1 GiB. Downloaded source tiles and saved games also use storage. On first launch the module can fetch the pinned PC archive in the background, verify its SHA-256 and keep only the first-person artwork. Android generates the base maps for the requested window size on demand.

Before publishing, check a physical device for both launch modes, map imports in both profiles, movement beyond the initial region, cache reuse, touch and keyboard controls, resume, and the return to the launcher. The PC release uses its own native Vulkan renderer. Compare the same place and mode on both platforms when evaluating visual parity.
