#!/usr/bin/env python3
"""Check that the APK includes a loadable set of Android ARM64 ELF libraries."""

import re
import subprocess
import sys
import tempfile
from pathlib import Path
from zipfile import ZipFile

REQUIRED = {
    "libc++_shared.so", "libmain.so", "libSDL3.so", "libSDL3_image.so",
    "libdxvk_d3d8.so", "libdxvk_d3d9.so", "libfreetype.so", "libgamespy.so",
}


def main():
    apk, ndk = map(Path, sys.argv[1:])
    llvm = ndk / "toolchains/llvm/prebuilt/linux-x86_64"
    readelf = llvm / "bin/llvm-readelf"
    public_libs = set(path.name for path in
                      (llvm / "sysroot/usr/lib/aarch64-linux-android/28").glob("*.so"))

    with ZipFile(apk) as archive, tempfile.TemporaryDirectory() as temp_dir:
        libraries = {Path(name).name: name for name in archive.namelist()
                     if name.startswith("lib/") and name.endswith(".so")}
        if REQUIRED - libraries.keys():
            sys.exit(f"Missing packaged libraries: {sorted(REQUIRED - libraries.keys())}")
        for library, path in libraries.items():
            if path != f"lib/arm64-v8a/{library}":
                sys.exit(f"Unexpected APK ABI: {path}")
            extracted = archive.extract(path, temp_dir)
            report = subprocess.check_output(
                [str(readelf), "-h", "-lW", "-d", "--dyn-syms", extracted], text=True)
            if not re.search(r"Machine:\s+AArch64", report):
                sys.exit(f"{library} is not AArch64")
            alignments = re.findall(r"^\s*LOAD\s+.*\s(0x[\da-fA-F]+)\s*$", report, re.M)
            if not alignments or any(int(a, 16) < 16384 for a in alignments):
                sys.exit(f"{library} does not support 16 KiB pages")
            soname = re.search(r"\(SONAME\).*\[([^]]+)\]", report)
            if not soname or soname[1] != library:
                sys.exit(f"{library} has an unexpected ELF SONAME")
            needed = set(re.findall(r"\(NEEDED\).*\[([^]]+)\]", report))
            missing = needed - libraries.keys() - public_libs
            if missing:
                sys.exit(f"{library} requires missing libraries: {sorted(missing)}")
            entry = {"libmain.so": "SDL_main", "libdxvk_d3d8.so": "Direct3DCreate8"}.get(library)
            if entry and not re.search(rf"\bGLOBAL\s+DEFAULT\s+\d+\s+{entry}\b", report):
                sys.exit(f"{library} does not export {entry}")
    print(f"Verified Android ARM64 ELF libraries in {apk.name}")


if __name__ == "__main__":
    main()
