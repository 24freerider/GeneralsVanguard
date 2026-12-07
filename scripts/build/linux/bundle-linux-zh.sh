#!/bin/bash
# Copyright 2026 GeneralsX contributors
# SPDX-License-Identifier: GPL-3.0-or-later
# GeneralsX: Bundle Linux GeneralsXZH binary + .so libs into a tarball archive
# Packages the same files as deploy-linux-zh.sh into GeneralsXZH-linux-x86_64.tar.gz

set -e

# GeneralsX: Resolve repository root correctly from scripts/build/linux.
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PROJECT_ROOT="$(cd "${SCRIPT_DIR}/../../.." && pwd)"
BUILD_DIR="${PROJECT_ROOT}/build/linux64-deploy"
DXVK_LIB_DIR="${BUILD_DIR}/_deps/dxvk-src/lib"
SDL3_LIB_DIR="${BUILD_DIR}/_deps/sdl3-build"
SDL3_IMAGE_LIB_DIR="${BUILD_DIR}/_deps/sdl3_image-build"
GAMESPY_LIB="${BUILD_DIR}/libgamespy.so"
FFMPEG_LIB_DIR="/usr/lib/x86_64-linux-gnu"
FFMPEG_DEP_LIB_DIR="/lib/x86_64-linux-gnu"
BINARY_SRC="${BUILD_DIR}/GeneralsMD/GeneralsXZH"
DXVK_CONF_SRC="${PROJECT_ROOT}/resources/dxvk/dxvk.conf"
OUTPUT_TARBALL="${PROJECT_ROOT}/GeneralsXZH-linux-x86_64.tar.gz"

# The overlay's source directories, as one list: it feeds both the archive search (gx_find_overlay_archive) and the
# generator's --game-dir candidates, so the two cannot disagree. Defined before the build checks so
# GX_OVERLAY_RESOLVE_ONLY=1 works with no build. GX_OVERLAY_SRC differs from macOS's GX_PATCH_SRC on purpose:
# renaming either breaks packaging boxes. scripts/test/overlay-gamedir-test.sh checks it.
GX_SRC_DIR="${GX_OVERLAY_SRC:-${HOME}/GeneralsX/GeneralsZH}"
GX_OVERLAY_SRC_DIRS=("${GX_SRC_DIR}/../GeneralsXPatch" "${GX_SRC_DIR}" "${GX_SRC_DIR}/GeneralsXPatch")
# GX_GAME_DATA first: it is the explicit override, and the generator's own error names it.
_gx_gen="${GX_REPO_ROOT:-${PROJECT_ROOT}}/scripts/tooling/build-overlay-generated.py"
_gx_gen_dirs=()
for _d in ${GX_GAME_DATA:+"${GX_GAME_DATA}"} "${GX_OVERLAY_SRC_DIRS[@]}"; do
    _gx_gen_dirs+=(--game-dir "${_d}")
done
if [[ -n "${GX_OVERLAY_RESOLVE_ONLY:-}" ]]; then
    exec python3 "${_gx_gen}" --resolve "${_gx_gen_dirs[@]}"
fi

# THE TARBALL SHIPPED ZERO ARCHIVES, and that is a join refusal.
#
# This bundled the engine and its .so files and nothing else, while its macOS counterpart carries the
# overlay inside the .app at Contents/Resources/GeneralsXPatch. So a Linux player who installed this
# got the right sourceID and the WRONG dataID - every peer refused them with DATA_DIFFERS, which
# reads as a network fault rather than a missing archive. Measured 2026-08-20: 0 of the 8 archives
# the fleet mounts were in the tarball.
#
# The same overlay list every other platform reads. There is no second definition of the set.
# shellcheck source=scripts/build/lib-overlay.sh
source "${SCRIPT_DIR}/../lib-overlay.sh"

copy_ldd_deps() {
    local root="$1"
    [[ -e "${root}" ]] || return 0

    while IFS= read -r dep; do
        case "${dep}" in
            linux-vdso.so.1 | \
            /lib64/ld-linux* | /lib/*/ld-linux* | /usr/lib/*/ld-linux* | /usr/lib64/ld-linux* | \
            /lib/*/libc.so.* | /lib64/libc.so.* | /usr/lib/*/libc.so.* | /usr/lib64/libc.so.* | \
            /lib/*/libm.so.* | /lib64/libm.so.* | /usr/lib/*/libm.so.* | /usr/lib64/libm.so.* | \
            /lib/*/libpthread.so.* | /lib64/libpthread.so.* | /usr/lib/*/libpthread.so.* | /usr/lib64/libpthread.so.* | \
            /lib/*/librt.so.* | /lib64/librt.so.* | /usr/lib/*/librt.so.* | /usr/lib64/librt.so.* | \
            /lib/*/libdl.so.* | /lib64/libdl.so.* | /usr/lib/*/libdl.so.* | /usr/lib64/libdl.so.*)
                continue
                ;;
        esac

        cp -a "${dep}" "${BUNDLE_DIR}/" 2>/dev/null || true
        if [[ -L "${dep}" ]]; then
            local resolved
            resolved="$(readlink -f "${dep}")"
            cp -a "${resolved}" "${BUNDLE_DIR}/" 2>/dev/null || true
        fi
    done < <(ldd "${root}" | awk '{for (i = 1; i <= NF; ++i) { if ($i ~ /^\//) { print $i; break } }}' | sort -u)
}

echo "Bundling GeneralsXZH (Linux x86_64)"

# Validate binary
if [[ ! -f "${BINARY_SRC}" ]]; then
    echo "ERROR: Binary not found at ${BINARY_SRC}"
    echo "Build first: ./scripts/build/linux/docker-build-linux-zh.sh linux64-deploy"
    exit 1
fi
if [[ ! -s "${BINARY_SRC}" ]]; then
    echo "ERROR: Binary at ${BINARY_SRC} is empty - build may have failed"
    exit 1
fi

# Check if DXVK libraries exist
if [[ ! -d "${DXVK_LIB_DIR}" ]]; then
    echo "ERROR: DXVK libraries not found at ${DXVK_LIB_DIR}"
    echo "Configure first: ./scripts/build/linux/docker-configure-linux.sh linux64-deploy"
    exit 1
fi

# Check if SDL3 libraries exist
if [[ ! -d "${SDL3_LIB_DIR}" ]]; then
    echo "ERROR: SDL3 libraries not found at ${SDL3_LIB_DIR}"
    echo "Build first: ./scripts/build/linux/docker-build-linux-zh.sh linux64-deploy"
    exit 1
fi

if [[ ! -d "${SDL3_IMAGE_LIB_DIR}" ]]; then
    echo "ERROR: SDL3_image libraries not found at ${SDL3_IMAGE_LIB_DIR}"
    echo "Build first: ./scripts/build/linux/docker-build-linux-zh.sh linux64-deploy"
    exit 1
