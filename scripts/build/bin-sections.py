#!/usr/bin/env python3
# GeneralsX @tooling /11/2026 What differs between two builds of one commit, section by section.
#
#   python3 -I scripts/build/bin-sections.py list <binary>
#   python3 -I scripts/build/bin-sections.py compare <A> <B>     exit 0 = every loaded section equal, 1 = not, 2 = cannot tell
#
# WHY: "a warm build dir / a ccache hit ships the same binary as a cold build" is a claim about the CODE AND DATA the
# loader maps, and a whole-file hash cannot answer it: every toolchain here stamps something per link that is not code.
#   Mach-O  ld64 writes each object's mtime into the debug map (N_OSO stabs, in __LINKEDIT), and LC_UUID and the ad-hoc
#           code signature are computed over the whole file, so two links of identical objects differ outside sections.
#   PE      MSVC stamps the COFF TimeDateStamp, the optional-header CheckSum, the debug directory's TimeDateStamp and the
#           CodeView GUID/age on every link (why verify-4platform's Windows relink gate cannot report SUSPECT), and
#           WinMain.cpp compiles __TIME__/__DATE__ into .rdata.
#   ELF     .note.gnu.build-id is a hash of the output, so it moves whenever anything (debug info included) moves.
# So this hashes every section the loader maps, plus what the loader reads outside sections (Mach-O load commands and
# dyld's binding/fixup/export data in __LINKEDIT; PE and ELF headers and section/program tables; zero-fill sizes), and
# names everything else it saw differ. Only a PE link stamp found by structure (COFF and debug-directory TimeDateStamp,
# optional-header CheckSum, CodeView GUID/age, Mach-O LC_UUID) is MASKED. A __TIME__/__DATE__-shaped string is NOT
# masked - nothing here can prove a literal came from a macro - it is reported as such and the
# verdict is not EQUAL. No third-party modules: python3 -I.
import hashlib
import re
import struct
import sys

LOADED, OTHER = "loaded", "other"


def h16(b):
    return hashlib.sha256(b).hexdigest()[:16]


class Sec:
    def __init__(self, name, kind, data, file_off):
        self.name, self.kind, self.data, self.off = name, kind, data, file_off


class Img:
    """One architecture image: its sections plus what lives outside sections (named facts)."""

    def __init__(self, fmt, arch):
        self.fmt, self.arch, self.secs, self.facts, self.volatile = fmt, arch, [], {}, []
        # volatile: (file_offset, length, why) ranges the linker restamps on every link


# ---------------------------------------------------------------- Mach-O
MH64, FAT, FAT64 = 0xFEEDFACF, 0xCAFEBABE, 0xCAFEBABF
ZEROFILL_TYPES = {0x1, 0xC, 0x12}
N_STAB_OSO = 0x66


def macho_images(buf):
    magic_be = struct.unpack_from(">I", buf, 0)[0]
    if magic_be in (FAT, FAT64):
        n = struct.unpack_from(">I", buf, 4)[0]
        out = []
        for i in range(n):
            if magic_be == FAT:
                cpu, sub, off, size, _ = struct.unpack_from(">iiIII", buf, 8 + i * 20)
            else:
                cpu, sub, off, size, _, _ = struct.unpack_from(">iiQQII", buf, 8 + i * 32)
            out.append(macho_one(buf, off, "cpu%d.%d" % (cpu, sub & 0x00FFFFFF)))
        return out
    return [macho_one(buf, 0, None)]


