#!/usr/bin/env bash
# Install a pinned ccache OFF PATH, behind a wrapper that only a build dir that asks for it will use.
#
# GeneralsX @tooling /11/2026
#
#   scripts/build/ccache/install-gx-ccache.sh [--prefix DIR] [--cache-dir DIR] [--max-size SIZE] [--from ARCHIVE]
#
# WHY OFF PATH: cmake/ccache.cmake (SAGE_USE_CCACHE, default ON) runs find_program(CCACHE_PROGRAM ccache) at every
# configure and wires whatever it finds in as the compiler launcher. A `brew install ccache` (or any ccache on PATH)
# therefore switches EVERY build dir on that machine - every worker's, every A/B arm's - at its next configure,
# silently. So the real binary goes to <prefix>/ccache-<ver>/ccache, which is on nobody's PATH, and a wrapper named
# `ccache` goes to <prefix>/gx-ccache/bin. A build dir opts in by being configured with that directory in the
# CMAKE_PROGRAM_PATH ENVIRONMENT variable (find_program searches it); find_program then caches the wrapper's path in
# that dir's CMakeCache.txt, so it stays opted in, and no other dir is touched. -DSAGE_USE_CCACHE=OFF opts it out.
#
# WHY A WRAPPER: the config (cache dir, size, sloppiness) has to reach every compile, and ninja does not see an
# environment set at configure time (cmake/ccache.cmake's set(ENV{CCACHE_SLOPPINESS}) is such a no-op). The wrapper
# exports CCACHE_CONFIGPATH to its own ccache.conf, so the user's default ccache config is neither read nor written.
#
# PINNED: ccache 4.14.2 (the version TheSuperHackers #3608 pins). Each archive's sha256 below was taken after its
# minisign signature verified against the key ccache.dev publishes (RWQX7yXbBedVfI4PNx6FLdFXu9GHUFsr28s4BVGxm4BeybtnX3P06saF),
# with a tampered-hash arm failing; the Windows zip's equals upstream's own pin (install-gx-ccache.ps1). A mismatch
# installs nothing.
#
# SLOPPINESS pch_defines,time_macros is what ccache requires to cache a translation unit that uses a precompiled
# header ("Precompiled headers"); almost every engine TU here does. time_macros lets a cache hit keep the
# __TIME__/__DATE__ of the compile that filled it: in the games that is WinMain.cpp only (WIN32), on Apple and Linux
# no game TU uses them (git grep, 08/11/2026). bin-sections.py reports such strings when it compares builds.
set -euo pipefail

VER=4.14.2
PREFIX="${HOME}/.local/opt"
CACHE_DIR="${HOME}/.cache/gx-ccache"
MAX_SIZE=6G
FROM=""
while [[ $# -gt 0 ]]; do
    case "$1" in
        --prefix) PREFIX="$2"; shift 2 ;;
        --cache-dir) CACHE_DIR="$2"; shift 2 ;;
        --max-size) MAX_SIZE="$2"; shift 2 ;;
        --from) FROM="$2"; shift 2 ;;
        *) echo "usage: $0 [--prefix DIR] [--cache-dir DIR] [--max-size SIZE] [--from ARCHIVE]" >&2; exit 2 ;;
    esac
