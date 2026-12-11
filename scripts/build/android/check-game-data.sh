#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail

scripts=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
source "$scripts/lib-overlay.sh"

data=${1:?Pass the Zero Hour folder prepared for Android import}
overlay="$data/GeneralsXPatch"
required=$(gx_overlay_archives)
failed=0
shopt -s nullglob nocaseglob
markers=("$data"/inizh.big)

nonempty_file() {
    [[ -f "$1" && -s "$1" ]]
}

if (( ${#markers[@]} != 1 )) || ! nonempty_file "${markers[0]}"; then
    echo 'Expected one nonempty INIZH.big at the root of the import.' >&2
    failed=1
fi

for path in Data/INI/Multiplayer.ini Data/INI/Weapon.ini; do
    if ! nonempty_file "$data/$path"; then
        echo "Missing desktop loose override: $path" >&2
        failed=1
    fi
done

while IFS= read -r name; do
    if [[ -e "$data/$name" && -e "$overlay/$name" ]]; then
        echo "Duplicate patch archive: $name" >&2
        failed=1
    elif ! nonempty_file "$data/$name" && ! nonempty_file "$overlay/$name" && ! gx_overlay_texture_only "$name"; then
        echo "Missing simulation patch archive: $name" >&2
        failed=1
    fi
done <<< "$required"

if (( failed )); then
    exit 1
fi
echo 'The import has the required files. Compare in-game SimID data checksums with the desktop peer.'
