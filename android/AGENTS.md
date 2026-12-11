# Android development

Read the [Android architecture guide](../docs/BUILD/ANDROID-ARCHITECTURE.md) for entry points and the [Android build guide](../docs/BUILD/ANDROID.md) for commands. Follow the repository's [contribution rules](../CONTRIBUTING.md).

| Task | Start here | First check |
| --- | --- | --- |
| Launcher and data updates | `app/src/main/java/org/generalsvanguard/android/SetupActivity.java`, `GameDataImporter.java`, `VanguardDownloader.java` | Assemble the standard launcher with staged ARM64 libraries. |
| Browse Data and custom maps | `BrowseDataActivity.java`, `MapDocuments.java`, `MapImporter.java` in the same Java package | Run `scripts/test/android-map-import-test.sh`. |
| Startup, renderer and diagnostics | `GameActivity.java`, `GameSettings.java`, `Diagnostics.java`, then `GeneralsMD/Code/Main/SDL3Main.cpp` | Confirm the selected backend in the game log. Reproduce with the same device, scene and settings. |
| GLES or ANGLE | `renderer/d3d8gles/` | Run `scripts/test/android-gles-render-test.sh`. |
| Open World | [openworld/README.md](openworld/README.md), `openworld/launcher.gradle` and `openworld/upstream.json` | Test the documented engine pin separately. Standard builds use `-PvanguardEnableOpenWorld=false`. |
| Native build or APK packaging | `scripts/build/android/`, `app/build.gradle` and `cmake/android-dependencies.cmake` | Build and verify the standard APK first. |

Use the Java package and its resources for launcher-only changes. Read native engine files when a change crosses the Java-to-SDL boundary. For generated Gradle files, compiled libraries, terrain caches and extracted data, find the tracked build recipe or revision pin first.

Keep the standard engine and its profile independent of the optional Open World runtime. Leave the SimID compatibility gate in place and verify real matches before claiming desktop cross-play.
