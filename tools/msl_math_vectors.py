#!/usr/bin/env python3
"""Test values for the port's MSL maths (pc/sdk/msl/math.cpp), from the original's own machine code.

Runs the GameCube executable's sin, cos, tan, atan, atan2, acos, asin, pow, fmod and floor on chosen and random
arguments in a small Gekko interpreter (integer and double-precision instructions, fused multiply-adds rounded
once), and writes the results to pc/sdk/tests/msl_math_vectors.inc for the msl.* tests.

The executable is the decomp's reference.dol (python3 tools/baseline.py in the decomp writes it to
build/baseline/, with symbols.txt next to it): the user's own disc's main.dol, which the decomp checks byte for
byte. The interpreter has no frsqrte table (the Gekko's isn't published); it uses pcFrsqrte's stand-in, 1/sqrt
rounded twice, as the port does, so the values check everything but the estimate itself.

Usage: tools/msl_math_vectors.py [--baseline DIR] [--count N] [--seed S] [--out FILE]
"""
import argparse
import math
import random
import re
import struct
import sys
from fractions import Fraction
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]

# ---- the interpreter
MASK = 0xFFFFFFFF


def d2b(x):
    return struct.unpack(">Q", struct.pack(">d", x))[0]


def b2d(b):
    return struct.unpack(">d", struct.pack(">Q", b & 0xFFFFFFFFFFFFFFFF))[0]


def s32(x):
    x &= MASK
    return x - (1 << 32) if x & 0x80000000 else x


def rotl(x, n):
    n &= 31
    return ((x << n) | (x >> (32 - n))) & MASK if n else x


def mask(mb, me):
    m = 0
    if mb <= me:
        for i in range(mb, me + 1):
            m |= 1 << (31 - i)
    else:
        for i in list(range(mb, 32)) + list(range(0, me + 1)):
            m |= 1 << (31 - i)
    return m


QNAN = b2d(0x7FF8000000000000)


def fma(a, b, c, negprod=False):
    """round(a*b + c), one rounding, round-to-nearest-even. negprod: -(a*b) + c."""
    if math.isnan(a) or math.isnan(b) or math.isnan(c):
        for v in (a, c, b):  # PowerPC propagates frA, then frB (c), then frC
            if math.isnan(v):
                return b2d(d2b(v) | 0x0008000000000000)
    p_inf = math.isinf(a) or math.isinf(b)
    if p_inf:
        if a == 0 or b == 0:
            return QNAN
        ps = (math.copysign(1, a) * math.copysign(1, b)) * (-1 if negprod else 1)
        if math.isinf(c) and math.copysign(1, c) != ps:
            return QNAN
        return math.copysign(math.inf, ps)
    if math.isinf(c):
        return c
    pa = Fraction(a) * Fraction(b)
    if negprod:
        pa = -pa
    ex = pa + Fraction(c)
    if ex == 0:
        psign = math.copysign(1, a) * math.copysign(1, b) * (-1 if negprod else 1)
        if pa == 0 and c == 0:
            if psign < 0 and math.copysign(1, c) < 0:
                return -0.0
            return 0.0
        return 0.0
    try:
        return float(ex)
    except OverflowError:
        return math.copysign(math.inf, ex)


def fdiv(a, b):
    if math.isnan(a) or math.isnan(b):
        return b2d(d2b(a if math.isnan(a) else b) | 0x0008000000000000)
    if b == 0:
        if a == 0:
            return QNAN
        return math.copysign(math.inf, math.copysign(1, a) * math.copysign(1, b))
    if math.isinf(a) and math.isinf(b):
        return QNAN
    try:
        return a / b
    except OverflowError:
        return math.copysign(math.inf, math.copysign(1, a) * math.copysign(1, b))


