#!/usr/bin/env python3
"""Extend the SpringBoard BRK diagnostic to a ring buffer of recent crashes.

Original elish_record_user_breakpoint used cmpxchg state 0->1->2 = records ONLY
the very first brk. SpringBoard crashes 13 times; we need all of them.

New record (in zero cave): append {pc,lr,comment,pid} to a 4-slot ring in DATA.
New format (in zero cave): print count + each slot (compact, fits 112-byte buf).
Original function entries get `b` trampolines to the new code.

v2: fixes three bugs of v1 that broke boot:
  * v2f() now checks (v - vm) < fs; BSS addresses are not file-backed.
  * SCR moved to a file-backed, all-zero, unreferenced DATA page
    (0xfffffff007b7e000) instead of 0xac0000 (882 adrp refs, live BSS).
  * snprintf wrapper 0x7731cbc reads varargs from the caller's stack
    (AAPCS64 va_list layout), NOT from x3-x7; pass them on the stack.
  * save/restore all callee-saved regs we touch (x19-x24, x29, x30).
"""
import struct, sys
from keystone import *
import capstone

SRC, DST = sys.argv[1], sys.argv[2]
ks = Ks(KS_ARCH_ARM64, KS_MODE_LITTLE_ENDIAN)
md = capstone.Cs(capstone.CS_ARCH_ARM64, KS_MODE_LITTLE_ENDIAN)

k = bytearray(open(SRC, "rb").read())
orig_len = len(k)
ncmds = struct.unpack_from("<I", k, 16)[0]
off, segs = 32, []
for _ in range(ncmds):
    cmd, cs = struct.unpack_from("<II", k, off)
    if cmd == 0x19:
        vm, vs, fo, fs = struct.unpack_from("<QQQQ", k, off + 24)
        segs.append((vm, vs, fo, fs))
    off += cs

def v2f(v):
    for vm, vs, fo, fs in segs:
        if vm <= v < vm + vs and fs and (v - vm) < fs:
            return fo + (v - vm)
    raise SystemExit("va not file-backed: %x" % v)

def rd(va): return struct.unpack_from("<I", k, v2f(va))[0]
def wr(va, w): struct.pack_into("<I", k, v2f(va), w)
def wrb(va, b):
    fo = v2f(va); k[fo:fo+len(b)] = b

RECORD    = 0xfffffff0076f129c
FORMAT    = 0xfffffff0076f1350
CURPROC   = 0xfffffff0078429d0
BESTNAME  = 0xfffffff0076fcc18
GETPID    = 0xfffffff0076fb300
STRCMP    = 0xfffffff0073c3fe0
SNPRINTF  = 0xfffffff007731cbc
SBSTR     = 0xfffffff0070c7b3b

HOLE      = 0xfffffff007a3bcc4
HOLE_END  = 0xfffffff007a3c000
SCR       = 0xfffffff007b7e000
N         = 4
SLOT_SZ   = 24
SLOTS     = SCR + 0x10
FMT0      = SCR + 0x200
FMT1      = SCR + 0x220

for va in range(HOLE, HOLE_END, 4):
    if rd(va) != 0: raise SystemExit("hole not zero at %#x" % va)
for va in range(SCR, SCR + 0x400, 4):
    if rd(va) != 0: raise SystemExit("scratch not zero at %#x" % va)
# verify SCR page and neighbors are unreferenced by adrp (static sanity)
tgt = SCR & ~0xfff
refs = 0
for vm, vs, fo, fs in segs:
    if not fs: continue
    for f in range(fo, fo + fs - 4, 4):
        w = struct.unpack_from("<I", k, f)[0]
        if (w & 0x9f000000) == 0x90000000:
            imm = (((w >> 5) & 0x7ffff) << 2) | ((w >> 29) & 3)
            if imm & (1 << 20): imm -= (1 << 21)
            p = ((vm + (f - fo)) & ~0xfff) + (imm << 12)
            if p in (tgt - 0x1000, tgt, tgt + 0x1000): refs += 1
if refs: raise SystemExit("scratch page referenced %d times" % refs)

def page(x): return x & ~0xfff
def off(x): return x & 0xfff

CTX = {
  "CURPROC": "0x%x" % CURPROC, "BESTNAME": "0x%x" % BESTNAME,
  "GETPID": "0x%x" % GETPID, "STRCMP": "0x%x" % STRCMP,
  "SNPRINTF": "0x%x" % SNPRINTF,
  "SB_PAGE": "0x%x" % page(SBSTR), "SB_OFF": "#0x%x" % off(SBSTR),
  "SCR_PAGE": "0x%x" % page(SCR), "SCR_OFF": "#0x%x" % off(SCR),
  "SLOTS_PAGE": "0x%x" % page(SLOTS), "SLOTS_OFF": "#0x%x" % off(SLOTS),
  "FMT0_PAGE": "0x%x" % page(FMT0), "FMT0_OFF": "#0x%x" % off(FMT0),
  "FMT1_PAGE": "0x%x" % page(FMT1), "FMT1_OFF": "#0x%x" % off(FMT1),
  "NMASK": "#%d" % (N-1),
  "CN": "#%d" % N,
}

