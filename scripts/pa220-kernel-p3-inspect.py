#!/usr/bin/env python3
"""PA-220: inspect an OpenWrt *-targz-sysupgrade.tar for a p3 install.

Reports where the kernel's root=/dev/mmcblk0p2 lives (offset, ELF section,
context) and the exact one-byte in-place patch that turns it into
mmcblk0p3, plus every file in the root .tar.gz that names mmcblk0p2 (the
OpenWrt-side work for a p3 install).  Writes a plain-text report; the
patch is described by offsets and sha256 values so the device can apply
and verify it with dd + sha256sum, no binary is redistributed.

usage: pa220-kernel-p3-inspect.py <sysupgrade.tar> <report.txt> [patch.env]
"""
import hashlib
import io
import struct
import sys
import tarfile

NEEDLE = b"root=/dev/mmcblk0p2"


def sha(b):
    return hashlib.sha256(b).hexdigest()


def elf_sections(k):
    """[(name, file_off, size, addr)] for an ELF32/64 of either endianness."""
    if k[:4] != b"\x7fELF":
        return None, []
    cls, end = k[4], k[5]
    e = ">" if end == 2 else "<"
    if cls == 2:
        shoff, = struct.unpack_from(e + "Q", k, 0x28)
        shentsize, shnum, shstrndx = struct.unpack_from(e + "HHH", k, 0x3A)
        fmt, noff, ooff, soff, aoff = e + "IIQQQQ", 0, 24, 32, 16
    else:
        shoff, = struct.unpack_from(e + "I", k, 0x20)
        shentsize, shnum, shstrndx = struct.unpack_from(e + "HHH", k, 0x2E)
        fmt, noff, ooff, soff, aoff = e + "IIIIII", 0, 16, 20, 12
    hdr = "ELF%d %s-endian, machine %d" % (
        64 if cls == 2 else 32, "big" if end == 2 else "little",
        struct.unpack_from(e + "H", k, 0x12)[0])
    if not shoff or not shnum:
        return hdr, []
    raw = []
    for i in range(shnum):
        b = shoff + i * shentsize
        name, = struct.unpack_from(e + "I", k, b + noff)
        if cls == 2:
            off, = struct.unpack_from(e + "Q", k, b + ooff)
            size, = struct.unpack_from(e + "Q", k, b + soff)
            addr, = struct.unpack_from(e + "Q", k, b + aoff)
        else:
            off, = struct.unpack_from(e + "I", k, b + ooff)
            size, = struct.unpack_from(e + "I", k, b + soff)
            addr, = struct.unpack_from(e + "I", k, b + aoff)
        raw.append((name, off, size, addr))
    stroff = raw[shstrndx][1] if shstrndx < len(raw) else 0
    out = []
    for name, off, size, addr in raw:
        n = k[stroff + name:k.index(b"\0", stroff + name)].decode(
            "ascii", "replace") if stroff else "?"
        out.append((n, off, size, addr))
    return hdr, out


def section_of(secs, off):
    for n, o, s, a in secs:
        if s and o <= off < o + s and n not in ("", ".bss"):
            return "%s (+0x%x, vaddr 0x%x)" % (n, off - o, a + off - o)
    return "-"


def context(k, off, span=96):
    a, b = max(0, off - span), min(len(k), off + len(NEEDLE) + span)
    return k[a:b].replace(b"\0", b"|").decode("ascii", "replace")


def find_all(b, n):
    i, r = b.find(n), []
    while i >= 0:
        r.append(i)
        i = b.find(n, i + 1)
    return r