fi

# Check if GameSpy library exists
if [[ ! -f "${GAMESPY_LIB}" ]]; then
    echo "ERROR: GameSpy library not found at ${GAMESPY_LIB}"
    echo "Build first: ./scripts/build/linux/docker-build-linux-zh.sh linux64-deploy"
    exit 1
fi

# Prepare temp staging directory
STAGE_DIR="$(mktemp -d)"
trap 'rm -rf "${STAGE_DIR}"' EXIT
BUNDLE_DIR="${STAGE_DIR}/GeneralsXZH-linux"
mkdir -p "${BUNDLE_DIR}"

echo "  Staging files to ${BUNDLE_DIR}..."

# Binary
echo "  + GeneralsXZH"
cp "${BINARY_SRC}" "${BUNDLE_DIR}/GeneralsXZH"
chmod +x "${BUNDLE_DIR}/GeneralsXZH"

# The engine's DWARF was ~86 MB of the gzipped download. --strip-debug keeps .symtab and the GNU build-id note, so
# `crash-symbols.py extract` on the shipped binary still writes the same linux.gxsym (it reads only `nm` and the build-id).
# The DWARF is kept BESIDE the tarball (<tarball>.debug, matched to the binary by build-id), never in it. Stripped before
# patchelf below, so patchelf edits the final file.
if ! command -v strip > /dev/null 2>&1 || ! command -v objcopy > /dev/null 2>&1 || ! command -v readelf > /dev/null 2>&1; then
    echo "ERROR: strip/objcopy/readelf (binutils) are not installed - cannot drop the debug info from the shipped binary." >&2
    exit 1
fi
OUTPUT_DEBUG="${OUTPUT_TARBALL%.tar.gz}.debug"
objcopy --only-keep-debug --compress-debug-sections=zlib "${BUNDLE_DIR}/GeneralsXZH" "${STAGE_DIR}/GeneralsXZH.debug"
strip --strip-debug "${BUNDLE_DIR}/GeneralsXZH"
echo "  - debug info stripped (kept beside the tarball as $(basename "${OUTPUT_DEBUG}"))"

# The openal-soft this engine was built against, and a runpath
# of $ORIGIN so it is the one that loads. The tarball shipped no libopenal at all, so every player
# ran the distro's copy - see scripts/build/linux/lib-openal.sh.
# shellcheck source=scripts/build/linux/lib-openal.sh
source "${SCRIPT_DIR}/lib-openal.sh"
gx_origin_runpath "${BUNDLE_DIR}/GeneralsXZH" || exit 1
gx_openal_stage "${BUILD_DIR}" "${BUNDLE_DIR}" "${BUNDLE_DIR}/licenses/openal-soft" || exit 1

# DXVK libraries. cp -a: the .so and .so.0 names are symlinks in the build tree, and a plain cp shipped every one of
# these libraries three times over.
echo "  + DXVK libraries"
cp -a "${DXVK_LIB_DIR}"/libdxvk_d3d8.so* "${BUNDLE_DIR}/" 2>/dev/null || echo "    (WARNING: libdxvk_d3d8.so not found)"
cp -a "${DXVK_LIB_DIR}"/libdxvk_d3d9.so* "${BUNDLE_DIR}/" 2>/dev/null || true

# SDL3 and SDL3_image libraries (cp -a, as above)
echo "  + SDL3 libraries"
cp -a "${SDL3_LIB_DIR}"/libSDL3.so* "${BUNDLE_DIR}/"
cp -a "${SDL3_IMAGE_LIB_DIR}"/libSDL3_image.so* "${BUNDLE_DIR}/"

# GameSpy library
echo "  + GameSpy library"
cp "${GAMESPY_LIB}" "${BUNDLE_DIR}/"

# SagePatch (optional, gated by RTS_BUILD_OPTION_SAGE_PATCH at configure time).
SAGE_PATCH_LIB="${BUILD_DIR}/Patches/SagePatch/libsage_patch.so"
if [[ -f "${SAGE_PATCH_LIB}" ]]; then
    echo "  + libsage_patch (SagePatch QoL)"
    cp "${SAGE_PATCH_LIB}" "${BUNDLE_DIR}/"
fi

# Copy FFmpeg runtime libs transitively so the bundle is independent of host SONAME layout.
echo "  + FFmpeg runtime libraries"
shopt -s nullglob
ffmpeg_roots=(
    "${FFMPEG_LIB_DIR}"/libavcodec.so*
    "${FFMPEG_LIB_DIR}"/libavformat.so*
    "${FFMPEG_LIB_DIR}"/libavutil.so*
    "${FFMPEG_LIB_DIR}"/libswresample.so*
    "${FFMPEG_LIB_DIR}"/libswscale.so*
    "${FFMPEG_DEP_LIB_DIR}"/libavcodec.so*
    "${FFMPEG_DEP_LIB_DIR}"/libavformat.so*
    "${FFMPEG_DEP_LIB_DIR}"/libavutil.so*
    "${FFMPEG_DEP_LIB_DIR}"/libswresample.so*
    "${FFMPEG_DEP_LIB_DIR}"/libswscale.so*
)
shopt -u nullglob
for ffmpeg_root in "${ffmpeg_roots[@]}"; do
    cp -a "${ffmpeg_root}" "${BUNDLE_DIR}/" 2>/dev/null || true
    copy_ldd_deps "${ffmpeg_root}"
done

if ! compgen -G "${BUNDLE_DIR}/libavcodec.so*" > /dev/null; then
    echo "ERROR: Missing required bundle library libavcodec.so*"
    exit 1
fi