rec_asm = """
    sub     sp, sp, #0x50
    stp     x29, x30, [sp, #0x40]
    stp     x20, x19, [sp, #0x30]
    stp     x22, x21, [sp, #0x20]
    stp     x24, x23, [sp, #0x10]
    add     x29, sp, #0x40
    mov     x19, x0
    mov     x20, x1
    mov     x21, x2
    mov     x22, x3
    bl      CURPROC
    cbz     x0, done
    mov     x23, x0
    bl      BESTNAME
    mov     x1, x0
    adrp    x0, SB_PAGE
    add     x0, x0, SB_OFF
    bl      STRCMP
    cbnz    w0, done
    mov     x0, x23
    bl      GETPID
    mov     w23, w0
    adrp    x8, SCR_PAGE
    add     x8, x8, SCR_OFF
    ldr     w9, [x8]
    add     w11, w9, #1
    str     w11, [x8]
    and     w10, w9, NMASK
    adrp    x12, SLOTS_PAGE
    add     x12, x12, SLOTS_OFF
    mov     w13, #24
    mul     w14, w10, w13
    add     x12, x12, x14
    str     x19, [x12]
    str     x20, [x12, #8]
    str     w21, [x12, #16]
    str     w23, [x12, #20]
done:
    ldp     x24, x23, [sp, #0x10]
    ldp     x22, x21, [sp, #0x20]
    ldp     x20, x19, [sp, #0x30]
    ldp     x29, x30, [sp, #0x40]
    add     sp, sp, #0x50
    ret
"""

# The snprintf wrapper 0x7731cbc derives its va_list from the caller's sp:
# varargs occupy 8-byte slots starting at [sp].  Keep stack frame >= 0x80 so
# [sp..sp+0x20] is free for varargs and does not overlap saved registers.
fmt_asm = """
    sub     sp, sp, #0x80
    stp     x29, x30, [sp, #0x70]
    stp     x20, x19, [sp, #0x60]
    stp     x22, x21, [sp, #0x50]
    stp     x24, x23, [sp, #0x40]
    add     x29, sp, #0x70
    mov     x19, x0
    mov     x20, x1
    adrp    x8, SCR_PAGE
    add     x8, x8, SCR_OFF
    ldr     w9, [x8]
    cbz     w9, fdone
    mov     w21, w9
    str     x9, [sp]
    adrp    x2, FMT0_PAGE
    add     x2, x2, FMT0_OFF
    mov     w1, w20
    mov     x0, x19
    bl      SNPRINTF
    cmp     w21, CN
    b.le    floop
    mov     w21, CN
floop:
    cbz     w21, fdone
    adrp    x22, SLOTS_PAGE
    add     x22, x22, SLOTS_OFF
    mov     w23, #0
loop:
    cmp     w23, w21
    b.ge    fdone
    mov     w8, #24
    mul     w9, w23, w8
    add     x24, x22, x9
    ldr     x3, [x24]
    ldr     w5, [x24, #16]
    ldr     w6, [x24, #20]
    mov     x0, x19
    mov     x7, #0
strlen:
    ldrb    w8, [x0, x7]
    cbz     w8, strend
    add     x7, x7, #1
    cmp     x7, x20
    b.lt    strlen
strend:
    add     x0, x19, x7
    sub     x1, x20, x7
    adrp    x2, FMT1_PAGE
    add     x2, x2, FMT1_OFF
    str     x23, [sp]
    str     x3, [sp, #8]
    str     x5, [sp, #16]
    str     x6, [sp, #24]
    bl      SNPRINTF
    add     w23, w23, #1
    b       loop
fdone:
    ldp     x24, x23, [sp, #0x40]
    ldp     x22, x21, [sp, #0x50]
    ldp     x20, x19, [sp, #0x60]
    ldp     x29, x30, [sp, #0x70]
    add     sp, sp, #0x80
    ret
"""

def sub(tpl):
    s = tpl
    for key, val in CTX.items():
        s = s.replace(key, val)
    return s

def assemble(tpl, addr):
    enc, _ = ks.asm(sub(tpl), addr)
    if not enc: raise SystemExit("asm failed @%x" % addr)
    return bytes(enc)

rec = assemble(rec_asm, HOLE)
fmt_addr = HOLE + len(rec)
fmt = assemble(fmt_asm, fmt_addr)
print("record %d bytes @%#x ; format %d bytes @%#x" % (len(rec), HOLE, len(fmt), fmt_addr))
if fmt_addr + len(fmt) > HOLE_END: raise SystemExit("code doesn't fit")

wrb(HOLE, rec); wrb(fmt_addr, fmt)
# CRITICAL: use fixed-length wrb(), never k[a:a+n] = bytes with len != n,
# which would insert bytes and shift every following segment file offset.
s0 = b"BRKn %u\n\x00"
s1 = b"B%u %llx %x %u\n\x00"
assert len(s0) <= 0x20 and len(s1) <= 0x20
wrb(FMT0, s0)
wrb(FMT1, s1)
assert len(k) == orig_len, "kernel size changed by %d bytes!" % (len(k) - orig_len)

def branch(src, dst):
    d = (dst - src) // 4
    assert 0 <= d < (1<<26)
    wr(src, 0x14000000 | d)
branch(RECORD, HOLE)
branch(FORMAT, fmt_addr)

open(DST, "wb").write(bytes(k))
print("wrote", DST)