def main():
    src, rpt = sys.argv[1], sys.argv[2]
    envp = sys.argv[3] if len(sys.argv) > 3 else None
    blob = open(src, "rb").read()
    L = []
    L.append("source: %s" % src)
    L.append("tar sha256: %s  size: %d" % (sha(blob), len(blob)))
    tf = tarfile.open(fileobj=io.BytesIO(blob))
    names = tf.getnames()
    L.append("members: %s" % ", ".join(names))
    kname = [n for n in names if n.endswith("/kernel")]
    rname = [n for n in names if n.endswith("/root")]
    if len(kname) != 1 or len(rname) != 1:
        L.append("ERROR: expected one */kernel and one */root")
        open(rpt, "w").write("\n".join(L) + "\n")
        return 1
    k = tf.extractfile(kname[0]).read()
    L.append("kernel: %s  size %d  sha256 %s" % (kname[0], len(k), sha(k)))
    hdr, secs = elf_sections(k)
    L.append("kernel header: %s, %d sections" % (hdr, len(secs)))
    hits = find_all(k, b"mmcblk0p")
    L.append("occurrences of 'mmcblk0p' in the kernel: %d" % len(hits))
    for h in hits:
        L.append("  @0x%x %s  ctx: %s" % (h, section_of(secs, h),
                                         context(k, h, 64)))
    roots = find_all(k, NEEDLE)
    L.append("occurrences of '%s': %d" % (NEEDLE.decode(), len(roots)))
    patched = None
    if len(roots) == 1:
        off = roots[0] + len(NEEDLE) - 1
        p = bytearray(k)
        assert p[off] == ord("2")
        p[off] = ord("3")
        patched = bytes(p)
        L.append("PATCH: kernel byte at offset %d (0x%x) '2' -> '3'" %
                 (off, off))
        L.append("PATCH: section %s" % section_of(secs, off))
        L.append("PATCH: original sha256 %s" % sha(k))
        L.append("PATCH: patched  sha256 %s" % sha(patched))
        L.append("PATCH: remaining 'mmcblk0p2' in patched kernel: %d" %
                 len(find_all(patched, b"mmcblk0p2")))
    else:
        L.append("NO SAFE ONE-BYTE PATCH (need exactly one occurrence)")
    for tag in (b"-root=", b"rootfstype=", b"console=ttyS0"):
        L.append("'%s' at %s" % (tag.decode(), ", ".join(
            "0x%x" % x for x in find_all(k, tag)) or "-"))

    r = tf.extractfile(rname[0]).read()
    L.append("root: %s  size %d  sha256 %s  magic %s" %
             (rname[0], len(r), sha(r), r[:2].hex()))
    rt = tarfile.open(fileobj=io.BytesIO(r), mode="r:gz")
    refs, dumps = [], []
    for m in rt:
        if not m.isfile() or m.size > 4 * 1024 * 1024:
            continue
        d = rt.extractfile(m).read()
        for pat in (b"mmcblk0p2", b"mmcblk0p1", b"mmcblk0p3",
                    b"PA220_ROOTDEV", b"PA220_BOOTDEV"):
            if pat in d:
                refs.append((m.name, pat.decode(), len(find_all(d, pat))))
        if (b"mmcblk0p" in d and len(d) <= 32768 and
                b"\0" not in d and m.name not in [x[0] for x in dumps]):
            dumps.append((m.name, d.decode("utf-8", "replace")))
    L.append("root files naming the eMMC partitions: %d" % len(refs))
    for n, pat, c in refs:
        L.append("  %s: %s x%d" % (n, pat, c))
    for n, text in dumps:
        L.append("")
        L.append("===== %s =====" % n)
        L.extend(text.rstrip("\n").split("\n"))
    open(rpt, "w").write("\n".join(L) + "\n")
    if envp and patched is not None:
        open(envp, "w").write(
            "PA220_K_MEMBER=%s\nPA220_K_SIZE=%d\nPA220_K_SHA=%s\n"
            "PA220_K_OFF=%d\nPA220_K_NEW_SHA=%s\n" %
            (kname[0], len(k), sha(k), off, sha(patched)))
    print("\n".join(L))
    return 0


if __name__ == "__main__":
    sys.exit(main())