done
for v in "$PREFIX" "$CACHE_DIR"; do
    [[ "$v" == /* && "$v" != *[[:space:]\'\"\$\`\\]* ]] || { echo "REFUSING: '$v' must be an absolute path without spaces or quotes" >&2; exit 2; }
done
[[ "$MAX_SIZE" =~ ^[0-9]+(\.[0-9]+)?[KMGT]i?$ ]] || { echo "REFUSING: --max-size '$MAX_SIZE' (e.g. 6G)" >&2; exit 2; }

case "$(uname -s)/$(uname -m)" in
    Darwin/*)       ART="ccache-${VER}-darwin.tar.gz";             SUM=cf240009630b605b775c7c5c7b7105a3b196c79f31af322c1557969aa28003fc ;;
    Linux/x86_64)   ART="ccache-${VER}-linux-x86_64-glibc.tar.xz"; SUM=bd1313f5316f594443dcb4113a4191c666ac6450e0cf016ff8cb8b080f46c160 ;;
    *) echo "REFUSING: no pinned ccache for $(uname -s)/$(uname -m) (Windows: install-gx-ccache.ps1)" >&2; exit 2 ;;
esac

sha256() { if command -v sha256sum > /dev/null; then sha256sum "$1"; else shasum -a 256 "$1"; fi | cut -c1-64; }

W="$(mktemp -d)"; trap 'rm -rf "$W"' EXIT
if [[ -n "$FROM" ]]; then
    cp "$FROM" "$W/$ART"
else
    curl -fsSL --retry 2 -o "$W/$ART" "https://github.com/ccache/ccache/releases/download/v${VER}/${ART}"
fi
GOT="$(sha256 "$W/$ART")"
if [[ "$GOT" != "$SUM" ]]; then
    echo "REFUSING: $ART has sha256 $GOT, pinned $SUM - nothing installed" >&2
    exit 3
fi
mkdir -p "$W/x"
tar -xf "$W/$ART" -C "$W/x"
BIN="$(find "$W/x" -maxdepth 2 -type f -name ccache -perm -u+x | head -1)"
[[ -n "$BIN" ]] || { echo "REFUSING: no ccache executable inside $ART" >&2; exit 3; }

DEST="$PREFIX/ccache-$VER"
GX="$PREFIX/gx-ccache"
mkdir -p "$DEST" "$GX/bin" "$CACHE_DIR"
install -m 0755 "$BIN" "$DEST/ccache.new" && mv -f "$DEST/ccache.new" "$DEST/ccache"
for f in LICENSE.md GPL-3.0.txt; do
    [[ -f "$(dirname "$BIN")/$f" ]] && cp "$(dirname "$BIN")/$f" "$DEST/"
done
cat > "$GX/ccache.conf.new" <<CONF
# Written by scripts/build/ccache/install-gx-ccache.sh ($VER). Read only through $GX/bin/ccache.
cache_dir = $CACHE_DIR
max_size = $MAX_SIZE
sloppiness = pch_defines,time_macros,include_file_mtime,include_file_ctime
CONF
mv -f "$GX/ccache.conf.new" "$GX/ccache.conf"
cat > "$GX/bin/ccache.new" <<WRAP
#!/bin/sh
# gx-ccache wrapper ($VER), written by scripts/build/ccache/install-gx-ccache.sh. A build dir uses it only if it was
# configured with CMAKE_PROGRAM_PATH=$GX/bin in the environment (see that script's header).
CCACHE_CONFIGPATH='$GX/ccache.conf'
export CCACHE_CONFIGPATH
exec '$DEST/ccache' "\$@"
WRAP
chmod 0755 "$GX/bin/ccache.new" && mv -f "$GX/bin/ccache.new" "$GX/bin/ccache"
"$GX/bin/ccache" --version | head -1 | grep -q "ccache version $VER" \
    || { echo "FAIL: the installed wrapper does not run ccache $VER" >&2; exit 4; }
printf 'ccache %s archive_sha256 %s binary_sha256 %s installed %s\n' "$VER" "$GOT" "$(sha256 "$DEST/ccache")" \
    "$(date -u +%Y-%m-%dT%H:%M:%SZ)" > "$GX/INSTALLED"
echo "installed ccache $VER: $DEST/ccache (not on PATH)"
echo "  wrapper $GX/bin/ccache, config $GX/ccache.conf, cache $CACHE_DIR (max $MAX_SIZE)"
echo "  opt a build dir in: configure it with  CMAKE_PROGRAM_PATH=$GX/bin  in the environment"