def fmul(a, b):
    if math.isnan(a) or math.isnan(b):
        return b2d(d2b(a if math.isnan(a) else b) | 0x0008000000000000)
    if (math.isinf(a) and b == 0) or (math.isinf(b) and a == 0):
        return QNAN
    r = a * b
    return r


def fadd(a, b):
    if math.isnan(a) or math.isnan(b):
        return b2d(d2b(a if math.isnan(a) else b) | 0x0008000000000000)
    if math.isinf(a) and math.isinf(b) and a != b:
        return QNAN
    return a + b


def fsub(a, b):
    if math.isnan(a) or math.isnan(b):
        return b2d(d2b(a if math.isnan(a) else b) | 0x0008000000000000)
    return fadd(a, -b)


def frsqrte_port(b):
    """The port's stand-in (pcFrsqrte): 1/sqrt(b), each step rounded."""
    if math.isnan(b):
        return b2d(d2b(b) | 0x0008000000000000)
    if b == 0:
        return math.copysign(math.inf, b)
    if b < 0:
        return QNAN
    return fdiv(1.0, math.sqrt(b))


class Mem:
    BASE = 0x80000000
    SIZE = 0x01800000

    def __init__(self):
        self.b = bytearray(self.SIZE)
        self.ps1 = {}

    def off(self, a, n):
        o = (a & MASK) - self.BASE
        if not (0 <= o and o + n <= self.SIZE):
            raise RuntimeError(f"bad address {a:#x}")
        return o

    def r32(self, a):
        o = self.off(a, 4)
        return int.from_bytes(self.b[o:o + 4], "big")

    def w32(self, a, v):
        o = self.off(a, 4)
        self.b[o:o + 4] = (v & MASK).to_bytes(4, "big")

    def r64(self, a):
        o = self.off(a, 8)
        return int.from_bytes(self.b[o:o + 8], "big")

    def w64(self, a, v):
        o = self.off(a, 8)
        self.b[o:o + 8] = (v & 0xFFFFFFFFFFFFFFFF).to_bytes(8, "big")


def load_dol(path, mem):
    d = open(path, "rb").read()
    h = struct.unpack(">64I", d[:0x100])
    offs, addrs, sizes = h[0:18], h[18:36], h[36:54]
    for o, a, s in zip(offs, addrs, sizes):
        if s:
            mo = a - Mem.BASE
            mem.b[mo:mo + s] = d[o:o + s]