def macho_one(buf, base, arch):
    magic, cpu, sub, _, ncmds, sizeofcmds, _, _ = struct.unpack_from("<IiiIIIII", buf, base)
    if magic != MH64:
        raise ValueError("unknown format (Mach-O magic 0x%08x is not 64-bit)" % magic)
    img = Img("macho", arch or "cpu%d.%d" % (cpu, sub & 0x00FFFFFF))
    p = base + 32
    symtab = None
    # What dyld reads outside sections is part of what runs (an import renamed in __LINKEDIT compared
    # EQUAL). The load commands themselves, LC_UUID zeroed; and every __LINKEDIT blob dyld interprets, by name.
    lc = bytearray(buf[base + 32:base + 32 + sizeofcmds])
    blobs = []
    for _ in range(ncmds):
        cmd, size = struct.unpack_from("<II", buf, p)
        if cmd == 0x19:  # LC_SEGMENT_64
            segname = buf[p + 8:p + 24].rstrip(b"\0").decode()
            nsects = struct.unpack_from("<I", buf, p + 64)[0]
            fileoff, filesize = struct.unpack_from("<QQ", buf, p + 40)
            if segname == "__LINKEDIT":
                img.facts["__LINKEDIT (symbols, strings, signature)"] = h16(buf[base + fileoff:base + fileoff + filesize])
            for s in range(nsects):
                q = p + 72 + s * 80
                sect = buf[q:q + 16].rstrip(b"\0").decode()
                _, size_, off = struct.unpack_from("<QQI", buf, q + 32)
                flags = struct.unpack_from("<I", buf, q + 64)[0]
                kind = OTHER if segname == "__DWARF" else LOADED
                if (flags & 0xFF) in ZEROFILL_TYPES:
                    data = b"zerofill:%d" % size_
                else:
                    data = bytes(buf[base + off:base + off + size_])
                img.secs.append(Sec("%s,%s" % (segname, sect), kind, data, base + off))
        elif cmd == 0x1B:  # LC_UUID
            img.facts["LC_UUID"] = buf[p + 8:p + 24].hex()
            lc[p - base - 32 + 8:p - base - 32 + 24] = b"\0" * 16
        elif cmd in (0x22, 0x80000022):  # LC_DYLD_INFO(_ONLY): rebase, bind, weak bind, lazy bind, export
            v = struct.unpack_from("<10I", buf, p + 8)
            for i, what in enumerate(("rebase", "bind", "weak_bind", "lazy_bind", "export")):
                blobs.append(("dyld_info " + what, v[2 * i], v[2 * i + 1]))
        elif cmd in (0x80000034, 0x80000033, 0x26, 0x29):  # chained fixups, exports trie, function starts, data in code
            off, size_ = struct.unpack_from("<II", buf, p + 8)
            blobs.append(({0x80000034: "chained fixups", 0x80000033: "exports trie", 0x26: "function starts",
                           0x29: "data in code"}[cmd], off, size_))
        elif cmd == 0xB:  # LC_DYSYMTAB: the indirect symbol table (which import each stub slot is)
            ioff, n = struct.unpack_from("<II", buf, p + 8 + 48)
            blobs.append(("indirect symbols", ioff, n * 4))
        elif cmd == 0x2:  # LC_SYMTAB
            symtab = struct.unpack_from("<IIII", buf, p + 8)
        elif cmd == 0x1D:  # LC_CODE_SIGNATURE
            off, size_ = struct.unpack_from("<II", buf, p + 8)
            img.facts["code signature"] = h16(buf[base + off:base + off + size_])
        p += size
    img.secs.append(Sec("(load commands, LC_UUID masked)", LOADED, bytes(lc), base + 32))
    for name, off, size_ in blobs:
        img.secs.append(Sec("__LINKEDIT:" + name, LOADED, bytes(buf[base + off:base + off + size_]), base + off))
    if symtab:
        symoff, nsyms, _, _ = symtab
        oso, rest = [], bytearray()
        for i in range(nsyms):
            e = buf[base + symoff + i * 16:base + symoff + i * 16 + 16]
            if e[4] == N_STAB_OSO:
                oso.append(e[8:16])                    # n_value = the object file's mtime
                rest += e[:8] + b"\0" * 8
            else:
                rest += e
        img.facts["symtab with N_OSO mtimes masked"] = h16(bytes(rest))
        img.facts["N_OSO object mtimes (%d)" % len(oso)] = h16(b"".join(oso))
    return img


# ---------------------------------------------------------------- ELF
def elf_images(buf):
    if buf[4] != 2 or buf[5] != 1:
        raise ValueError("unknown format (only 64-bit little-endian ELF)")
    shoff = struct.unpack_from("<Q", buf, 0x28)[0]
    shentsize, shnum, shstrndx = struct.unpack_from("<HHH", buf, 0x3A)
    machine = struct.unpack_from("<H", buf, 0x12)[0]
    img = Img("elf", "machine%d" % machine)
    phoff = struct.unpack_from("<Q", buf, 0x20)[0]
    ehsize, phentsize, phnum = struct.unpack_from("<HHH", buf, 0x34)
    img.secs.append(Sec("(ELF header + program headers)", LOADED, bytes(buf[:ehsize]) + bytes(buf[phoff:phoff + phentsize * phnum]), 0))
    hdrs = [struct.unpack_from("<IIQQQQIIQQ", buf, shoff + i * shentsize) for i in range(shnum)]
    stro = hdrs[shstrndx][4]
    for name_off, typ, flags, _, off, size, _, _, _, _ in hdrs:
        if typ == 0:
            continue
        name = buf[stro + name_off:buf.index(b"\0", stro + name_off)].decode()
        data = b"nobits:%d" % size if typ == 8 else bytes(buf[off:off + size])
        if name == ".note.gnu.build-id":
            img.facts[".note.gnu.build-id (a hash of the whole output)"] = h16(data)
            continue
        img.secs.append(Sec(name, LOADED if flags & 0x2 else OTHER, data, off))
    return [img]