# The libraries this project builds (SDL3, SDL3_image, openal-soft, GameSpy, SagePatch) shipped their DWARF too. Only a
# file that carries .debug_info is touched, so the distro's FFmpeg tree (none) stays byte-for-byte the package's.
for gx_lib in "${BUNDLE_DIR}"/*.so*; do
    [[ -f "${gx_lib}" && ! -L "${gx_lib}" ]] || continue
    gx_sections="$(readelf -S -W "${gx_lib}")"   # a plain assignment, so set -e stops on a readelf failure (inside [[ ]] it would not)
    [[ "${gx_sections}" == *" .debug_info "* ]] || continue
    strip --strip-debug "${gx_lib}"
    echo "  - debug info stripped from $(basename "${gx_lib}")"
done

# Bundled faces (Russo One, SIL OFL 1.1: the main menu's version line); run.sh points GENERALSX_FONT_DIR here.
echo "  + fonts/ (Russo One + OFL text)"
mkdir -p "${BUNDLE_DIR}/fonts"
# The engine looks a bundled face up as <family lowercased, no spaces>.ttf: russoone.ttf.
cp "${PROJECT_ROOT}/resources/fonts/RussoOne-Regular.ttf" "${BUNDLE_DIR}/fonts/russoone.ttf" || exit 1
cp "${PROJECT_ROOT}/resources/fonts/RussoOne-OFL.txt" "${BUNDLE_DIR}/fonts/" || exit 1

# DXVK config
if [[ -f "${DXVK_CONF_SRC}" ]]; then
    echo "  + dxvk.conf"
    cp "${DXVK_CONF_SRC}" "${BUNDLE_DIR}/dxvk.conf"
else
    echo "WARNING: ${DXVK_CONF_SRC} not found - terrain shaders may fail"
fi

# Stage the community-patch overlay beside the exe: the game data is a sibling the wrapper never cds into, so the
# overlay stays outside the asset root, and run.sh exports GENERALSX_PATCH_PATH. A missing optional archive is fatal,
# as in the other packagers. gx_overlay_count runs first and the optional list is captured, because
# `while read < <(...)` discards the producer's exit status.
GX_PATCH_STAGE="${BUNDLE_DIR}/GeneralsXPatch"
mkdir -p "${GX_PATCH_STAGE}"

# GENERATE !GXUI.big HERE, the way the Windows packager
# already does. It is now on overlay-archives.txt, so a missing copy is a refusal rather than a
# quiet omission - and only package-windows-share.ps1 ran the generator, despite a comment in
# overlay-optional.txt claiming iOS, Linux and Windows all did. They did not; that line was wrong
# when it was written and is corrected in the same commit as this.
#
# Deterministic and needs no network: it slices retail bytes out of WindowZH.big and rebuilds the
# archive, so two hosts produce identical output and assetID agrees. The source is looked for the
# same way the archives are, and a host without retail data gets the generator's own message
# naming --game-dir rather than a confusing "mandatory archive missing" later on.

# Generate into a TEMP DIR that is then searched FIRST, not straight into the stage. Writing into
# the stage looks equivalent and is not: the staging loop below resolves every archive through
# gx_find_overlay_archive, which searches the SOURCE directories, so a file placed directly in the
# stage is invisible to it and the mandatory check then refuses a bundle whose archive is sitting
# right there. Routing the generated copy through the same search keeps ONE code path, so the -f/-s
# test, the plain-cp dereference and the "only list what was actually staged" rule all apply to it
# exactly as they do to a downloaded archive.
GX_GENERATED_DIR="$(mktemp -d)"
trap 'rm -rf "${STAGE_DIR}" "${GX_GENERATED_DIR}"' EXIT  # one EXIT trap per shell: this replaces the STAGE_DIR one above, so it keeps both
if [[ -f "${_gx_gen}" ]]; then
    if ! python3 "${_gx_gen}" --dest "${GX_GENERATED_DIR}" "${_gx_gen_dirs[@]}" --quiet; then
        echo "ERROR: could not generate the project's own overlay archives." >&2
        echo "  Set GX_OVERLAY_SRC to the directory holding the retail data AND the overlay archives -" >&2
        echo "  /root/gamedata on the harness host - or GX_GAME_DATA to one holding WindowZH.big alone." >&2
        exit 1
    fi
else
    echo "ERROR: overlay generator missing at ${_gx_gen} - run this from a checkout." >&2
    exit 1
fi

# Searches the sibling GeneralsXPatch first (the place gx_overlay_dir() computes), then the game folder and a
# GeneralsXPatch under it, so migrated and unmigrated packaging boxes both work. A usable archive is -f AND -s:
# -f alone accepts a zero-byte file (dataID then matches no peer), -s alone accepts a directory.
gx_find_overlay_archive() {
    local name="$1" dir
    for dir in "${GX_GENERATED_DIR}" "${GX_OVERLAY_SRC_DIRS[@]}"; do
        [[ -n "${dir}" ]] || continue
        if [[ -f "${dir}/${name}" && -s "${dir}/${name}" ]]; then
            printf '%s\n' "${dir}/${name}"
            return 0
        fi
    done
    return 1
}

# The two lists have different consequences and are tracked separately. Discarding the mandatory
# archives because an optional one was absent would take a tarball that joins the fleet perfectly
# and make it join nobody.
gx_staged=0
gx_missing_required=()
gx_missing_optional=()
gx_staged_optional=()

# Required: the set every peer must mount or dataID does not match.
gx_overlay_count > /dev/null || exit 1
while IFS= read -r gx_arch; do
    [[ -n "${gx_arch}" ]] || continue
    if gx_src="$(gx_find_overlay_archive "${gx_arch}")"; then
        # PLAIN cp, NOT `cp -a`: a packaging box that symlinks its archives passes `[[ -f link && -s link ]]` (both tests follow the link),
        # and `cp -a` would then copy the LINK, leaving a dangling symlink in the tarball. The patch folder would look complete and
        # validate, the engine would mount nothing, and dataID would match no peer. bundle-macos-zh.sh uses plain cp on the same two lines.
        cp "${gx_src}" "${GX_PATCH_STAGE}/${gx_arch}" || exit 1
        echo "      [required] ${gx_arch}"
        gx_staged=$((gx_staged + 1))
    else
        gx_missing_required+=("${gx_arch}")
    fi
done < <(gx_overlay_archives)

# Optional: ships either way, and the default decides only what the file is CALLED on arrival -
# <name>.big is mounted, <name>.big.off is not (the overlay scan matches "*.big", and
# SearchStringMatches requires pattern and name to terminate together). Shipping it switched off
# rather than not shipping it is the point: enabling it later is then a rename, not a download.
#
# Captured, not process-substituted: one read, one status, and the loop cannot see different bytes
# from the ones the check passed. Empty output is legitimate (a build with no optional content is a
# good build), so the guard is on STATUS and never on count - and `<<<` on an empty string yields a
# single empty line, which the -n test drops.
GX_OPTIONAL_LINES="$(gx_overlay_optional)" || exit 1
while IFS= read -r gx_line; do
    [[ -n "${gx_line}" ]] || continue
    gx_name="$(gx_overlay_optional_name "${gx_line}")"
    gx_dflt="$(gx_overlay_optional_default "${gx_line}")"
    # if/else rather than `[[ test ]] && assignment`, because errexit exempts every element of an
    # AND-list but the last: the bare form is safe at statement level and exits with status 1 the
    # moment anyone moves it into a helper or to the end of the script. The GX_OVERLAY_SIBLING
    # comment in deploy-linux-zh.sh records the same measurement.
    if [[ "${gx_dflt}" == "off" ]]; then
        gx_out="${gx_name}${GX_OVERLAY_OFF_SUFFIX}"
    else
        gx_out="${gx_name}"
    fi
    if gx_src="$(gx_find_overlay_archive "${gx_name}")"; then
        # Plain cp for the same reason as the mandatory loop above: never stage a symlink.
        cp "${gx_src}" "${GX_PATCH_STAGE}/${gx_out}" || exit 1
        echo "      [${gx_dflt}] ${gx_out}"
        gx_staged=$((gx_staged + 1))
        gx_staged_optional+=("${gx_name}|$(gx_overlay_optional_label "${gx_line}")")
    else
        gx_missing_optional+=("${gx_name}")
    fi
done <<< "${GX_OPTIONAL_LINES}"

# The two manifests, shipped as data rather than compiled into anything so they cannot drift from
# the lists. optional.txt names only what was actually staged - offering a toggle for an archive
# that is not there would be a switch that silently does nothing - and required.txt is the bare
# filename set the launcher's readiness check reads. A .txt in here is inert to the engine, whose
# overlay scan matches "*.big".
#
# INSIDE THIS GUARD ON PURPOSE, as on macOS: this is the arm where every mandatory archive really
# was staged, so neither file can advertise a set the tarball does not have.
if [[ ${#gx_missing_required[@]} -eq 0 ]]; then
    : > "${GX_PATCH_STAGE}/optional.txt"
    for gx_o in ${gx_staged_optional[@]+"${gx_staged_optional[@]}"}; do
        printf '%s\n' "${gx_o}" >> "${GX_PATCH_STAGE}/optional.txt"
    done
    : > "${GX_PATCH_STAGE}/required.txt"
    gx_overlay_archives >> "${GX_PATCH_STAGE}/required.txt" || exit 1
    # SCOPE, decided (launcher-maps): the Flatpak (flatpak/*.yml, build-linux-flatpak.yml) carries
    # no GeneralsXPatch overlay at all today (grep -c GeneralsXPatch = 0 in all three), so it ships none of the
    # overlay archives either; the maps ride with the overlay and gain nothing there that dataID does not
    # already lose. A Flatpak player still gets the maps by lobby transfer.
    gx_overlay_stage_shipped_maps "${GX_PATCH_STAGE}" || exit 1
    echo "  + GeneralsXPatch/ (${gx_staged} archive(s) + required.txt + optional.txt)"
fi

if [[ ${#gx_missing_required[@]} -gt 0 || ${#gx_missing_optional[@]} -gt 0 ]]; then
    if [[ "${GX_BUNDLE_ALLOW_NO_OVERLAY:-0}" == "1" ]]; then
        # The same escape hatch, the same variable and the same stamp as bundle-macos-zh.sh, for a
        # deliberately incomplete packaging smoke test. It did not exist here before, and adding it
        # changes nothing unless it is set: unset, both arms below are as fatal as the block this
        # replaces. It is here because the optional set is now a hard requirement and !GXUI.big is
        # BUILT rather than downloaded, so a packaging box that could produce a tarball yesterday
        # can be short of it today through no fault of its own.
        #
        # EITHER ARM IS A SMOKE TEST, and OVERLAY-MISSING.txt says "not a release" in both. Read by
        # the BUILD.txt step below, which must not ship the packager's statement that it is one.
        GX_BUNDLE_NOT_A_RELEASE=1
        if [[ ${#gx_missing_required[@]} -gt 0 ]]; then
            # A PARTIAL MANDATORY SET IS NOT A HALFWAY HOUSE, it is a third dataID that matches
            # nobody and costs the player the download anyway.
            rm -rf "${GX_PATCH_STAGE}"
            echo "WARNING: mandatory overlay archives missing - THIS TARBALL CANNOT JOIN ANY GAME."
            for gx_m in "${gx_missing_required[@]}"; do echo "  missing: ${gx_m}"; done
            {
                echo "GX_BUNDLE_INCOMPLETE=required"
                echo "This tarball was built with GX_BUNDLE_ALLOW_NO_OVERLAY=1."
                echo "It carries NO community-patch archives, computes a dataID that matches no peer,"
                echo "and every multiplayer join will be refused with DATA_DIFFERS."
                echo "It is a packaging smoke test, not a release. Missing:"
                for gx_m in "${gx_missing_required[@]}"; do echo "  ${gx_m}"; done
                for gx_m in ${gx_missing_optional[@]+"${gx_missing_optional[@]}"}; do
                    echo "  ${gx_m} (optional)"
                done
            } > "${BUNDLE_DIR}/OVERLAY-MISSING.txt"
        else
            # Mandatory set complete, so this tarball DOES join the fleet - it is merely short of
            # cosmetic content. Say exactly that rather than crying that it cannot play.
            echo "WARNING: optional overlay archives missing - the tarball still joins games,"
            echo "  but ships without this content and cannot switch it on later:"
            for gx_m in "${gx_missing_optional[@]}"; do echo "  missing: ${gx_m}"; done
            {
                echo "GX_BUNDLE_INCOMPLETE=optional"
                echo "This tarball was built with GX_BUNDLE_ALLOW_NO_OVERLAY=1."
                echo "The mandatory overlay is complete, so it JOINS games and computes the fleet dataID."
                echo "It is short of optional content, which cannot be switched on later because the"
                echo "toggle is a rename and not a download. It is a packaging smoke test, not a"
                echo "release. Missing:"
                for gx_m in "${gx_missing_optional[@]}"; do echo "  ${gx_m}"; done
            } > "${BUNDLE_DIR}/OVERLAY-MISSING.txt"
        fi
        echo "  GX_BUNDLE_ALLOW_NO_OVERLAY=1 set; continuing for a packaging-only build."
        echo "  Stamped ${BUNDLE_DIR}/OVERLAY-MISSING.txt - this tarball is not a release."
    else
        # REFUSE rather than ship a tarball that is short of what the .app carries. Fatal for BOTH
        # lists, matching bundle-macos-zh.sh and package-windows-share.ps1: a missing mandatory
        # archive means the engine starts, the game runs, and every peer says no; a missing optional
        # one cannot be switched on later, because the toggle is a rename and not a download.
        echo "ERROR: community-patch overlay incomplete - refusing to ship an incomplete tarball." >&2
        for gx_m in ${gx_missing_required[@]+"${gx_missing_required[@]}"}; do
            echo "  missing (required, moves dataID): ${gx_m}" >&2
        done
        for gx_m in ${gx_missing_optional[@]+"${gx_missing_optional[@]}"}; do
            echo "  missing (optional, dataID-neutral): ${gx_m}" >&2
        done
        for gx_m in "${GX_OVERLAY_SRC_DIRS[@]}"; do
            echo "  looked in: ${gx_m}" >&2
        done
        if [[ ${#gx_missing_required[@]} -gt 0 ]]; then
            echo "  A player on this tarball installs a game that plays single-player perfectly and is" >&2
            echo "  refused by every peer with DATA_DIFFERS, which reads as a network fault." >&2
        fi
        echo "  Set GX_OVERLAY_SRC to a directory holding them, or set" >&2
        echo "  GX_BUNDLE_ALLOW_NO_OVERLAY=1 for a deliberately incomplete packaging test." >&2
        exit 1
    fi
fi

# THE LOOSE DATA EVERY OTHER PLATFORM SHIPS.
# Data/INI/Multiplayer.ini (the sixteen colours) and Data/INI/Weapon.ini (the
# Toxin Tractor change, cut by scripts/tooling/make-weapon-ini.py from the CoreINI staged above) both go
# through the INI parser, so both are in iniCRC -> dataID: a tarball without them is refused by every
# Mac, iPad and Windows peer with DATA_DIFFERS. This tarball never carried the colour pair either.
# Served from <tarball>/gamedata through GENERALSX_DATA_OVERLAY (run.sh below), as the macOS .app
# does, never copied into the player's game folder. The overlay matches exact case, so the CSF goes in
# under the one spelling the Linux engine asks for (SDL3Main g_csfFile, data/<language>/generals.csf,
# language "english") - also the only spelling a case-insensitive packaging host can hold for both.
GX_MP_INI_SRC="${PROJECT_ROOT}/GeneralsZH/Data/INI/Multiplayer.ini"
GX_COLOR_CSF_SRC="${PROJECT_ROOT}/GeneralsZH/Data/English/Generals.csf"
GX_DATA_STAGE="${BUNDLE_DIR}/gamedata"
if [[ ! -f "${GX_MP_INI_SRC}" || ! -f "${GX_COLOR_CSF_SRC}" ]]; then
    echo "ERROR: ${GX_MP_INI_SRC} or ${GX_COLOR_CSF_SRC} is missing - a broken checkout." >&2
    exit 1
fi
mkdir -p "${GX_DATA_STAGE}/Data/INI" "${GX_DATA_STAGE}/data/english"
cp "${GX_MP_INI_SRC}" "${GX_DATA_STAGE}/Data/INI/Multiplayer.ini"
cp "${GX_COLOR_CSF_SRC}" "${GX_DATA_STAGE}/data/english/generals.csf"
# A case-insensitive packaging host (a Mac) folds data/ into Data/, and the Linux engine's exact-case
# overlay lookup then misses the CSF: lobby colour names read MISSING (dataID is unaffected, the CSF is
# not in iniCRC). Say so; package on the Linux host for a release.
if [[ " $(ls "${GX_DATA_STAGE}" | tr '\n' ' ') " != *" data "* ]]; then
    echo "WARNING: this volume is case-insensitive, so the tarball's CSF landed under Data/, not data/."
    echo "  Linux players on it get the retail colour names. Package on a case-sensitive volume."
fi
if python3 "${PROJECT_ROOT}/scripts/tooling/make-weapon-ini.py" --search "${GX_PATCH_STAGE}" \
        --game-dir "${GX_SRC_DIR}" ${GX_GAME_DATA:+--game-dir "${GX_GAME_DATA}"} --out "${GX_DATA_STAGE}/Data/INI/Weapon.ini"; then
    echo "  + gamedata/ (Multiplayer.ini, Generals.csf, $(python3 "${PROJECT_ROOT}/scripts/tooling/make-weapon-ini.py" --list | sed 's|^Data/INI/||' | tr '\n' ' '); moves dataID)"
elif [[ "${GX_BUNDLE_ALLOW_NO_OVERLAY:-0}" == "1" ]]; then
    # Stamped whatever the overlay block wrote, keeping only its list of missing archives (an
    # "optional" stamp's prose says the tarball joins games, which is no longer true).
    GX_BUNDLE_NOT_A_RELEASE=1
    echo "WARNING: Data/INI/Weapon.ini NOT staged - THIS TARBALL CANNOT JOIN ANY GAME."
    gx_stamp="${BUNDLE_DIR}/OVERLAY-MISSING.txt"
    gx_prev=""
    if [[ -f "${gx_stamp}" ]]; then
        gx_prev="$(sed -n '/^  /p' "${gx_stamp}")"
        if [[ -n "${gx_prev}" && "$(head -1 "${gx_stamp}")" == "GX_BUNDLE_INCOMPLETE=optional" ]]; then
            gx_prev="$(printf '%s\n' "${gx_prev}" | sed 's/$/ (optional)/')"
        fi
    fi
    {
        echo "GX_BUNDLE_INCOMPLETE=required"
        echo "This tarball was built with GX_BUNDLE_ALLOW_NO_OVERLAY=1 and carries no Data/INI/Weapon.ini"
        echo "(make-weapon-ini.py could not cut it from GeneralsXPatch), so it computes a dataID that"
        echo "matches no peer and every multiplayer join will be refused with DATA_DIFFERS."
        echo "It is a packaging smoke test, not a release. Missing:"
        echo "  Data/INI/Weapon.ini"
        [[ -z "${gx_prev}" ]] || printf '%s\n' "${gx_prev}"
    } > "${gx_stamp}"
else
    echo "ERROR: could not generate Data/INI/Weapon.ini from ${GX_PATCH_STAGE}." >&2
    exit 1
fi

# Run wrapper
echo "  + run.sh"
cat > "${BUNDLE_DIR}/run.sh" << 'WRAPPER'
#!/bin/bash
# GeneralsX: Linux wrapper for bundled runtime
SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"

# Set LD_LIBRARY_PATH to find DXVK, SDL3, and other libs in same directory
export LD_LIBRARY_PATH="${SCRIPT_DIR}:${LD_LIBRARY_PATH:-}"

# GeneralsX: Point the engine at the bundled community-patch overlay.
# Explicit rather than relying on <exe dir>/GeneralsXPatch: the default is correct for this layout
# but wrong for a deployed install, and one spelling that is always right beats two that differ.
if [[ -d "${SCRIPT_DIR}/GeneralsXPatch" ]]; then
    export GENERALSX_PATCH_PATH="${SCRIPT_DIR}/GeneralsXPatch"
fi
# GeneralsX: The loose data (colour pair, Weapon.ini) this tarball carries: the
# engine reads a relative path here before the working directory (StdLocalFileSystem.cpp).
# GeneralsX: ${VAR-default}, not ${VAR:-default}: SET BUT EMPTY means OFF and stays off, as in
# the macOS run.sh. The launcher starts a mod that way (gxio::mods): the overlay is read before the game folder and every
# archive, so it would replace the mod's own Weapon.ini, Multiplayer.ini and Generals.csf with ours.
if [[ -d "${SCRIPT_DIR}/gamedata" ]]; then
    export GENERALSX_DATA_OVERLAY="${GENERALSX_DATA_OVERLAY-${SCRIPT_DIR}/gamedata}"
fi

# Set DXVK environment
export DXVK_WSI_DRIVER="SDL3"
export DXVK_LOG_LEVEL="${DXVK_LOG_LEVEL:-info}"

# SagePatch (optional QoL: F11 screenshot, Scroll Lock cursor lock,
# Ctrl+PgUp/Dn brightness, Ctrl+1..5 window snap). Loaded via LD_PRELOAD only
# if libsage_patch.so is bundled. DXVK_HUD defaults to "fps" when active.
if [[ -f "${SCRIPT_DIR}/libsage_patch.so" && "${SAGE_PATCH_DISABLED:-0}" != "1" ]]; then
    if [[ -n "${LD_PRELOAD:-}" ]]; then
        export LD_PRELOAD="${SCRIPT_DIR}/libsage_patch.so:${LD_PRELOAD}"
    else
        export LD_PRELOAD="${SCRIPT_DIR}/libsage_patch.so"
    fi
    export DXVK_HUD="${DXVK_HUD:-fps}"
else
    export DXVK_HUD="${DXVK_HUD:-0}"
fi

# Auto-detect base Generals install path
if [[ -z "${CNC_GENERALS_INSTALLPATH:-}" && -d "${SCRIPT_DIR}/../Generals" ]]; then
    export CNC_GENERALS_INSTALLPATH="${SCRIPT_DIR}/../Generals/"
fi

# GeneralsX: NAME THE ZERO HOUR DATA ROOT, do not let it fall out of cwd.
#
# This wrapper execs the engine without cd-ing, so the asset root was whatever directory the user
# happened to be in. dataID is computed over the mounted archives and is cwd-relative, so the same
# install launched from two different directories computes two different dataIDs and the second one
# is refused by every peer with DATA_DIFFERS - which reads as a network fault, not a wrong cwd.
# The macOS .app launcher has always exported this; the tarball never did.
#
# Sibling first, because that is the layout the tarball's own instructions describe, then the
# conventional user path the Linux deploy script uses. An operator-set value always wins.
#
# GeneralsX @feature 13/11/2026 The home folder is ~/GeneralsVanguard from the rename on and ~/GeneralsX before it, as in
# the macOS run.sh: ~/GeneralsVanguard/GeneralsZH when it holds a non-empty INIZH.big, else ~/GeneralsX/GeneralsZH as
# before, else an existing (empty) ~/GeneralsVanguard/GeneralsZH.
if [[ -z "${CNC_GENERALS_ZH_PATH:-}" ]]; then
    _home_zh="${HOME}/GeneralsX/GeneralsZH"
    if [[ -s "${HOME}/GeneralsVanguard/GeneralsZH/INIZH.big" || ( ! -d "${_home_zh}" && -d "${HOME}/GeneralsVanguard/GeneralsZH" ) ]]; then
        _home_zh="${HOME}/GeneralsVanguard/GeneralsZH"
    fi
    for _zh in "${SCRIPT_DIR}/../GeneralsZH" "${SCRIPT_DIR}/../GeneralsMD" "${_home_zh}"; do
        if [[ -d "${_zh}" ]]; then
            export CNC_GENERALS_ZH_PATH="${_zh}/"
            break
        fi
    done
    unset _zh _home_zh
fi
if [[ -z "${CNC_GENERALS_ZH_PATH:-}" ]]; then
    echo "Generals Vanguard: no Zero Hour data found next to this folder or at ~/GeneralsVanguard/GeneralsZH" >&2
    echo "           (or ~/GeneralsX/GeneralsZH)." >&2
    echo "           Extract this tarball beside your GeneralsZH/ folder, or set" >&2
    echo "           CNC_GENERALS_ZH_PATH to it. Starting anyway - the engine will look in \$PWD." >&2
fi

# GeneralsX: Exclude LLVMpipe Vulkan ICD (LLVM 20.x crash workaround)
# libvulkan_lvp.so (LLVMpipe) crashes during static initialization with LLVM 20.x.
# Filter hardware-only ICDs via VK_DRIVER_FILES to prevent loading the crashing library.
# User can override by setting VK_DRIVER_FILES or VK_ICD_FILENAMES before running.
if [[ -z "${VK_DRIVER_FILES:-}" && -z "${VK_ICD_FILENAMES:-}" ]]; then
    _hw_icds=""
    for _dir in /usr/share/vulkan/icd.d /etc/vulkan/icd.d; do
        [[ -d "$_dir" ]] || continue
        for _f in "$_dir"/*.json; do
            [[ -f "$_f" ]] || continue
            _base="$(basename "$_f")"
            case "${_base,,}" in
                *lvp* | *lavapipe* | *softpipe* | *llvmpipe*)
                    echo "INFO: Vulkan ICD filter: skipping software ICD '$_base'" ;;
                *)
                    _hw_icds="${_hw_icds:+${_hw_icds}:}$_f" ;;
            esac
        done
    done
    if [[ -n "$_hw_icds" ]]; then
        export VK_DRIVER_FILES="$_hw_icds"
        echo "INFO: Vulkan ICD filter: VK_DRIVER_FILES=$VK_DRIVER_FILES"
    else
        echo "WARNING: Vulkan ICD filter: no hardware ICDs found, LLVMpipe exclusion skipped"
        echo "WARNING: If startup crashes, set VK_DRIVER_FILES to your hardware Vulkan ICD JSON"
    fi
fi

# GeneralsX @bugfix 09/03/2026 - Work around openal-soft 1.25.1 movaps alignment crash
# alcOpenDevice() crashes with SIGSEGV in a 'movaps %xmm1, 0x26260(%rbx)' instruction
# inside openal-soft's device initializer. movaps requires 16-byte alignment; if the
# ALCdevice struct is not aligned correctly, it faults regardless of which backend is
# selected. Disabling CPU extensions forces openal-soft to use scalar code paths that
# do not have alignment requirements. The pipewire backend is also excluded because it
# has its own crash at device-open time on PipeWire 1.4.x.
# These env vars are read by openal-soft's static constructor at library load time,
# so they must be set here in the launcher before the binary starts.
# User can override by setting ALSOFT_DISABLE_CPU_EXTS or ALSOFT_DRIVERS explicitly.
# GeneralsX: The crashes above were recorded with the DISTRO's 1.25.1,
# which this tarball no longer loads (it ships 1.24.2 beside the binary). Kept as defaults because
# nobody has measured the bundled copy without them. Pulse first still follows default-output
# changes: the Pulse backend reports them, on PipeWire desktops too (via pipewire-pulse). The
# native PipeWire backend is built in, so ALSOFT_DRIVERS=pipewire selects it.
if [[ -z "${ALSOFT_DISABLE_CPU_EXTS:-}" ]]; then
    export ALSOFT_DISABLE_CPU_EXTS="all"
    echo "INFO: OpenAL: ALSOFT_DISABLE_CPU_EXTS=all (movaps alignment crash workaround)"
fi
if [[ -z "${ALSOFT_DRIVERS:-}" ]]; then
    export ALSOFT_DRIVERS="pulse,alsa,oss,jack,null,wave"
    echo "INFO: OpenAL: ALSOFT_DRIVERS=$ALSOFT_DRIVERS (pipewire excluded)"
fi

# GeneralsX: A MOD (the launcher's gxio::mods) starts this wrapper from the mod's own Zero Hour
# folder, named in CNC_GENERALS_ZH_PATH beside GENERALSX_MOD_NAME, with the overlay off (above). DXVK reads dxvk.conf and writes
# its log and cache against the cwd, which is then the mod's folder: pinned to this folder, so a dxvk.conf a Windows mod carries
# is not read and nothing is written into the mod. The launcher reads this file for GENERALSX_MOD_NAME before it starts a mod.
if [[ -n "${GENERALSX_MOD_NAME:-}" ]]; then
    export DXVK_CONFIG_FILE="${DXVK_CONFIG_FILE:-${SCRIPT_DIR}/dxvk.conf}"
    export DXVK_LOG_PATH="${DXVK_LOG_PATH:-${SCRIPT_DIR}}"
    export DXVK_STATE_CACHE_PATH="${DXVK_STATE_CACHE_PATH:-${SCRIPT_DIR}}"
fi

# GeneralsX: The tarball's own fonts folder (Russo One): the engine tries it before Fontconfig.
if [[ -d "${SCRIPT_DIR}/fonts" ]]; then
    export GENERALSX_FONT_DIR="${GENERALSX_FONT_DIR:-${SCRIPT_DIR}/fonts}"
fi

# GeneralsX: READ THE dxvk.conf THIS TARBALL SHIPS. DXVK loads $DXVK_CONFIG_FILE,
# else $PWD/dxvk.conf (util/config/config.cpp getUserConfig), and this wrapper never cds: the launcher
# starts it with the cwd at the Zero Hour data root. So the conf beside this script was never read and
# Linux terrain went without the 16x anisotropy it carries. A caller's DXVK_CONFIG_FILE, or a dxvk.conf
# the player keeps in the directory DXVK would read, still wins.
if [[ -z "${DXVK_CONFIG_FILE:-}" && ! -f dxvk.conf && -f "${SCRIPT_DIR}/dxvk.conf" ]]; then
    export DXVK_CONFIG_FILE="${SCRIPT_DIR}/dxvk.conf"
fi

# GeneralsX: THE SHIPPED MAPS ARE INSTALLED HERE TOO.
# This tarball carries GeneralsXPatch/ShippedMaps/<Name>/ (scripts/build/overlay-maps.txt), but only the
# launcher's PLAY copied them into the engine's <userdata>/Maps, and the Linux launcher neither installs nor finds a
# tarball engine - so a player who starts this script got them only by lobby transfer. The rule is gxio shippedmaps.rs's:
# a map is (re)installed when its <Name>.map is missing or its bytes differ; only the shipped folder's own regular files
# are written, the .map last, each through a fresh temp file and a rename; nothing is deleted; a symlink or a folder without
# <Name>.map is skipped. The folder is the one the ENGINE reads (GlobalData.cpp + GXUserDataDir.h: GX_USERDATA_DIR, else
# $XDG_DATA_HOME, else ~/.local/share, then GeneralsVanguard or GeneralsX by gx_product_dir, then GeneralsZH). A failure is
# one line and never stops the game.
# scripts/build/test-runsh-shipped-maps.sh runs this text in a tarball-shaped tree.
# The temp is a FRESH file from mktemp (created exclusively, never an existing name), so a symlink planted at a predictable
# name can never be written through and two launches sharing one user folder cannot write into
# each other's temp. A folder sitting at the target's name is refused: mv would move the file INTO it and call that done.
# GeneralsX @feature 13/11/2026 GeneralsVanguard or GeneralsX under $1, the engine's rule (WWLib gxproductdir.h): a
# GeneralsVanguard holding an entry whose name does not start with '.', else GeneralsX when it is a folder, else an
# empty GeneralsVanguard, else GeneralsX (created as before). Nothing here creates the new name.
gx_product_dir() {
    # find, not a glob: a HOME or XDG_DATA_HOME holding [ ] * ? would be read as a pattern (review rename-r1 r2). -H
    # follows a GeneralsVanguard that is itself a symlink, as the engine's directory_iterator does (review rename-r1 r3).
    if [[ -n "$(find -H "$1/GeneralsVanguard" -mindepth 1 -maxdepth 1 ! -name '.*' -print -quit 2>/dev/null)" ]] \
        || [[ ! -d "$1/GeneralsX" && -d "$1/GeneralsVanguard" ]]; then
        printf '%s\n' "$1/GeneralsVanguard"
    else
        printf '%s\n' "$1/GeneralsX"
    fi
}
gx_put_shipped_file() {  # <file> <dest folder>: a fresh temp beside the target, then a rename over it
    local dst="${2}/${1##*/}" tmp
    if [[ ! -d "${dst}" ]] && tmp="$(mktemp "${dst}.gxtmp.XXXXXX" 2>/dev/null)"; then
        cp "${1}" "${tmp}" 2>/dev/null && chmod 644 "${tmp}" 2>/dev/null && mv -f "${tmp}" "${dst}" 2>/dev/null && return 0
        rm -f "${tmp}" 2>/dev/null
    fi
    echo "GeneralsX: shipped map ${2##*/} was not installed: cannot write ${dst}" >&2
    return 1
}
gx_install_shipped_maps() {
    local src="${GENERALSX_PATCH_PATH:-${SCRIPT_DIR}/GeneralsXPatch}/ShippedMaps" ud maps dir name f ok
    [[ -d "${src}" ]] || return 0   # an older payload: nothing to install, nothing to say
    # Present but unlistable: the glob below would match nothing and the maps would be silently skipped.
    if [[ ! -r "${src}" ]]; then
        echo "GeneralsX: shipped maps: cannot list ${src}; none installed" >&2
        return 0
    fi
    if [[ -n "${GX_USERDATA_DIR+x}" ]]; then
        # The engine refuses an empty or relative value and does not start: nothing to install for.
        [[ "${GX_USERDATA_DIR}" == /* ]] || return 0
        ud="${GX_USERDATA_DIR}"
    elif [[ -n "${XDG_DATA_HOME+x}" ]]; then
        # Set but empty, the engine resolves a cwd-relative folder; do not guess which.
        [[ -n "${XDG_DATA_HOME}" ]] || return 0
        ud="$(gx_product_dir "${XDG_DATA_HOME}")/GeneralsZH"
    elif [[ -n "${HOME:-}" ]]; then
        ud="$(gx_product_dir "${HOME}/.local/share")/GeneralsZH"
    else
        return 0
    fi
    maps="${ud%/}/Maps"
    for dir in "${src}"/*; do
        [[ -d "${dir}" && ! -L "${dir}" ]] || continue
        name="${dir##*/}"
        case "${name}" in *:*|*\\*) continue ;; esac   # not one plain segment everywhere (the launcher's safe_name)
        [[ -f "${dir}/${name}.map" && ! -L "${dir}/${name}.map" ]] || continue
        cmp -s "${dir}/${name}.map" "${maps}/${name}/${name}.map" 2>/dev/null && continue
        # A folder that cannot be LISTED hides its sidecars from the glob below; installing its .map alone would match on
        # every later start and never fetch them. The launcher refuses this case too.
        if [[ ! -r "${dir}" ]]; then
            echo "GeneralsX: shipped map ${name} was not installed: cannot list ${dir}" >&2
            continue
        fi
        # The player's own Maps/<Name> may be a link to a folder elsewhere (a shared or retail map folder): never write
        # through it. A linked Maps folder as a whole is fine; only this one level is refused.
        if [[ -L "${maps}/${name}" ]]; then
            echo "GeneralsX: shipped map ${name} was not installed: ${maps}/${name} is a link, left alone" >&2
            continue
        fi
        if ! mkdir -p "${maps}/${name}" 2>/dev/null; then
            echo "GeneralsX: shipped map ${name} was not installed: cannot create ${maps}/${name}" >&2
            continue
        fi
        # The sidecars first and the .map LAST: an interrupted install leaves the old .map, so the next start sees the
        # difference and tries again.
        ok=1
        for f in "${dir}"/*; do
            [[ "${f}" != "${dir}/${name}.map" && -f "${f}" && ! -L "${f}" ]] || continue
            gx_put_shipped_file "${f}" "${maps}/${name}" || { ok=0; break; }
        done
        [[ "${ok}" == 1 ]] && gx_put_shipped_file "${dir}/${name}.map" "${maps}/${name}"
    done
    return 0
}
gx_install_shipped_maps

exec "${SCRIPT_DIR}/GeneralsXZH" "$@"
WRAPPER
chmod +x "${BUNDLE_DIR}/run.sh"

# BUILD.txt states the commit this packed binary was built from; the launcher reads it from the engine's folder. The
# commit comes from the binary, never git HEAD: a 40-char sha next to its 7-12 char prefix, in either order (GCC puts
# the prefix first). No commit, no bundle. awk reads to the end: an early exit would SIGPIPE `strings` under pipefail.
# scripts/test/embedded-commit-test.sh runs this function from this file.
gx_embedded_commit() {
    strings -a -n 7 "$1" | awk '
        function sha(s) { return length(s) == 40 && s ~ /^[0-9a-f]+$/ }
        function short_of(s, full) { return length(s) >= 7 && length(s) <= 12 && index(full, s) == 1 }
        !found && sha(prev) && short_of($0, prev) { print prev; found = 1 }
        !found && sha($0) && short_of(prev, $0) { print $0; found = 1 }
        { prev = $0 }
        END { exit found ? 0 : 1 }'
}
gx_write_build_txt() {
    echo "  + BUILD.txt"
    if ! command -v strings > /dev/null 2>&1; then
        echo "ERROR: 'strings' (binutils) is not installed, so the commit embedded in the engine cannot be read."
        exit 1
    fi
    GX_ENGINE_COMMIT="$(gx_embedded_commit "${BUNDLE_DIR}/GeneralsXZH")" || {
        echo "ERROR: no commit sha is embedded in ${BUNDLE_DIR}/GeneralsXZH - rebuild the engine from a checkout."
        exit 1
    }
    GX_ENGINE_SHA256="$(sha256sum "${BUNDLE_DIR}/GeneralsXZH" | cut -d' ' -f1)"
    cat > "${BUNDLE_DIR}/BUILD.txt" << EOF_BUILD
GeneralsX - Linux build
built from commit : ${GX_ENGINE_COMMIT}
exe sha256        : ${GX_ENGINE_SHA256}
packaged          : $(date '+%Y-%m-%d %H:%M:%S')

Every peer in a match must run a build of this exact source. The engine hashes its simulation
source into a sourceID and refuses any join whose ID differs.
EOF_BUILD
    echo "    built from commit ${GX_ENGINE_COMMIT}"
}
if [[ "${GX_BUNDLE_NOT_A_RELEASE:-0}" == "1" ]]; then
    # OVERLAY-MISSING.txt already says "not a release"; a BUILD.txt would tell the launcher it is.
    echo "  - BUILD.txt skipped: this tarball is a packaging smoke test (OVERLAY-MISSING.txt), not a release."
else
    gx_write_build_txt
fi

# GPL-3 + EA's additional terms (LICENSE.md: "Any propagation or conveyance of this program must include this
# copyright notice and these terms"): every package carries the repo's LICENSE.md.
echo "  + LICENSE.md"
cp "${PROJECT_ROOT}/LICENSE.md" "${BUNDLE_DIR}/LICENSE.md" || exit 1
# Third-party licence notices (MIT/BSD/zlib/Apache/LGPL/GPL components we bundle or link): generated by
# scripts/legal/third_party_notices.py, CI-style check: `third_party_notices.py check` and `check-packagers`.
# Freshness gate: refuse to package a stale or incomplete notices file (Cargo.lock / licence data moved without regenerating).
python3 -I "${PROJECT_ROOT}/scripts/legal/third_party_notices.py" check || exit 1
echo "  + THIRD_PARTY_NOTICES.txt"
cp "${PROJECT_ROOT}/THIRD_PARTY_NOTICES.txt" "${BUNDLE_DIR}/THIRD_PARTY_NOTICES.txt" || exit 1

# Payload gate: every library in what was just built must be owned by a component of THIRD_PARTY_NOTICES.txt
# (a new transitive dylib/so otherwise ships with no notice). Fix: add it to resources/legal/third-party and regenerate.
python3 -I "${PROJECT_ROOT}/scripts/legal/third_party_notices.py" check-path --platform linux "${BUNDLE_DIR}" || exit 1

# Create tarball
echo ""
echo "Creating ${OUTPUT_TARBALL}..."
rm -f "${OUTPUT_TARBALL}" "${OUTPUT_DEBUG}"
# The .debug first: if it cannot be placed, no tarball is written whose DWARF the EXIT trap then deletes.
mv "${STAGE_DIR}/GeneralsXZH.debug" "${OUTPUT_DEBUG}"
echo "Debug info for this binary (not shipped): ${OUTPUT_DEBUG}"
(cd "${STAGE_DIR}" && tar -czf "${OUTPUT_TARBALL}" GeneralsXZH-linux/)

echo ""
echo "Bundle complete: ${OUTPUT_TARBALL}"
echo "Contents:"
tar -tzf "${OUTPUT_TARBALL}" | head -30
echo ""
echo "To use: extract alongside your game data directory (GeneralsZH/)"
echo "  (legacy fallback also supported: GeneralsMD/)"
echo "  tar -xzf GeneralsXZH-linux-x86_64.tar.gz"
echo "  ./GeneralsXZH-linux/run.sh -win"
