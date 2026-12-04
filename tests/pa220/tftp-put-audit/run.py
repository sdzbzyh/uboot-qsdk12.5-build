#!/usr/bin/env python3
"""Characterize pinned upstream TFTP PUT load_block without network or RAM reads.

Usage: python3 tests/pa220/tftp-put-audit/run.py /path/to/pinned/u-boot/net/tftp.c
This is a focused defect reproducer, NOT a protocol simulation or a fix.
"""
import hashlib
import os
from pathlib import Path
import subprocess
import sys
import tempfile

EXPECTED = 'ec6971ac97b1425dbe0c354895fa4a33289c0fef0beea39850a27b38b11fb4c7'
if len(sys.argv) != 2:
    raise SystemExit(__doc__)
raw = Path(sys.argv[1]).read_bytes()
if hashlib.sha256(raw).hexdigest() != EXPECTED:
    raise SystemExit('source SHA-256 mismatch; supply the exact pinned upstream tftp.c')
source = raw.decode('utf-8')
start = source.index('static int load_block(unsigned block, uchar *dst, unsigned len)')
end = source.index('\n#endif', start)
function = source[start:end]
if 'memcpy(dst, (void *)(save_addr + offset), tosend)' not in function:
    raise SystemExit('unexpected source layout')

harness = r'''
#include <stdint.h>
#include <stdio.h>
/* OCTEON N32 uses 32-bit unsigned long; model its arithmetic explicitly.
 * We never dereference the simulated target address on the host. */
typedef uint32_t ulong;
typedef unsigned char uchar;
static ulong TftpBlockWrapOffset, NetBootFileXferSize, save_addr;
static uintptr_t copied_from;
static unsigned copied_len, calls;
static void *fake_copy(void *dst, const void *src, unsigned n)
{
    copied_from = (uintptr_t)src;
    copied_len = n;
    calls++;
    return dst;
}
#define memcpy fake_copy
#define debug(...) ((void)0)
#define min(a,b) ((a) < (b) ? (a) : (b))
''' + function + r'''
static unsigned checks;
#define CHECK(x) do { checks++; if (!(x)) { \
    fprintf(stderr, "check failed at line %d: %s\n", __LINE__, #x); return 1; \
} } while (0)
int main(void)
{
    uchar dummy[1];
    int n;
    save_addr = 0x20000000U;
    NetBootFileXferSize = 600;
    TftpBlockWrapOffset = 0;
    n = load_block(1, dummy, 512);
    CHECK(n == 512 && calls == 1 && copied_from == 0x20000000U && copied_len == 512);
    n = load_block(2, dummy, 512);
    CHECK(n == 88 && calls == 2 && copied_from == 0x20000200U && copied_len == 88);
    /* Characterization of a bad input: offset 1024 > declared size 600.
     * Unsigned subtraction wraps and the function requests a full copy. */
    n = load_block(3, dummy, 512);
    CHECK(n == 512 && calls == 3 && copied_from == 0x20000400U && copied_len == 512);
    /* Block number zero without the matching wrap offset reads before base. */
    n = load_block(0, dummy, 512);
    CHECK(n == 512 && calls == 4 && copied_from == 0x1ffffe00U && copied_len == 512);
    /* Correct wrap offset maps block zero to the previous wrap's last block. */
    TftpBlockWrapOffset = 512U * 65536U;
    NetBootFileXferSize = TftpBlockWrapOffset;
    n = load_block(0, dummy, 512);
    CHECK(n == 512 && calls == 5 && copied_from == 0x21fffe00U && copied_len == 512);
    /* A valid terminal zero-byte block issues no source read in this fixture. */
    TftpBlockWrapOffset = 0;
    NetBootFileXferSize = 512;
    n = load_block(2, dummy, 512);
    CHECK(n == 0 && calls == 6 && copied_from == 0x20000200U && copied_len == 0);
    printf("pinned PUT load_block characterization: %u checks / 0 failures; unsafe inputs reproduced\n", checks);
    return 0;
}
'''
with tempfile.TemporaryDirectory(prefix='pa220-put-audit-') as directory:
    path = Path(directory)
    (path / 'test.c').write_text(harness)
    for flags in ([], ['-fsanitize=address,undefined', '-fno-omit-frame-pointer']):
        exe = path / ('test-sanitized' if flags else 'test')
        cmd = [os.environ.get('CC', 'cc'), '-std=c99', '-Wall', '-Wextra',
               '-Werror', '-Wno-int-to-pointer-cast'] + flags
        subprocess.run(cmd + [str(path / 'test.c'), '-o', str(exe)], check=True)
        subprocess.run([str(exe)], check=True)
