#!/usr/bin/env bash
# Run on a disposable Android emulator without retail game data.
set -euo pipefail

apk=${1:?Pass the APK to install}
package=org.generalsvanguard.android
ui_xml=/sdcard/vanguard-smoke.xml

adb shell getprop ro.product.cpu.abilist
adb install "$apk"
adb shell am start -W -n "$package/.SetupActivity"
adb shell uiautomator dump "$ui_xml"
if ! adb shell cat "$ui_xml" | grep -i 'import game data' >/dev/null; then
    adb shell cat "$ui_xml"
    echo 'The import button was not found on the active screen.'
    exit 1
fi

# A marker alone enables Play. It deliberately contains no retail data, so
# this test ends at the native engine entry point, before assets are loaded.
adb shell run-as "$package" mkdir -p files/GameData
adb shell run-as "$package" touch files/GameData/INIZH.big
adb shell am force-stop "$package"
adb shell am start -W -n "$package/.SetupActivity"
adb shell uiautomator dump "$ui_xml"
play_center=$(adb shell cat "$ui_xml" | python3 -c '
import re
import sys
import xml.etree.ElementTree as ET

play = next(node for node in ET.parse(sys.stdin).iter("node") if node.get("text", "").casefold() == "play")
left, top, right, bottom = map(int, re.findall(r"\d+", play.get("bounds")))
print((left + right) // 2, (top + bottom) // 2)
')
read -r x y <<< "$play_center"
adb logcat -c
adb shell input tap "$x" "$y"

for ((attempt=0; attempt<30; attempt++)); do
    if adb logcat -d -s SDL | grep 'Vanguard is entering GameMain' >/dev/null; then
        echo 'Android import screen and native SDL/Vulkan startup passed.'
        exit 0
    fi
    sleep 2
done
adb logcat -d -s SDL AndroidRuntime linker libc DEBUG
exit 1