class CPU:
    STOP = 0x817F0000

    def __init__(self, mem, r2, r13, frsqrte=None):
        self.m = mem
        self.r = [0] * 32
        self.f = [0.0] * 32
        self.cr = [0] * 8  # 4-bit fields: lt gt eq so = 8 4 2 1
        self.ctr = 0
        self.lr = 0
        self.ca = 0
        self.r2, self.r13 = r2, r13
        self.frsqrte = frsqrte or frsqrte_port
        self.count = 0

    def setcr(self, field, v, signed=True):
        if v < 0:
            c = 8
        elif v > 0:
            c = 4
        else:
            c = 2
        self.cr[field] = c

    def crbit(self, bi):
        return (self.cr[bi >> 2] >> (3 - (bi & 3))) & 1

    def setcrbit(self, bi, val):
        f, b = bi >> 2, 3 - (bi & 3)
        if val:
            self.cr[f] |= 1 << b
        else:
            self.cr[f] &= ~(1 << b)

    def fcmp(self, field, a, b):
        if math.isnan(a) or math.isnan(b):
            self.cr[field] = 1
        elif a < b:
            self.cr[field] = 8
        elif a > b:
            self.cr[field] = 4
        else:
            self.cr[field] = 2

    def call(self, pc, fargs=(), iargs=(), maxsteps=2_000_000):
        self.r = [0] * 32
        self.r[1] = 0x81700000
        self.r[2] = self.r2
        self.r[13] = self.r13
        for i, v in enumerate(iargs):
            self.r[3 + i] = v & MASK
        for i, v in enumerate(fargs):
            self.f[1 + i] = v
        self.lr = self.STOP
        steps = 0
        while pc != self.STOP:
            pc = self.step(pc)
            steps += 1
            if steps > maxsteps:
                raise RuntimeError("runaway")
        self.count += steps
        return self.f[1], self.r[3]

    def ea(self, ra, d):
        return ((self.r[ra] if ra else 0) + d) & MASK

    def step(self, pc):
        ins = self.m.r32(pc)
        op = ins >> 26
        rD = (ins >> 21) & 31
        rA = (ins >> 16) & 31
        rB = (ins >> 11) & 31
        rC = (ins >> 6) & 31
        simm = ins & 0xFFFF
        if simm & 0x8000:
            simm -= 0x10000
        uimm = ins & 0xFFFF
        r = self.r
        f = self.f
        npc = pc + 4
        if op == 14:  # addi
            r[rD] = ((r[rA] if rA else 0) + simm) & MASK
        elif op == 15:  # addis
            r[rD] = ((r[rA] if rA else 0) + (simm << 16)) & MASK
        elif op == 7:  # mulli
            r[rD] = (s32(r[rA]) * simm) & MASK
        elif op == 8:  # subfic
            res = simm - s32(r[rA])
            self.ca = 1 if (simm & MASK) + ((~r[rA]) & MASK) + 1 > MASK else 0
            r[rD] = res & MASK
        elif op == 12 or op == 13:  # addic
            s = r[rA] + (simm & MASK)
            self.ca = 1 if s > MASK else 0
            r[rD] = s & MASK
            if op == 13:
                self.setcr(0, s32(r[rD]))
        elif op == 11:  # cmpi
            self.setcr(rD >> 2, s32(r[rA]) - simm)
        elif op == 10:  # cmpli
            self.setcr(rD >> 2, r[rA] - uimm)
        elif op == 24:
            r[rA] = r[rD] | uimm
        elif op == 25:
            r[rA] = r[rD] | (uimm << 16)
        elif op == 26:
            r[rA] = r[rD] ^ uimm
        elif op == 27:
            r[rA] = r[rD] ^ (uimm << 16)
        elif op == 28:
            r[rA] = r[rD] & uimm
            self.setcr(0, s32(r[rA]))
        elif op == 29:
            r[rA] = r[rD] & (uimm << 16)
            self.setcr(0, s32(r[rA]))
        elif op == 21 or op == 20 or op == 23:  # rlwinm / rlwimi / rlwnm
            sh = rB if op != 23 else r[rB] & 31
            mb, me = (ins >> 6) & 31, (ins >> 1) & 31
            m = mask(mb, me)
            v = rotl(r[rD], sh)
            if op == 20:
                r[rA] = (v & m) | (r[rA] & ~m & MASK)
            else:
                r[rA] = v & m
            if ins & 1:
                self.setcr(0, s32(r[rA]))
        elif op == 18:  # b
            li = ins & 0x03FFFFFC
            if li & 0x02000000:
                li -= 0x04000000
            tgt = (li if ins & 2 else pc + li) & MASK
            if ins & 1:
                self.lr = pc + 4
            npc = tgt
        elif op == 16:  # bc
            bo, bi = rD, rA
            bd = ins & 0xFFFC
            if bd & 0x8000:
                bd -= 0x10000
            if not bo & 4:
                self.ctr = (self.ctr - 1) & MASK
            ctr_ok = bool(bo & 4) or ((self.ctr != 0) ^ bool(bo & 2))
            cond_ok = bool(bo & 16) or (self.crbit(bi) == ((bo >> 3) & 1))
            if ins & 1:
                self.lr = pc + 4
            if ctr_ok and cond_ok:
                npc = (bd if ins & 2 else pc + bd) & MASK
        elif op == 19:
            xo = (ins >> 1) & 0x3FF
            if xo == 16:  # bclr
                bo, bi = rD, rA
                if not bo & 4:
                    self.ctr = (self.ctr - 1) & MASK
                ctr_ok = bool(bo & 4) or ((self.ctr != 0) ^ bool(bo & 2))
                cond_ok = bool(bo & 16) or (self.crbit(bi) == ((bo >> 3) & 1))
                tgt = self.lr
                if ins & 1:
                    self.lr = pc + 4
                if ctr_ok and cond_ok:
                    npc = tgt & ~3
            elif xo == 528:  # bcctr
                bo, bi = rD, rA
                cond_ok = bool(bo & 16) or (self.crbit(bi) == ((bo >> 3) & 1))
                if ins & 1:
                    self.lr = pc + 4
                if cond_ok:
                    npc = self.ctr & ~3
            elif xo == 449:  # cror
                self.setcrbit(rD, self.crbit(rA) | self.crbit(rB))
            elif xo == 193:  # crxor
                self.setcrbit(rD, self.crbit(rA) ^ self.crbit(rB))
            elif xo == 150:  # isync
                pass
            else:
                raise NotImplementedError(f"{pc:#x}: op19 xo {xo}")
        elif op == 31:
            xo = (ins >> 1) & 0x3FF
            xo9 = (ins >> 1) & 0x1FF
            rc = ins & 1
            res = None
            if xo == 0:
                self.setcr(rD >> 2, s32(r[rA]) - s32(r[rB]))
            elif xo == 32:
                self.setcr(rD >> 2, r[rA] - r[rB])
            elif xo9 == 266:
                res = r[rA] + r[rB]
            elif xo9 == 40:
                res = r[rB] - r[rA]
            elif xo9 == 8:  # subfc
                self.ca = 1 if r[rB] >= r[rA] else 0
                res = r[rB] - r[rA]
            elif xo9 == 10:  # addc
                s = r[rA] + r[rB]
                self.ca = 1 if s > MASK else 0
                res = s
            elif xo9 == 138:  # adde
                s = r[rA] + r[rB] + self.ca
                self.ca = 1 if s > MASK else 0
                res = s
            elif xo9 == 136:  # subfe
                s = ((~r[rA]) & MASK) + r[rB] + self.ca
                self.ca = 1 if s > MASK else 0
                res = s
            elif xo9 == 202:  # addze
                s = r[rA] + self.ca
                self.ca = 1 if s > MASK else 0
                res = s
            elif xo9 == 200:  # subfze
                s = ((~r[rA]) & MASK) + self.ca
                self.ca = 1 if s > MASK else 0
                res = s
            elif xo9 == 104:
                res = -s32(r[rA])
            elif xo9 == 235:
                res = s32(r[rA]) * s32(r[rB])
            elif xo9 == 75:  # mulhw
                res = (s32(r[rA]) * s32(r[rB])) >> 32
            elif xo9 == 11:  # mulhwu
                res = (r[rA] * r[rB]) >> 32
            elif xo9 == 491:
                a, b = s32(r[rA]), s32(r[rB])
                q = abs(a) // abs(b) if b else 0
                res = q if (a < 0) == (b < 0) else -q
            elif xo9 == 459:
                res = r[rA] // r[rB] if r[rB] else 0
            else:
                # X-form, result to rA from rS=rD
                s = r[rD]
                if xo == 28:
                    r[rA] = s & r[rB]
                elif xo == 60:
                    r[rA] = s & ~r[rB] & MASK
                elif xo == 444:
                    r[rA] = s | r[rB]
                elif xo == 316:
                    r[rA] = s ^ r[rB]
                elif xo == 124:
                    r[rA] = ~(s | r[rB]) & MASK
                elif xo == 24:
                    n = r[rB] & 63
                    r[rA] = (s << n) & MASK if n < 32 else 0
                elif xo == 536:
                    n = r[rB] & 63
                    r[rA] = s >> n if n < 32 else 0
                elif xo == 792:
                    n = r[rB] & 63
                    v = s32(s)
                    if n < 32:
                        out = v >> n
                        lost = v & ((1 << n) - 1)
                    else:
                        out = -1 if v < 0 else 0
                        lost = v & MASK
                    self.ca = 1 if (v < 0 and lost) else 0
                    r[rA] = out & MASK
                elif xo == 824:
                    n = rB
                    v = s32(s)
                    out = v >> n
                    self.ca = 1 if (v < 0 and (v & ((1 << n) - 1))) else 0
                    r[rA] = out & MASK
                elif xo == 26:
                    r[rA] = 32 - s.bit_length()
                elif xo == 954:
                    r[rA] = ((s & 0xFF) ^ 0x80) - 0x80 & MASK
                elif xo == 922:
                    r[rA] = ((s & 0xFFFF) ^ 0x8000) - 0x8000 & MASK
                elif xo == 23:
                    r[rD] = self.m.r32(self.ea(rA, r[rB]))
                    rc = 0
                elif xo == 151:
                    self.m.w32(self.ea(rA, r[rB]), r[rD])
                    rc = 0
                elif xo == 599:
                    f[rD] = b2d(self.m.r64(self.ea(rA, r[rB])))
                    rc = 0
                elif xo == 727:
                    self.m.w64(self.ea(rA, r[rB]), d2b(f[rD]))
                    rc = 0
                elif xo == 535:
                    f[rD] = struct.unpack(">f", self.m.r32(self.ea(rA, r[rB])).to_bytes(4, "big"))[0]
                    rc = 0
                elif xo == 339:  # mfspr
                    spr = ((ins >> 16) & 31) | (((ins >> 11) & 31) << 5)
                    r[rD] = {8: self.lr, 9: self.ctr}[spr]
                    rc = 0
                elif xo == 467:  # mtspr
                    spr = ((ins >> 16) & 31) | (((ins >> 11) & 31) << 5)
                    if spr == 8:
                        self.lr = r[rD]
                    elif spr == 9:
                        self.ctr = r[rD]
                    else:
                        raise NotImplementedError(f"mtspr {spr}")
                    rc = 0
                else:
                    raise NotImplementedError(f"{pc:#x}: op31 xo {xo}")
                if rc:
                    self.setcr(0, s32(r[rA]))
                return npc
            if res is not None:
                r[rD] = res & MASK
                if rc:
                    self.setcr(0, s32(r[rD]))
        elif op == 32:
            r[rD] = self.m.r32(self.ea(rA, simm))
        elif op == 33:
            a = self.ea(rA, simm)
            r[rD] = self.m.r32(a)
            r[rA] = a
        elif op == 34:
            o = self.m.off(self.ea(rA, simm), 1)
            r[rD] = self.m.b[o]
        elif op == 40:
            o = self.m.off(self.ea(rA, simm), 2)
            r[rD] = int.from_bytes(self.m.b[o:o + 2], "big")
        elif op == 36:
            self.m.w32(self.ea(rA, simm), r[rD])
        elif op == 37:
            a = self.ea(rA, simm)
            self.m.w32(a, r[rD])
            r[rA] = a
        elif op == 38:
            o = self.m.off(self.ea(rA, simm), 1)
            self.m.b[o] = r[rD] & 0xFF
        elif op == 46:  # lmw
            a = self.ea(rA, simm)
            for i in range(rD, 32):
                r[i] = self.m.r32(a)
                a += 4
        elif op == 47:  # stmw
            a = self.ea(rA, simm)
            for i in range(rD, 32):
                self.m.w32(a, r[i])
                a += 4
        elif op == 48 or op == 49:
            a = self.ea(rA, simm)
            f[rD] = struct.unpack(">f", self.m.r32(a).to_bytes(4, "big"))[0]
            if op == 49:
                r[rA] = a
        elif op == 50 or op == 51:
            a = self.ea(rA, simm)
            f[rD] = b2d(self.m.r64(a))
            if op == 51:
                r[rA] = a
        elif op == 52:
            self.m.w32(self.ea(rA, simm), int.from_bytes(struct.pack(">f", f[rD]), "big"))
        elif op == 54 or op == 55:
            a = self.ea(rA, simm)
            self.m.w64(a, d2b(f[rD]))
            if op == 55:
                r[rA] = a
        elif op == 56:  # psq_l (register save area only: restores the saved double)
            d12 = ins & 0xFFF
            if d12 & 0x800:
                d12 -= 0x1000
            a = self.ea(rA, d12)
            f[rD] = self.m.ps1.get(a, 0.0)
        elif op == 60:  # psq_st
            d12 = ins & 0xFFF
            if d12 & 0x800:
                d12 -= 0x1000
            a = self.ea(rA, d12)
            self.m.ps1[a] = f[rD]
        elif op == 63:
            xo5 = (ins >> 1) & 31
            xo = (ins >> 1) & 0x3FF
            a, b, c = f[rA], f[rB], f[rC]
            if xo5 == 18:
                f[rD] = fdiv(a, b)
            elif xo5 == 20:
                f[rD] = fsub(a, b)
            elif xo5 == 21:
                f[rD] = fadd(a, b)
            elif xo5 == 25:
                f[rD] = fmul(a, c)
            elif xo5 == 29:
                f[rD] = fma(a, c, b)
            elif xo5 == 28:
                f[rD] = fma(a, c, -b)
            elif xo5 == 31:
                f[rD] = -fma(a, c, b)
            elif xo5 == 30:
                f[rD] = -fma(a, c, -b)
            elif xo5 == 26:
                f[rD] = self.frsqrte(b)
            elif xo5 == 23:  # fsel
                f[rD] = c if (a >= 0.0) else b
            elif xo == 0 or xo == 32:
                self.fcmp(rD >> 2, a, b)
            elif xo == 12:
                f[rD] = struct.unpack(">f", struct.pack(">f", b))[0] if not math.isinf(b) else b
            elif xo == 15 or xo == 14:
                if math.isnan(b):
                    v = 0x80000000
                elif b >= 2147483648.0:
                    v = 0x7FFFFFFF
                elif b < -2147483648.0:
                    v = 0x80000000
                else:
                    v = int(b) & MASK if xo == 15 else int(round(b)) & MASK
                f[rD] = b2d(0xFFF8000000000000 | v)
            elif xo == 40:
                f[rD] = b2d(d2b(b) ^ 0x8000000000000000)
            elif xo == 72:
                f[rD] = b
            elif xo == 264:
                f[rD] = b2d(d2b(b) & 0x7FFFFFFFFFFFFFFF)
            elif xo == 136:
                f[rD] = b2d(d2b(b) | 0x8000000000000000)
            else:
                raise NotImplementedError(f"{pc:#x}: op63 xo {xo}")
            if ins & 1:
                raise NotImplementedError("fp record form")
        else:
            raise NotImplementedError(f"{pc:#x}: op {op} ins {ins:08x}")
        return npc


