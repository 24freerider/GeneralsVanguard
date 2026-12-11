#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail
umask 077

repository=${1:-24freerider/GeneralsVanguard-Android}
key_directory=${VANGUARD_SIGNING_DIR:-"${XDG_DATA_HOME:-$HOME/.local/share}/vanguard-android-signing"}
secret_names=$(gh secret list --repo "$repository" --json name --jq '.[].name')
fingerprint=$(gh variable list --repo "$repository" --json name,value \
    --jq '.[] | select(.name == "ANDROID_SIGNING_SHA256") | .value')

keystore="$key_directory/vanguard-android.p12"
password="$key_directory/password"
key_exists() {
    [[ -s "$keystore" && -s "$password" ]]
}
has_secret() {
    printf '%s\n' "$secret_names" | grep -Fxq "$1"
}

if ! key_exists; then
    if [[ -n "$fingerprint" ]] || has_secret ANDROID_KEYSTORE_BASE64 || has_secret ANDROID_SIGNING_PASSWORD; then
        if [[ -n "$fingerprint" ]] && has_secret ANDROID_KEYSTORE_BASE64 && has_secret ANDROID_SIGNING_PASSWORD; then
            echo "Release signing already configured for $repository."
            exit 0
        fi
        echo 'A partial signing setup exists. Use the original signing key and password to resume.' >&2
        exit 1
    fi

    if [[ -e "$key_directory" ]]; then
        echo "The existing key directory is incomplete: $key_directory" >&2
        exit 1
    fi

    mkdir -p "$(dirname "$key_directory")"
    staged=$(mktemp -d "$(dirname "$key_directory")/.vanguard-signing.XXXXXX")
    trap 'rm -rf "$staged"' EXIT
    openssl rand -hex 24 > "$staged/password"
    export VANGUARD_KEYTOOL_PASSWORD
    VANGUARD_KEYTOOL_PASSWORD=$(cat "$staged/password")
    keytool -genkeypair -keystore "$staged/vanguard-android.p12" -storetype PKCS12 \
        -storepass:env VANGUARD_KEYTOOL_PASSWORD -alias vanguard-android -keyalg RSA \
        -keysize 3072 -validity 10000 -dname 'CN=Generals Vanguard Android'
    mv -T --no-clobber "$staged" "$key_directory"
    if [[ -d "$staged" ]]; then
        echo 'Another setup created the key directory. Re-run using the stored key.' >&2
        exit 1
    fi
fi

export VANGUARD_KEYTOOL_PASSWORD
VANGUARD_KEYTOOL_PASSWORD=$(cat "$password")
local_fingerprint=$(keytool -exportcert -keystore "$keystore" -storetype PKCS12 \
    -storepass:env VANGUARD_KEYTOOL_PASSWORD -alias vanguard-android | sha256sum | cut -d ' ' -f1)
remote_fingerprint=$(printf '%s' "$fingerprint" | tr -d '[:space:]:' | tr '[:upper:]' '[:lower:]')
if [[ -n "$remote_fingerprint" && "$remote_fingerprint" != "$local_fingerprint" ]]; then
    echo 'The stored key does not match the repository release fingerprint.' >&2
    exit 1
fi
if [[ -z "$remote_fingerprint" ]] && { has_secret ANDROID_KEYSTORE_BASE64 || has_secret ANDROID_SIGNING_PASSWORD; }; then
    echo 'Existing signing secrets have no pinned fingerprint. Back up and verify the original key before continuing.' >&2
    exit 1
fi

if [[ -z "$remote_fingerprint" ]]; then
    gh variable set ANDROID_SIGNING_SHA256 --body "$local_fingerprint" --repo "$repository"
fi
if ! has_secret ANDROID_KEYSTORE_BASE64; then
    base64 -w0 "$keystore" | gh secret set ANDROID_KEYSTORE_BASE64 --repo "$repository"
fi
if ! has_secret ANDROID_SIGNING_PASSWORD; then
    printf '%s' "$VANGUARD_KEYTOOL_PASSWORD" | gh secret set ANDROID_SIGNING_PASSWORD --repo "$repository"
fi
unset VANGUARD_KEYTOOL_PASSWORD

printf 'Configured release signing for %s.\nBack up the two files in %s before deleting this environment.\n' \
    "$repository" "$key_directory"
