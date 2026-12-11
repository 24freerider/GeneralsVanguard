#!/usr/bin/env bash
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)
input=${1:?Pass the unsigned APK}
output=${2:?Pass an output APK path}
: "${ANDROID_HOME:?Set ANDROID_HOME to the Android SDK}"
: "${ANDROID_SIGNING_KEYSTORE:?Set the path to the release PKCS12 keystore}"
: "${ANDROID_SIGNING_PASSWORD:?Set the release keystore password}"
: "${ANDROID_SIGNING_SHA256:?Set the public certificate SHA-256 from the release key}"
export ANDROID_SIGNING_PASSWORD

ndk=${ANDROID_NDK_HOME:-"$ANDROID_HOME/ndk/27.2.12479018"}
tools="$ANDROID_HOME/build-tools/35.0.0"
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT

"$tools/zipalign" -P 16 -f 4 "$input" "$work/aligned.apk"
"$tools/apksigner" sign --ks "$ANDROID_SIGNING_KEYSTORE" --ks-key-alias vanguard-android \
    --ks-pass env:ANDROID_SIGNING_PASSWORD --ks-type PKCS12 \
    --out "$work/signed.apk" "$work/aligned.apk"
report=$("$tools/apksigner" verify --verbose --print-certs "$work/signed.apk")
printf '%s\n' "$report"
actual=$(awk '/^Signer #1 certificate SHA-256 digest:/ { print tolower($NF) }' <<<"$report")
expected=$(printf '%s' "$ANDROID_SIGNING_SHA256" | tr -d '[:space:]:' | tr '[:upper:]' '[:lower:]')
if [[ ! $expected =~ ^[0-9a-f]{64}$ || $actual != "$expected" ]]; then
    echo "The APK certificate does not match the configured release certificate." >&2
    exit 1
fi
"$tools/zipalign" -c -P 16 4 "$work/signed.apk"
python3 "$root/scripts/build/android/verify-apk.py" "$work/signed.apk" "$ndk"
install -m 644 "$work/signed.apk" "$output"