# ---- the values
SDA2_BASE = 0x80357520  # r2 and r13, as __init_registers sets them
SDA_BASE = 0x80355960
FUNCTIONS = ["sin", "cos", "tan", "atan", "atan2", "acos", "asin", "pow", "fmod", "floor"]
TWO_ARGS = {"atan2", "pow", "fmod"}
SPECIALS = [0.0, -0.0, 1.0, -1.0, 0.5, -0.5, 2.0, math.inf, -math.inf, math.pi, math.pi / 2, math.pi / 4, 1e-300,
            5e-324, 1e300, 3.0, 0.785398, 2.356194, 1e22, 1.0000001]


def f32(x):
    return struct.unpack("f", struct.pack("f", x))[0]


def arguments(name, rng, count):
    def num(lo, hi):  # half floats widened, as the game passes them, half doubles
        x = rng.uniform(lo, hi)
        return f32(x) if rng.random() < 0.5 else x

    def anybits():
        while True:
            x = b2d(rng.getrandbits(64))
            if not math.isnan(x):
                return x

    def near_n_pi_2():  # the hard cases for argument reduction
        x = rng.randint(1, 2000000) * math.pi / 2
        for _ in range(rng.randint(0, 3)):
            x = math.nextafter(x, math.inf if rng.random() < 0.5 else -math.inf)
        return x * rng.choice([1, -1])

    gens = {
        "sin": lambda: (rng.choice([num(-7, 7), num(-100, 100), num(-1e6, 1e6), anybits(), near_n_pi_2()]),),
        "atan": lambda: (rng.choice([num(-3, 3), num(-100, 100), anybits()]),),
        "atan2": lambda: (rng.choice([num(-3, 3), anybits(), num(-1000, 1000)]),
                          rng.choice([num(-3, 3), anybits(), num(-1000, 1000)])),
        "acos": lambda: (rng.choice([num(-1, 1), num(-1.01, 1.01), num(-0.5, 0.5)]),),
        "pow": lambda: rng.choice([(num(0, 10), num(-10, 10)), (num(0, 1), num(0, 100)),
                                   (num(-10, 0), float(rng.randint(-20, 20))), (anybits(), anybits()),
                                   (f32(3.1415927), float(rng.randint(1, 15))),
                                   (1 + rng.uniform(-1e-6, 1e-6), rng.choice([1, -1]) * rng.uniform(2**31, 2**40)),
                                   (rng.uniform(1e-3, 1e-1), rng.uniform(150, 330))]),
        "fmod": lambda: (rng.choice([num(-100, 100), anybits()]), rng.choice([num(-10, 10), anybits()])),
        "floor": lambda: (rng.choice([num(-100, 100), anybits(), num(-1, 1)]),),
    }
    gens["cos"] = gens["tan"] = gens["sin"]
    gens["asin"] = gens["acos"]
    if name in TWO_ARGS:
        cases = [(a, b) for a in SPECIALS for b in SPECIALS[:10]]
    else:
        cases = [(a,) for a in SPECIALS]
    return cases + [gens[name]() for _ in range(count)]


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--baseline", type=Path, default=ROOT.parent / "moh-frontline/build/baseline",
                    help="the decomp's build/baseline (reference.dol and symbols.txt)")
    ap.add_argument("--count", type=int, default=100, help="random arguments per function")
    ap.add_argument("--seed", type=int, default=1)
    ap.add_argument("--out", type=Path, default=ROOT / "pc/sdk/tests/msl_math_vectors.inc")
    args = ap.parse_args()

    symbols = {}
    for line in open(args.baseline / "symbols.txt"):
        m = re.match(r"(\S+) = \.\w+:0x([0-9A-F]+);", line)
        if m:
            symbols[m.group(1)] = int(m.group(2), 16)
    mem = Mem()
    load_dol(args.baseline / "reference.dol", mem)
    cpu = CPU(mem, SDA2_BASE, SDA_BASE)
    rng = random.Random(args.seed)
    lines = ["// Generated by tools/msl_math_vectors.py from the original's machine code. Do not edit.",
             "// {function, x, y (0 for one argument), the original's result}"]
    for name in FUNCTIONS:
        for a in arguments(name, rng, args.count):
            result = cpu.call(symbols[name], fargs=a)[0]
            y = "0x%016x" % d2b(a[1]) if len(a) > 1 else "0"
            lines.append("{%s,0x%016x,%s,0x%016x}," % (name.upper(), d2b(a[0]), y, d2b(result)))
    args.out.write_text("\n".join(lines) + "\n")
    print(f"{len(lines) - 2} values in {args.out}")


if __name__ == "__main__":
    main()
