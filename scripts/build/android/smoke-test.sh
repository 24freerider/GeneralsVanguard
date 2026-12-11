#!/usr/bin/env bash
# Run on a disposable Android emulator without retail game data.
set -euo pipefail

apk=${1:?Pass the APK to install}
package=org.generalsvanguard.android
ui_xml=/sdcard/vanguard-smoke.xml

# Looks for text on the screen. A slow emulator can cover the app with a system
# "isn't responding" dialog: dismiss it, bring the activity back and look again.
expect_screen() {
    local text=$1 activity=$2
    for ((try=0; try<5; try++)); do
        adb shell uiautomator dump "$ui_xml" >/dev/null
        if adb shell cat "$ui_xml" | grep -i "$text" >/dev/null; then
            return 0
        fi
        if adb shell cat "$ui_xml" | grep -i "responding" >/dev/null; then
            adb shell input keyevent KEYCODE_BACK || true
        fi
        sleep 3
        adb shell am start -W -n "$package/$activity" >/dev/null
    done
    adb shell cat "$ui_xml"
    return 1
}

adb shell getprop ro.product.cpu.abilist
adb install "$apk"
adb shell am start -W -n "$package/.SetupActivity"
if ! expect_screen 'import game data' .SetupActivity; then
    echo 'The import button was not found on the active screen.'
    exit 1
fi

# Markers for both setup steps (Zero Hour files, Vanguard data) open the game. They
# deliberately contain no retail data, so this test ends at the native engine entry
# point, before assets are loaded.
adb shell run-as "$package" mkdir -p files/GameData/GeneralsXPatch
adb shell run-as "$package" touch files/GameData/INIZH.big
adb shell run-as "$package" touch files/GameData/GeneralsXPatch/smoke.big
adb shell am force-stop "$package"
# The settings screen opens and writes nothing until Save.
adb shell am start -W -n "$package/.SettingsActivity"
if ! expect_screen 'frame-rate limit' .SettingsActivity; then
    echo 'The settings screen did not open.'
    exit 1
fi
adb shell am force-stop "$package"
# Offline, so the menu's Vanguard data check cannot offer the published data. The Play
# shortcut's action starts the game without the menu.
adb shell svc wifi disable || true
adb shell svc data disable || true
adb logcat -c
adb shell am start -W -a org.generalsvanguard.android.PLAY -n "$package/.SetupActivity"

for ((attempt=0; attempt<30; attempt++)); do
    # SDL3's native logger uses SDL/<category>. The bare SDL tag comes
    # from the Java activity and cannot contain this engine checkpoint.
    if adb logcat -d -s SDL/APP | grep -F 'Vanguard is entering GameMain' >/dev/null; then
        adb logcat -d -s SDL/APP | grep -F 'Vanguard is creating the Android OpenGL ES window'
        echo 'Android import screen and native SDL/OpenGL ES window startup passed.'
        exit 0
    fi
    sleep 2
done
adb logcat -d -b crash
adb logcat -d -s SDL SDL/APP SDL/VIDEO AndroidRuntime linker libc DEBUG SurfaceFlinger
exit 1
