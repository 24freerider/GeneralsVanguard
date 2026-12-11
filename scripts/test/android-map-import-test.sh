#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)
java="$root/android/app/src/main/java/org/generalsvanguard/android"
classes=$(mktemp -d)
trap 'rm -rf "$classes"' EXIT
javac -d "$classes" "$java"/{MapImporter,GameDataImporter,VanguardDownloader,Ed25519}.java \
    "$root/scripts/test/AndroidMapImportTest.java"
java -cp "$classes" org.generalsvanguard.android.AndroidMapImportTest \
    "$root/scripts/test/maps/TwinRidgesZHv2/TwinRidgesZHv2.map"