# ---------------------------------------------------------------- PE
def pe_images(buf):
    pe = struct.unpack_from("<I", buf, 0x3C)[0]
    if buf[pe:pe + 4] != b"PE\0\0":
        raise ValueError("unknown format (MZ without PE signature)")
    machine, nsec, stamp, _, _, optsize, _ = struct.unpack_from("<HHIIIHH", buf, pe + 4)
    opt = pe + 24
    magic = struct.unpack_from("<H", buf, opt)[0]
    img = Img("pe", "machine0x%x" % machine)
    img.facts["COFF TimeDateStamp (link stamp)"] = "%08x" % stamp
    ck = opt + 64
    img.facts["optional-header CheckSum (link stamp)"] = "%08x" % struct.unpack_from("<I", buf, ck)[0]
    dd = opt + (112 if magic == 0x20B else 96)
    nrva = struct.unpack_from("<I", buf, opt + (108 if magic == 0x20B else 92))[0]
    secs = []
    p = opt + optsize
    # The headers the loader reads (entry point, image size, section table...) with only the link stamps zeroed
    # (a moved entry point or a grown zero-fill section compared EQUAL).
    hdr = bytearray(buf[pe:p + nsec * 40])
    hdr[8:12] = b"\0" * 4                       # COFF TimeDateStamp
    hdr[ck - pe:ck - pe + 4] = b"\0" * 4        # optional-header CheckSum
    img.secs.append(Sec("(PE headers + section table, stamps masked)", LOADED, bytes(hdr), pe))
    for i in range(nsec):
        name, vsize, rva, rawsize, rawptr = struct.unpack_from("<8sIIII", buf, p + i * 40)
        name = name.rstrip(b"\0").decode(errors="replace")
        size = min(vsize, rawsize) if vsize else rawsize
        secs.append((name, rva, size, rawptr))
        data = bytes(buf[rawptr:rawptr + size]) if rawsize else b"zerofill:%d" % vsize
        img.secs.append(Sec(name, LOADED, data, rawptr))

    def rva_to_off(rva):
        for _, srva, size, raw in secs:
            if srva <= rva < srva + size:
                return raw + rva - srva
        return None

    if nrva > 6:
        drva, dsize = struct.unpack_from("<II", buf, dd + 6 * 8)
        doff = rva_to_off(drva) if drva else None
        for i in range(dsize // 28 if doff is not None else 0):
            e = doff + i * 28
            img.volatile.append((e + 4, 4, "debug directory TimeDateStamp"))
            typ, dlen, _, raw = struct.unpack_from("<IIII", buf, e + 12)
            if typ == 2 and buf[raw:raw + 4] == b"RSDS":
                img.volatile.append((raw + 4, 20, "CodeView GUID/age"))
    return [img]


def load(path):
    buf = open(path, "rb").read()
    if len(buf) < 64:
        raise ValueError("unknown format (%d bytes)" % len(buf))
    m_le = struct.unpack_from("<I", buf, 0)[0]
    m_be = struct.unpack_from(">I", buf, 0)[0]
    if m_le == MH64 or m_be in (FAT, FAT64):
        return buf, macho_images(buf)
    if buf[:4] == b"\x7fELF":
        return buf, elf_images(buf)
    if buf[:2] == b"MZ":
        return buf, pe_images(buf)
    raise ValueError("unknown format (magic %s)" % buf[:4].hex())


# A __TIME__ ("HH:MM:SS") or __DATE__ ("Mmm dd yyyy") string, NUL-terminated, as the compiler emits them.
TIME_RE = re.compile(rb"[0-2][0-9]:[0-5][0-9]:[0-6][0-9]\0")
DATE_RE = re.compile(rb"(Jan|Feb|Mar|Apr|May|Jun|Jul|Aug|Sep|Oct|Nov|Dec) [ 0-3][0-9] [0-9]{4}\0")


def time_spans(data):
    return [(m.start(), m.end()) for r in (TIME_RE, DATE_RE) for m in r.finditer(data)]


def diff_runs(a, b):
    runs, i, n = [], 0, len(a)
    while i < n:
        if a[i] != b[i]:
            j = i
            while j < n and a[j] != b[j]:
                j += 1
            runs.append((i, j))
            i = j
        else:
            i += 1
    return runs


def explain(sa, sb, ia, ib):
    """For two same-size sections: None if equal, ([], reasons) if every differing byte is masked, else (unmasked runs, reasons)."""
    if sa.data == sb.data:
        return None
    if len(sa.data) != len(sb.data):
        return ([(0, max(len(sa.data), len(sb.data)))], ["size %d vs %d" % (len(sa.data), len(sb.data))])
    mask, why = [], set()
    for img, sec in ((ia, sa), (ib, sb)):
        for off, ln, w in img.volatile:
            if sec.off <= off < sec.off + len(sec.data):
                mask.append((off - sec.off, off - sec.off + ln, w))
    left = []
    for s, e in diff_runs(sa.data, sb.data):
        k = s
        while k < e:
            cov = [m for m in mask if m[0] <= k < m[1]]
            if not cov:
                left.append((k, e))
                break
            why.add(cov[0][2])
            k = max(m[1] for m in cov)
    tspans = [x for x in time_spans(sa.data) if x in time_spans(sb.data)]
    if left and all(any(t0 <= s and e <= t1 for t0, t1 in tspans) for s, e in left):
        why.add("time-shaped strings only (__TIME__/__DATE__?) - NOT masked: no proof they are macros")
    return (left, sorted(why))


def cmd_list(path):
    _, imgs = load(path)
    for img in imgs:
        print("format %s %s" % (img.fmt, img.arch))
        for s in img.secs:
            print("  %-7s %-28s %10d %s" % (s.kind, s.name, len(s.data), h16(s.data)))
        for k, v in img.facts.items():
            print("  fact    %-28s %s" % (k, v))
    return 0


def cmd_compare(a, b):
    ba, ia = load(a)
    bb, ib = load(b)
    if [i.fmt for i in ia] != [i.fmt for i in ib]:
        print("different formats: %s vs %s" % (ia[0].fmt, ib[0].fmt))
        return 2
    bad = 0
    timeonly = [0]
    print("whole file: %s %s  %s" % (h16(ba), h16(bb), "equal" if ba == bb else "differ"))
    for xa in ia:
        xb = next((x for x in ib if x.arch == xa.arch), None)
        if xb is None:
            print("ARCH %s only in A" % xa.arch)
            bad += 1
            continue
        print("format %s %s" % (xa.fmt, xa.arch))
        na = {s.name: s for s in xa.secs}
        nb = {s.name: s for s in xb.secs}
        for name in sorted(set(na) | set(nb)):
            sa, sb = na.get(name), nb.get(name)
            kind = (sa or sb).kind
            if sa is None or sb is None:
                print("  %-7s %-28s only in %s" % ("DIFFERS" if kind == LOADED else "other", name, "A" if sb is None else "B"))
                bad += kind == LOADED
                continue
            r = explain(sa, sb, xa, xb)
            if r is None:
                print("  %-7s %-28s %s" % ("EQUAL" if kind == LOADED else "other=", name, h16(sa.data)))
            elif not r[0]:
                print("  %-7s %-28s masked: %s" % ("MASKED" if kind == LOADED else "other~", name, ", ".join(r[1])))
            else:
                s, e = r[0][0]
                print("  %-7s %-28s %d differing run(s), first at +0x%x..+0x%x%s" % (
                    "DIFFERS" if kind == LOADED else "other!", name, len(r[0]), s, e, (" (" + "; ".join(r[1]) + ")") if r[1] else ""))
                bad += kind == LOADED
                timeonly[0] += kind == LOADED and any(w.startswith("time-shaped") for w in r[1])
        for k in sorted(set(xa.facts) | set(xb.facts)):
            va, vb = xa.facts.get(k), xb.facts.get(k)
            print("  fact    %-28s %s" % (k, "equal" if va == vb else "differs (%s vs %s)" % (va, vb)))
    print("VERDICT: %s" % ("LOADED SECTIONS EQUAL" if bad == 0 else "LOADED SECTIONS DIFFER (%d)" % bad))
    if bad and bad == timeonly[0]:
        print("NOTE: every difference is a time-shaped string at the same offset in both files (time-shaped)")
    return 0 if bad == 0 else 1


def main(argv):
    try:
        if len(argv) == 3 and argv[1] == "list":
            return cmd_list(argv[2])
        if len(argv) == 4 and argv[1] == "compare":
            return cmd_compare(argv[2], argv[3])
    except (ValueError, struct.error, IndexError, UnicodeDecodeError) as e:
        print("cannot read: %s" % e)
        return 2
    except OSError as e:
        print("cannot open: %s" % e)
        return 2
    print(__doc__ or "usage: bin-sections.py list <bin> | compare <A> <B>")
    return 2


if __name__ == "__main__":
    sys.exit(main(sys.argv))
