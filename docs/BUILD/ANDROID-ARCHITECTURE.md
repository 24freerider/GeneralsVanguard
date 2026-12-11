# Generals Vanguard Android developer guide

Generals Vanguard Android is a native ARM64 port of the Vanguard Zero Hour engine. It packages an Android launcher, SDL3 and the game runtime. The player supplies their own Zero Hour data. The optional Zero Hour Earth module adds a second engine and an embedded terrain generator in the same Android app.

## Project layout

| Area | Responsibility |
| --- | --- |
| `android/app/` | Manifest, English launcher resources, game activity, settings and diagnostics. |
| `android/app/src/main/java/org/generalsvanguard/android/` | `SetupActivity` manages data and launch. `BrowseDataActivity` lists and exports private files. `MapDocuments` handles Android's picker and `MapImporter` arranges custom maps for the engine. `VanguardDownloader` verifies the signed release manifest and ZIP contents. |
| `GeneralsMD/Code/Main/` and `Core/` | Zero Hour native entry point, game logic, renderer integration and map scanning. `SDL3Main.cpp` locates Android game data and the active profile. `Core/GameEngine/Source/GameClient/MapUtil.cpp` scans the profile's `Maps` directory. |
| `android/renderer/d3d8gles/` | D3D8 compatibility layer for OpenGL ES and ANGLE. `references/fbraz3-dxvk/` supplies native D3D8 headers. `Patches/dxvk-android-*.patch` adapts the Vulkan backend. |
| `android/openworld/` | Optional module, read-only upstream pins, compatibility patches, Python integration, separate engine build and launcher source variants. [Open World build guide](../../android/openworld/README.md) |
| `scripts/build/android/` | NDK, DXVK, APK, signing and verification tools. `android/upstream.txt` records the historical 0.9.93 compatibility pin. |
| `.github/workflows/` and `scripts/test/` | Upstream repository checks and the Android host tests for renderer behavior and custom map imports. |

## Data layout and map import

The paths below are relative to the app's internal `files` directory. **Browse Data** displays the actual path and lets the user export selected files through Android's document picker. The user's chosen Vanguard ZIP folder is separate and is shown on the launcher's Vanguard data card.

| Directory | Contents |
| --- | --- |
| `GameData/` | Imported Zero Hour data, loose files and shared base data for both modes. |
| `GameData/GeneralsXPatch/` | Installed Vanguard patch packs. The browser resolves its actual letter case. |
| `Profile/Maps/` | Standard engine custom maps, normalized to `Maps/<name>/<name>.map`. |
| `OpenWorld/Profile/Maps/` | Custom maps for the optional engine's profile. |
| `OpenWorld/gamedata/Maps/` | Generated base maps used by World Exploration. |
| `OpenWorld/cache/` and `OpenWorld/Artwork/` | Streamed terrain and the optional first-person artwork. |

`Browse Data → Zero Hour Custom Maps` accepts standalone `.map` files, ZIPs and map folders from Android's picker. ZIPs or folders can include `map.ini`, `solo.ini`, `map.str`, `AssetUsage.txt` and preview or texture files. The importer validates map signatures and paths, stages every map and its companions together, and preserves existing installed versions if names collide. Generic sidecars such as `map.ini` belong in a folder with one `.map` to identify their owner. The next **Skirmish → Custom Maps** scan reads the active profile. Use the Open World custom map location for that engine. Generated Open World maps depend on the stream service and have their own browsing locations.

## Build options

- **Standard** uses the default Gradle configuration. It includes the normal game engine, its renderer choices and the main launcher.
- **Open World** is enabled at build time with `-PvanguardOpenWorldBundle=/absolute/path/to/bundle`. It adds `libopenworld.so`, Python 3.13, the Open World switch and the extra storage locations. The in-app switch selects the engine on the next launch. Both engines use the same imported game archives and have distinct profiles and simulation IDs.
- **Hide Open World** by omitting the bundle option or passing `-PvanguardEnableOpenWorld=false`. The latter lets maintainers use a preset which already defines a bundle path. Both methods build the regular launcher and exclude the optional runtime.

The launcher talks to SDL3 and native engines in the separate `:game` process. Returning to the launcher gives access to the completed session's diagnostics. Launcher-only work, such as a new data screen, can be packaged against previously staged ARM64 libraries. Rebuild the relevant engine when changing C++ or its options. [Build and signing commands](ANDROID.md)

## Checks for review

1. Run `scripts/test/android-map-import-test.sh` for map signatures, desktop ZIP separators, sidecars, separate profiles and failure cleanup. Check **Browse Data** with an empty install and an existing import, then load a `.map`, a ZIP and a map folder on a device.
2. Build the launcher with Open World enabled and hidden. Verify the signed APK, libraries and 16 KiB package alignment. Compare the signing certificate with the build that users will update from.
3. For renderer changes, use `scripts/test/android-gles-render-test.sh` and check overlays, water, shadows and touch on a physical device. A valid package and a standalone renderer test cover a different path from live gameplay.
4. For Open World changes, run the embedded server smoke test and verify mode switching, first-person assets, cache reuse and movement across the starting map boundary on a phone. Compare the corresponding PC release in the same mode.
5. For standard multiplayer, run `scripts/build/android/simid-pin.py --check` and try a real match with the matching desktop release and data. A pinned source ID alone does not establish multiplayer compatibility.

The [Android development index](../../android/AGENTS.md) points directly to each subsystem and its first check. The [port repository](https://github.com/24freerider/GeneralsVanguard-Android) keeps the original build and release automation.
