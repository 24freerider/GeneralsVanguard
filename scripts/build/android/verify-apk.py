#!/usr/bin/env python3
"""Check that the APK includes a loadable set of Android ARM64 ELF libraries."""

import argparse
import re
import subprocess
import sys
import tempfile
from pathlib import Path
from io import BytesIO
from zipfile import ZipFile

REQUIRED = {
    "libc++_shared.so", "libmain.so", "libSDL3.so", "libSDL3_image.so",
    "libdxvk_d3d8.so", "libdxvk_d3d9.so", "libfreetype.so", "libgamespy.so",
    "libEGL_angle.so", "libGLESv2_angle.so",
}
LICENSE_ASSETS = {
    "ANGLE-LICENSE.txt", "DXVK-LICENSE.txt", "FFmpeg-LGPL-2.1.txt", "LICENSE.md",
    "OpenAL-Soft-LGPL.txt", "THIRD_PARTY_ANDROID.txt", "THIRD_PARTY_NOTICES.txt",
}
OPENWORLD_LIBRARIES = {"libopenworld.so", "libpython3.13.so", "libchaquopy_java.so"}
OPENWORLD_ASSETS = {"chaquopy/app.imy", "chaquopy/requirements-arm64-v8a.imy"}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("apk", type=Path)
    parser.add_argument("ndk", type=Path)
    parser.add_argument("--openworld", action="store_true", help="verify the optional Open World engine and Python assets")
    options = parser.parse_args()
    apk, ndk = options.apk, options.ndk
    llvm = ndk / "toolchains/llvm/prebuilt/linux-x86_64"
    readelf = llvm / "bin/llvm-readelf"
    public_libs = set(path.name for path in
                      (llvm / "sysroot/usr/lib/aarch64-linux-android/28").glob("*.so"))

    with ZipFile(apk) as archive, tempfile.TemporaryDirectory() as temp_dir:
        asset_files = {name.removeprefix("assets/") for name in archive.namelist()
                       if name.startswith("assets/") and not name.endswith("/")}
        if options.openworld:
            missing = (LICENSE_ASSETS | OPENWORLD_ASSETS) - asset_files
            extras = {name for name in asset_files - LICENSE_ASSETS if not name.startswith("chaquopy/")}
            if missing or extras:
                sys.exit(f"Unexpected or missing Open World assets: {sorted(missing | extras)}")
            with ZipFile(BytesIO(archive.read("assets/chaquopy/app.imy"))) as sources:
                files = set(sources.namelist())
                if "generator/template.map" not in files or any(
                        not {module + ".py", module + ".pyc"} & files
                        for module in ("vanguard_openworld", "worldserver/server")):
                    sys.exit("Missing Open World generator or server code")
        elif asset_files != LICENSE_ASSETS:
            sys.exit(f"Unexpected or missing APK assets: {sorted(asset_files ^ LICENSE_ASSETS)}")
        libraries = {}
        for path in archive.namelist():
            if not path.startswith("lib/") or path.endswith("/"):
                continue
            library = Path(path).name
            if not library.endswith(".so") or path != f"lib/arm64-v8a/{library}" or library in libraries:
                sys.exit(f"Unexpected or duplicate Android library: {path}")
            libraries[library] = path
        required = REQUIRED | OPENWORLD_LIBRARIES if options.openworld else REQUIRED
        if required - libraries.keys():
            sys.exit(f"Missing packaged libraries: {sorted(required - libraries.keys())}")
        for library, path in libraries.items():
            extracted = archive.extract(path, temp_dir)
            report = subprocess.check_output(
                [str(readelf), "-h", "-lW", "-d", "--dyn-syms", extracted], text=True)
            Path(extracted).unlink()
            if not re.search(r"Machine:\s+AArch64", report):
                sys.exit(f"{library} is not AArch64")
            alignments = re.findall(r"^\s*LOAD\s+.*\s(0x[\da-fA-F]+)\s*$", report, re.M)
            if not alignments or any(int(a, 16) < 16384 for a in alignments):
                sys.exit(f"{library} does not support 16 KiB pages")
            soname = re.search(r"\(SONAME\).*\[([^]]+)\]", report)
            expected_soname = ("libchaquopy_java-3.13.so" if options.openworld and
                               library == "libchaquopy_java.so" else library)
            if not soname or soname[1] != expected_soname:
                sys.exit(f"{library} has an unexpected ELF SONAME")
            needed = set(re.findall(r"\(NEEDED\).*\[([^]]+)\]", report))
            missing = needed - libraries.keys() - public_libs
            if missing:
                sys.exit(f"{library} requires missing libraries: {sorted(missing)}")
            entry = {"libmain.so": "SDL_main", "libopenworld.so": "SDL_main",
                     "libdxvk_d3d8.so": "Direct3DCreate8"}.get(library)
            if entry and not re.search(rf"\bGLOBAL\s+DEFAULT\s+\d+\s+{entry}\b", report):
                sys.exit(f"{library} does not export {entry}")
    print(f"Verified Android ARM64 ELF libraries in {apk.name}")


if __name__ == "__main__":
    main()
