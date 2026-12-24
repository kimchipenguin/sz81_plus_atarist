#!/usr/bin/env python3
"""gen_z80asm.py - writes z80asm.S, the 68k assembler Z80 core + ZX81 loop.

    python3 atari/gen_z80asm.py > z80asm.S

Makefile.atari does this into the object folder. The core does what z80.c's
zx81_loop() and xz80's z80_op() do, bit for bit (flags, undocumented bits,
timings, R, the ULA's sync and display), for the 68000 and the 68020-68060.
The loop, the display bursts and the sync code are hand-written in
atari/z80asm_loop.inc; the op handlers are generated here. The C core stays
for the ZX80 and the ColdFire build. atari/z80test.c checks the two cores
against each other.

Registers while the core runs:
  d0-d2  scratch              a0  host pointer to the Z80 PC (mem + pc)
  d3     HL (word, upper 0)   a1  hsync counter of the ULA (long)
  d4     DE (word, upper 0)   a2  limit for a1: below it the next op needs
  d5     BC (word, upper 0)       no ULA work (-32768: every op is slow)
  d6     R << 8 | F           a3  Z80 SP (low word)
  d7     A (byte)             a4  main dispatch table
                              a5  mem (64K aligned; wtab is the 64K below)
                              a6  flag tables (z_tab)
"""

import re
import sys
import os

HERE = os.path.dirname(os.path.abspath(__file__))
SRC = os.path.dirname(HERE)

# ------------------------------------------------------------------ timings
# taken from the C core so the two can't disagree


def read_timings():
    main, hlmore, ed = {}, {}, {}
    for line in open(os.path.join(SRC, 'z80ops.c')):
        m = re.match(r'\s*(instr|HLinstr)\((0x[0-9a-fA-F]+|\d+),\s*(\d+)(?:,\s*(\d+))?\)', line)
        if m:
            op = int(m.group(2), 0)
            main[op] = int(m.group(3))
            if m.group(1) == 'HLinstr':
                hlmore[op] = int(m.group(4))
    for line in open(os.path.join(SRC, 'edops.c')):
        m = re.match(r'\s*instr\((0x[0-9a-fA-F]+|\d+),\s*(\d+)\)', line)
        if m:
            ed[int(m.group(1), 0)] = int(m.group(2))
    return main, hlmore, ed


TMAIN, THLMORE, TED = read_timings()

# ULA constants (z80.c)
HLEN = 207
HSYNC_START = 16
TSMAX = 65000

# ------------------------------------------------------------------ tables
# offsets in z_tab (a6)
T_ARF = 0x0000      # [ccr 0..31][result]: S Z 5 3 from result, V C from ccr
T_SZ53P = 0x2000    # S Z 5 3 P
T_INC = 0x2100      # flags after INC (no C)
T_DEC = 0x2200      # flags after DEC (no C)
T_AND = 0x2300      # S Z 5 3 P + H
T_DAA = 0x2400      # words: [(f & 0x13) << 8 | a] -> a << 8 | f


def parity(v):
    return 4 if bin(v).count('1') % 2 == 0 else 0


def daa(a, f):
    """xz80's DAA, op 39"""
    def adda(a, z):
        y = a + z
        f = (y & 0xa8) | (y >> 8) | ((((a & 0x0f) + (z & 0x0f)) > 15) << 4) | \
            ((((~a ^ z) & 0x80 & (y ^ a)) >> 5) & 0xff)
        a = y & 0xff
        f |= (a == 0) << 6
        return a, f & 0xff

    def suba(a, z):
        y = (a - z) & 0x1ff
        f = (y & 0xa8) | (y >> 8) | (((a & 0x0f) < (z & 0x0f)) << 4) | \
            (((a ^ z) & 0x80 & (y ^ a)) >> 5) | 2
        a = y & 0xff
        f |= (a == 0) << 6
        return a, f & 0xff
    incr = 0
    carry = f & 1
    if (f & 0x10) or (a & 0x0f) > 9:
        incr = 6
    if (f & 1) or (a >> 4) > 9:
        incr |= 0x60
    if f & 2:
        a, f = suba(a, incr)
    else:
        if a > 0x90 and (a & 15) > 9:
            incr |= 0x60
        a, f = adda(a, incr)
    f = ((f | carry) & 0xfb) | parity(a)
    return a, f


def make_tables():
    t = bytearray(T_DAA + 0x1400 * 2)
    for ccr in range(32):
        for r in range(256):
            v = (r & 0xa8) | ((r == 0) << 6)
            if ccr & 2:
                v |= 4
            if ccr & 1:
                v |= 1
            t[T_ARF + ccr * 256 + r] = v
    for r in range(256):
        t[T_SZ53P + r] = (r & 0xa8) | ((r == 0) << 6) | parity(r)
        t[T_AND + r] = t[T_SZ53P + r] | 0x10
        t[T_INC + r] = (r & 0xa8) | (((r & 15) == 0) << 4) | ((r == 0) << 6) | ((r == 0x80) << 2)
        t[T_DEC + r] = (r & 0xa8) | (((r & 15) == 15) << 4) | 2 | ((r == 0x7f) << 2) | ((r == 0) << 6)
    for fb in range(0x14):
        for a in range(256):
            if fb & ~0x13:
                na, nf = 0, 0
            else:
                na, nf = daa(a, fb)
            i = T_DAA + ((fb << 8) | a) * 2
            t[i] = na
            t[i + 1] = nf
    return t


# ------------------------------------------------------------------ emitter

out = []


def emit(*lines):
    for L in lines:
        out.append(L)


def ins(s):
    out.append('\t' + s)


label_n = [0]


def newlabel(prefix='L'):
    label_n[0] += 1
    return '%s_%d' % (prefix, label_n[0])


# register names
HL, DE, BC, F, A = '%d3', '%d4', '%d5', '%d6', '%d7'
PAIR = {'BC': BC, 'DE': DE, 'HL': HL}


def next_op(ts=None):
    """end of every op: d1 holds its tstates (IN/OUT read d1 of the op
    before, so d1 is set on every path). ts = the constant when known:
    addq.w to An is 4 cycles, adda.w d1,a1 is 8"""
    if ts is not None and 1 <= ts <= 8:
        ins('addq.w #%d,%%a1' % ts)
    else:
        ins('adda.w %d1,%a1')
    ins('cmpa.w %a2,%a1')
    ins('blt.s 9f')
    ins('jmp z_slow')
    emit('9:')
    ins('add.w #0x100,%d6')
    ins('moveq #0,%d0')
    ins('move.b (%a0)+,%d0')
    ins('add.w %d0,%d0')
    ins('move.w (%a4,%d0.w),%d0')
    ins('jmp (%a4,%d0.w)')


def finish(ts):
    ins('moveq #%d,%%d1' % ts)
    next_op(ts)


def force_slow():
    ins('move.w #0x8000,%a2')


def check_pc_high(reg):
    """reg holds the new Z80 PC (word): above 7FFFh the slow path decides"""
    ins('tst.w %s' % reg)
    ins('bpl.s 8f')
    force_slow()
    emit('8:')


# ---- 8-bit registers


class Reg8:
    """where a Z80 byte register lives"""

    def __init__(self, name):
        self.name = name

    def low(self):
        """data register whose low byte is this register, or None"""
        return {'A': A, 'C': BC, 'E': DE, 'L': HL, 'F': F}.get(self.name)

    def high_pair(self):
        return {'B': BC, 'D': DE, 'H': HL}.get(self.name)

    def mem(self):
        return {'IXH': '_ix', 'IXL': '_ix+1', 'IYH': '_iy', 'IYL': '_iy+1'}.get(self.name)

    def load(self, dst):
        """copy into the low byte of dst"""
        if self.low():
            if self.low() != dst:
                ins('move.b %s,%s' % (self.low(), dst))
        elif self.high_pair():
            ins('move.w %s,-(%%sp)' % self.high_pair())
            ins('move.b (%%sp)+,%s' % dst)
        else:
            ins('move.b %s,%s' % (self.mem(), dst))

    def store(self, src):
        """set from the low byte of src"""
        if self.low():
            if self.low() != src:
                ins('move.b %s,%s' % (src, self.low()))
        elif self.high_pair():
            p = self.high_pair()
            ins('move.w %s,-(%%sp)' % p)
            ins('move.b %s,(%%sp)' % src)
            ins('move.w (%%sp)+,%s' % p)
        else:
            ins('move.b %s,%s' % (src, self.mem()))

    def operand(self):
        """a data register holding the value in its low byte, if any"""
        return self.low()


R8 = ['B', 'C', 'D', 'E', 'H', 'L', None, 'A']


def r8(idx, mode):
    """register y/z of the opcode in prefix mode mode (None, 'IX', 'IY')"""
    n = R8[idx]
    if mode and n in ('H', 'L'):
        n = mode + n
    return Reg8(n)


# ---- memory


_mlab = [0]


def fetch_m(dst):
    """dst.b = the byte at PC, PC += 1: as fetchm(), an opcode (M1) byte or
    a displacement; at C000h and above it comes from 8000h lower. Clobbers
    dst (a data register); only its low byte is the result"""
    _mlab[0] += 1
    n = _mlab[0]
    ins('moveq #0,%s' % dst)
    ins('move.w %%a0,%s' % dst)
    ins('bpl.s .Lfm%da' % n)
    ins('cmp.w #0xc000,%s' % dst)
    ins('bcs.s .Lfm%da' % n)
    ins('and.w #0x7fff,%s' % dst)
    ins('move.b (%%a5,%s.l),%s' % (dst, dst))
    ins('addq.l #1,%a0')
    ins('bra.s .Lfm%db' % n)
    emit('.Lfm%da:' % n)
    ins('move.b (%%a0)+,%s' % dst)
    emit('.Lfm%db:' % n)


def ix_addr(mode, dst='%d0'):
    """dst = IX/IY + the displacement byte at PC (zero-extended word)"""
    ins('moveq #0,%s' % dst)
    ins('move.w _%s,%s' % (mode.lower(), dst))
    fetch_m('%d1')
    ins('ext.w %d1')
    ins('add.w %%d1,%s' % dst)


def imm16(dst):
    """dst = the word at PC, zero-extended; PC += 2"""
    ins('moveq #0,%s' % dst)
    ins('move.b 1(%a0),-(%sp)')
    ins('move.w (%%sp)+,%s' % dst)
    ins('move.b (%%a0),%s' % dst)
    ins('addq.l #2,%a0')


def read16(addr, dst):
    """dst.w = word at Z80 address addr (zero-extended data register)"""
    ins('move.b 1(%%a5,%s.l),-(%%sp)' % addr)
    ins('move.w (%%sp)+,%s' % dst)
    ins('move.b (%%a5,%s.l),%s' % (addr, dst))


def store8(addr, val, ts):
    """mem[addr] = val; addr zero-extended, neither is d2.
    ts: tstates of the op so far, for the slow path (AY timing)"""
    assert addr != '%d2' and val != '%d2'
    ins('moveq #-1,%d2')
    ins('move.w %s,%%d2' % addr)
    ins('move.b (%a5,%d2.l),%d2')
    ins('bmi.s 2f')
    ins('bne.s 3f')
    ins('move.b %s,(%%a5,%s.l)' % (val, addr))
    ins('bra.s 4f')
    emit('2:')
    ins('move.b %s,(%%a5,%s.l)' % (val, addr))
    ins('move.l %s,%%d2' % addr)
    ins('bchg #15,%d2')
    ins('move.b %s,(%%a5,%%d2.l)' % val)
    ins('bra.s 4f')
    emit('3:')
    ins('subq.b #1,%d2')
    ins('beq.s 4f')
    ins('moveq #0,%d2')
    ins('move.b %s,%%d2' % val)
    ins('move.l %d2,-(%sp)')
    ins('moveq #0,%d2')
    ins('move.w %s,%%d2' % addr)
    ins('move.l %d2,-(%sp)')
    ins('move.l #%d,-(%%sp)' % ts)
    ins('jsr z_store_slow')
    ins('lea 12(%sp),%sp')
    emit('4:')


def store16(addr, val):
    """store word val (data register) at Z80 address addr, low byte first.
    addr zero-extended; neither is d2"""
    assert addr != '%d2' and val != '%d2'
    ins('moveq #-1,%d2')
    ins('move.w %s,%%d2' % addr)
    ins('move.b (%a5,%d2.l),-(%sp)')
    ins('addq.w #1,%d2')
    ins('move.b (%a5,%d2.l),%d2')
    ins('cmp.b (%sp)+,%d2')
    ins('bne.s 3f')
    ins('tst.b %d2')
    ins('bmi.s 2f')
    ins('bne.s 3f')
    ins('move.b %s,(%%a5,%s.l)' % (val, addr))
    ins('move.w %s,-(%%sp)' % val)
    ins('move.b (%%sp)+,1(%%a5,%s.l)' % addr)
    ins('bra.s 4f')
    emit('2:')
    ins('move.l %s,%%d2' % addr)
    ins('move.b %s,(%%a5,%%d2.l)' % val)
    ins('move.w %s,-(%%sp)' % val)
    ins('move.b (%sp),1(%a5,%d2.l)')
    ins('bchg #15,%d2')
    ins('move.b %s,(%%a5,%%d2.l)' % val)
    ins('move.b (%sp)+,1(%a5,%d2.l)')
    ins('bra.s 4f')
    emit('3:')
    ins('moveq #0,%d2')
    ins('move.w %s,%%d2' % val)
    ins('move.l %d2,-(%sp)')
    ins('moveq #0,%d2')
    ins('move.w %s,%%d2' % addr)
    ins('move.l %d2,-(%sp)')
    ins('jsr z_store2_slow')
    ins('addq.l #8,%sp')
    emit('4:')


def push16(val):
    """push word val (not d0/d2)"""
    ins('subq.w #2,%a3')
    ins('moveq #0,%d0')
    ins('move.w %a3,%d0')
    store16('%d0', val)


def pop16(dst):
    """dst.w = pop (dst not d0)"""
    ins('moveq #0,%d0')
    ins('move.w %a3,%d0')
    read16('%d0', dst)
    ins('addq.w #2,%a3')


# ---- flags

def flags_table(table, val):
    """F = table[val] (val: data register, low byte)"""
    ins('move.w #0x%x,%%d0' % table)
    ins('move.b %s,%%d0' % val)
    ins('move.b (%a6,%d0.w),%d6')


def alu(op, src):
    """A = A op src; src is a data register (not d0/d1, not d7)"""
    assert src not in ('%d0', '%d1', A)
    if op == 'CP':
        ins('move.b %d7,%d1')
        ins('sub.b %s,%%d1' % src)
        ins('GETCCR(%d0)')
        ins('move.b %d0,-(%sp)')
        ins('move.w (%sp)+,%d0')
        ins('move.b %d1,%d0')
        ins('move.b (%a6,%d0.w),%d6')
        ins('eor.b %d7,%d1')
        ins('eor.b %s,%%d1' % src)
        ins('and.b #0x10,%d1')
        ins('or.b %d1,%d6')
        ins('addq.b #2,%d6')
    elif op in ('ADD', 'ADC', 'SUB', 'SBC'):
        if op in ('ADC', 'SBC'):
            ins('move.b %d6,%d0')
            ins('lsr.b #1,%d0')            # X = Z80 carry
        ins('move.b %d7,%d1')
        ins({'ADD': 'add.b', 'ADC': 'addx.b', 'SUB': 'sub.b',
             'SBC': 'subx.b'}[op] + ' %s,%%d7' % src)
        ins('GETCCR(%d0)')
        ins('eor.b %d7,%d1')
        ins('eor.b %s,%%d1' % src)
        ins('and.b #0x10,%d1')
        ins('move.b %d0,-(%sp)')
        ins('move.w (%sp)+,%d0')
        ins('move.b %d7,%d0')
        ins('move.b (%a6,%d0.w),%d6')
        ins('or.b %d1,%d6')
        if op in ('SUB', 'SBC'):
            ins('addq.b #2,%d6')
    elif op == 'AND':
        ins('and.b %s,%%d7' % src)
        flags_table(T_AND, A)
    elif op == 'XOR':
        ins('eor.b %s,%%d7' % src)
        flags_table(T_SZ53P, A)
    elif op == 'OR':
        ins('or.b %s,%%d7' % src)
        flags_table(T_SZ53P, A)


ALU = ['ADD', 'ADC', 'SUB', 'SBC', 'AND', 'XOR', 'OR', 'CP']


def alu_reg(op, reg):
    """ALU with a register operand"""
    o = reg.operand()
    if o and o != A:
        alu(op, o)
    else:
        reg.load('%d2')
        alu(op, '%d2')


def incdec8_reg(reg, dec):
    o = reg.low()
    if o:
        ins(('subq.b' if dec else 'addq.b') + ' #1,%s' % o)
        val = o
    elif reg.high_pair():
        p = reg.high_pair()
        ins(('sub.w' if dec else 'add.w') + ' #0x100,%s' % p)
        ins('move.w %s,-(%%sp)' % p)
        ins('move.b (%sp)+,%d2')
        val = '%d2'
    else:
        ins(('subq.b' if dec else 'addq.b') + ' #1,%s' % reg.mem())
        ins('move.b %s,%%d2' % reg.mem())
        val = '%d2'
    incdec_flags(val, dec)


def incdec_flags(val, dec):
    ins('move.w #0x%x,%%d0' % (T_DEC if dec else T_INC))
    ins('move.b %s,%%d0' % val)
    ins('and.b #1,%d6')
    ins('or.b (%a6,%d0.w),%d6')


COND = [('6', 'beq'), ('6', 'bne'), ('0', 'beq'), ('0', 'bne'),
        ('2', 'beq'), ('2', 'bne'), ('7', 'beq'), ('7', 'bne')]


def branch_if_not(cc, label):
    """branch to label when condition cc (0..7: NZ Z NC C PO PE P M) is false"""
    bit, br = COND[cc]
    ins('btst #%s,%%d6' % bit)
    # condition true when: NZ bit clear ... br is the branch when the cond is
    # TRUE; we want the opposite
    inv = {'beq': 'bne', 'bne': 'beq'}[br]
    ins('%s %s' % (inv, label))


# ------------------------------------------------------------------ ops

def gen_main(op, mode, prefix_ts):
    """body of main op `op` in prefix mode mode; prefix_ts: 4 per prefix"""
    x, y, z = op >> 6, (op >> 3) & 7, op & 7
    p, q = y >> 1, y & 1
    base = TMAIN.get(op, 4) + prefix_ts
    more = THLMORE.get(op, 0) if mode else 0
    hl_name = mode if mode else 'HL'

    def hlreg():
        return '_' + mode.lower() if mode else None

    def mem_operand_addr():
        """d0 = address of (HL) or (IX+d)"""
        if mode:
            ix_addr(mode)
        else:
            ins('move.l %d3,%d0')

    if x == 0:
        if z == 0:
            if y == 0:          # NOP
                finish(base)
            elif y == 1:        # EX AF,AF'
                ins('move.b z_a2,%d0')
                ins('move.b %d7,z_a2')
                ins('move.b %d0,%d7')
                ins('move.b z_f2,%d0')
                ins('move.b %d6,z_f2')
                ins('move.b %d0,%d6')
                finish(base)
            elif y == 2:        # DJNZ
                ins('sub.w #0x100,%d5')
                ins('cmp.w #0x100,%d5')
                ins('bcc.s 1f')
                ins('addq.l #1,%a0')
                finish(base)
                emit('1:')
                jr_body()
                finish(base + 5)
            elif y == 3:        # JR
                jr_body()
                finish(base + 5)
            else:               # JR cc
                branch_if_not(y - 4, '1f')
                jr_body()
                finish(base + 5)
                emit('1:')
                ins('addq.l #1,%a0')
                finish(base)
        elif z == 1:
            if q == 0:          # LD rp,nn
                if p == 3:
                    imm16('%d0')
                    ins('move.w %d0,%a3')
                elif p == 2 and mode:
                    ins('move.b (%%a0)+,_%s+1' % mode.lower())
                    ins('move.b (%%a0)+,_%s' % mode.lower())
                else:
                    reg = [BC, DE, HL][p]
                    ins('move.b 1(%a0),-(%sp)')
                    ins('move.w (%%sp)+,%s' % reg)
                    ins('move.b (%%a0),%s' % reg)
                    ins('addq.l #2,%a0')
                    if p == 1:      # ROM trap, LD DE,nn (any prefix)
                        rom_trap(0x2ff, base)
                    if p == 2:      # LD HL,nn without prefix
                        rom_trap(0x20a, base)
                finish(base)
            else:               # ADD HL,rp
                add_hl(p, mode)
                finish(base)
        elif z == 2:
            if q == 0:
                if p == 0:
                    store8(BC, A, base)
                elif p == 1:
                    store8(DE, A, base)
                elif p == 2:    # LD (nn),HL
                    imm16('%d0')
                    if mode:
                        ins('move.w _%s,%%d1' % mode.lower())
                        store16('%d0', '%d1')
                    else:
                        store16('%d0', HL)
                else:           # LD (nn),A
                    imm16('%d0')
                    store8('%d0', A, base)
            else:
                if p == 0:
                    ins('move.b (%a5,%d5.l),%d7')
                elif p == 1:
                    ins('move.b (%a5,%d4.l),%d7')
                elif p == 2:    # LD HL,(nn)
                    imm16('%d0')
                    if mode:
                        ins('move.b 1(%%a5,%%d0.l),_%s' % mode.lower())
                        ins('move.b (%%a5,%%d0.l),_%s+1' % mode.lower())
                    else:
                        read16('%d0', HL)
                else:
                    imm16('%d0')
                    ins('move.b (%a5,%d0.l),%d7')
            finish(base)
        elif z == 3:            # INC/DEC rp
            o = 'subq.w' if q else 'addq.w'
            if p == 3:
                ins('%s #1,%%a3' % o)
            elif p == 2 and mode:
                ins('%s #1,_%s' % (o, mode.lower()))
            else:
                ins('%s #1,%s' % (o, [BC, DE, HL][p]))
            finish(base)
        elif z in (4, 5):       # INC/DEC r
            dec = z == 5
            if y == 6:
                mem_operand_addr()
                ins('move.b (%a5,%d0.l),%d1')
                ins(('subq.b' if dec else 'addq.b') + ' #1,%d1')
                ins('move.w %d0,-(%sp)')
                incdec_flags('%d1', dec)
                ins('moveq #0,%d0')
                ins('move.w (%sp)+,%d0')
                store8('%d0', '%d1', base + more)
                finish(base + more)
            else:
                incdec8_reg(r8(y, mode), dec)
                finish(base)
        elif z == 6:            # LD r,n
            if y == 6:
                mem_operand_addr()
                ins('move.b (%a0)+,%d1')
                store8('%d0', '%d1', base + more)
                finish(base + more)
            else:
                reg = r8(y, mode)
                ins('move.b (%a0)+,%d1')
                reg.store('%d1')
                finish(base)
        else:
            [rlca, rrca, rla, rra, daa_op, cpl, scf, ccf][y]()
            finish(base)
    elif x == 1:
        if op == 0x76:          # HALT
            ins('subq.l #1,%a0')
            finish(base)
        elif y == 6:            # LD (HL),r  (H, L real)
            mem_operand_addr()
            src = Reg8(R8[z])
            if src.low():
                store8('%d0', src.low(), base + more)
            else:
                src.load('%d1')
                store8('%d0', '%d1', base + more)
            finish(base + more)
        elif z == 6:            # LD r,(HL)  (H, L real)
            mem_operand_addr()
            dst = Reg8(R8[y])
            if dst.low():
                ins('move.b (%%a5,%%d0.l),%s' % dst.low())
            else:
                ins('move.b (%a5,%d0.l),%d1')
                dst.store('%d1')
            finish(base + more)
        else:
            src, dst = r8(z, mode), r8(y, mode)
            if src.name != dst.name:
                if dst.low() and src.low():
                    ins('move.b %s,%s' % (src.low(), dst.low()))
                elif dst.mem() and src.mem():
                    ins('move.b %s,%s' % (src.mem(), dst.mem()))
                else:
                    s = src.low()
                    if not s:
                        src.load('%d1')
                        s = '%d1'
                    dst.store(s)
            finish(base)
    elif x == 2:                # ALU r
        if z == 6:
            mem_operand_addr()
            ins('move.b (%a5,%d0.l),%d2')
            alu(ALU[y], '%d2')
            finish(base + more)
        else:
            alu_reg(ALU[y], r8(z, mode))
            finish(base)
    else:
        if z == 0:              # RET cc
            branch_if_not(y, '1f')
            ret_body()
            finish(base + 6)
            emit('1:')
            finish(base)
        elif z == 1:
            if q == 0:          # POP
                if p == 3:      # AF
                    ins('moveq #0,%d0')
                    ins('move.w %a3,%d0')
                    ins('move.b (%a5,%d0.l),%d6')
                    ins('move.b 1(%a5,%d0.l),%d7')
                    ins('addq.w #2,%a3')
                elif p == 2 and mode:
                    ins('moveq #0,%d0')
                    ins('move.w %a3,%d0')
                    ins('move.b 1(%%a5,%%d0.l),_%s' % mode.lower())
                    ins('move.b (%%a5,%%d0.l),_%s+1' % mode.lower())
                    ins('addq.w #2,%a3')
                else:
                    pop16([BC, DE, HL][p])
                finish(base)
            else:
                if p == 0:      # RET
                    ret_body()
                    finish(base + 6)
                elif p == 1:    # EXX
                    for reg, mem in ((BC, 'z_bc2'), (DE, 'z_de2'), (HL, 'z_hl2')):
                        ins('move.w %s,%%d0' % mem)
                        ins('move.w %s,%s' % (reg, mem))
                        ins('move.w %%d0,%s' % reg)
                    finish(base)
                elif p == 2:    # JP (HL)
                    ins('moveq #0,%d0')
                    if mode:
                        ins('move.w _%s,%%d0' % mode.lower())
                    else:
                        ins('move.w %d3,%d0')
                    ins('lea (%a5,%d0.l),%a0')
                    check_pc_high('%d0')
                    finish(base)
                else:           # LD SP,HL
                    if mode:
                        ins('move.w _%s,%%a3' % mode.lower())
                    else:
                        ins('move.w %d3,%a3')
                    finish(base)
        elif z == 2:            # JP cc,nn
            branch_if_not(y, '1f')
            jp_body()
            finish(base)
            emit('1:')
            ins('addq.l #2,%a0')
            finish(base)
        elif z == 3:
            if y == 0:          # JP nn
                jp_body()
                finish(base)
            elif y == 1:        # CB
                raise Exception('CB handled elsewhere')
            elif y == 2:        # OUT (n),A
                ins('move.l %d1,_z_lastts')     # ts of the op before, for in()/out()
                ins('move.b %d7,-(%sp)')
                ins('move.w (%sp)+,%d0')
                ins('move.b (%a0)+,%d0')
                ins('and.l #0xffff,%d0')
                ins('moveq #0,%d2')
                ins('move.b %d7,%d2')
                ins('moveq #%d,%%d1' % base)
                ins('jsr z_out')
                ins('moveq #%d,%%d1' % base)
                ins('add.l %d0,%d1')
                after_io()
                next_op()
            elif y == 3:        # IN A,(n)
                ins('move.l %d1,_z_lastts')     # ts of the op before, for in()/out()
                ins('move.b %d7,-(%sp)')
                ins('move.w (%sp)+,%d0')
                ins('move.b (%a0)+,%d0')
                ins('and.l #0xffff,%d0')
                ins('moveq #%d,%%d1' % base)
                ins('jsr z_in')
                ins('move.b %d0,%d7')
                ins('lsr.w #8,%d0')
                ins('moveq #%d,%%d1' % base)
                ins('add.l %d0,%d1')
                after_io()
                next_op()
            elif y == 4:        # EX (SP),HL
                ins('moveq #0,%d0')
                ins('move.w %a3,%d0')
                ins('moveq #0,%d1')
                read16('%d0', '%d1')
                ins('move.w %d1,-(%sp)')
                if mode:
                    ins('move.w _%s,%%d1' % mode.lower())
                    store16('%d0', '%d1')
                    ins('move.w (%%sp)+,_%s' % mode.lower())
                else:
                    store16('%d0', HL)
                    ins('move.w (%sp)+,%d3')
                finish(base)
            elif y == 5:        # EX DE,HL
                ins('exg %d3,%d4')
                finish(base)
            elif y == 6:        # DI
                ins('clr.b _iff1')
                ins('clr.b _iff2')
                ins('clr.b _intsample')
                finish(base)
            else:               # EI
                ins('move.b #1,_iff1')
                ins('move.b #1,_iff2')
                ins('clr.b _intsample')
                force_slow()
                finish(base)
        elif z == 4:            # CALL cc,nn
            branch_if_not(y, '1f')
            call_body()
            finish(base + 7)
            emit('1:')
            ins('addq.l #2,%a0')
            finish(base)
        elif z == 5:
            if q == 0:          # PUSH
                if p == 3:
                    ins('move.b %d7,-(%sp)')
                    ins('move.w (%sp)+,%d1')
                    ins('move.b %d6,%d1')
                    push16('%d1')
                elif p == 2 and mode:
                    ins('move.w _%s,%%d1' % mode.lower())
                    push16('%d1')
                else:
                    push16([BC, DE, HL][p])
                finish(base)
            elif p == 0:        # CALL nn
                call_body()
                finish(base + 7)
            else:
                raise Exception('prefix handled elsewhere')
        elif z == 6:            # ALU n
            ins('move.b (%a0)+,%d2')
            alu(ALU[y], '%d2')
            finish(base)
        else:                   # RST
            ins('move.w %a0,%d1')
            push16('%d1')
            ins('lea 0x%x(%%a5),%%a0' % (y * 8))
            finish(base)


def rom_trap(addr, ts):
    ins('move.w %a0,%d0')
    ins('cmp.w #0x%x,%%d0' % addr)
    ins('bne.s 7f')
    ins('moveq #%d,%%d1' % ts)
    ins('jsr z_trap')
    force_slow()
    emit('7:')


def after_io():
    """d1 = tstates of the op"""
    ins('tst.l _LastInstruction')
    ins('beq.s 7f')
    ins('jsr z_after_io')
    force_slow()
    emit('7:')


def jr_body():
    ins('move.b (%a0)+,%d0')
    ins('ext.w %d0')
    ins('adda.w %d0,%a0')
    ins('move.w %a0,%d0')
    check_pc_high('%d0')


def jp_body():
    imm16('%d0')
    ins('lea (%a5,%d0.l),%a0')
    check_pc_high('%d0')


def call_body():
    imm16('%d0')
    ins('move.l %a0,%d1')       # return address (low word)
    ins('lea (%a5,%d0.l),%a0')
    check_pc_high('%d0')
    push16('%d1')


def ret_body():
    ins('moveq #0,%d1')
    pop16('%d1')
    ins('lea (%a5,%d1.l),%a0')
    check_pc_high('%d1')


def add_hl(p, mode):
    """ADD HL,rp / ADD IX,rp: f=(f&0xc4)|H|(hi&0x28)|C"""
    if mode:
        # xz80: H = (ix & 0xfff) + rp > 0xfff (rp not masked)
        ins('move.w _%s,%%d2' % mode.lower())
        if p in (0, 1):
            ins('move.l %s,%%d1' % [BC, DE][p])
        else:
            ins('moveq #0,%d1')
            ins('move.w %s,%%d1' % ('%d2' if p == 2 else '%a3'))
        ins('moveq #0,%d0')
        ins('move.w %d2,%d0')
        ins('and.w #0xfff,%d0')
        ins('add.l %d1,%d0')
        ins('and.b #0xc4,%d6')
        ins('cmp.l #0xfff,%d0')
        ins('bls.s 1f')
        ins('or.b #0x10,%d6')
        emit('1:')
        ins('add.w %d1,%d2')
        ins('bcc.s 2f')
        ins('addq.b #1,%d6')
        emit('2:')
        ins('move.w %d2,-(%sp)')
        ins('move.b (%sp)+,%d0')
        ins('and.b #0x28,%d0')
        ins('or.b %d0,%d6')
        ins('move.w %%d2,_%s' % mode.lower())
        return
    dst = HL
    srcs = {0: BC, 1: DE, 2: dst, 3: '%a3'}
    src = srcs[p]
    if src == dst:
        ins('move.w %s,%%d1' % dst)
        src = '%d1'
    ins('move.w %s,%%d0' % dst)        # old
    ins('add.w %s,%s' % (src, dst))
    ins('GETCCR(%d1)' if src != '%d1' else 'GETCCR(-(%sp))')
    if src == '%d1':
        # src == old value: H = bit 12 of (old ^ old ^ new) = new bit 12
        ins('move.w %s,%%d0' % dst)
        ins('move.w (%sp)+,%d1')
    else:
        ins('eor.w %s,%%d0' % dst)
        if src == '%a3':
            ins('move.w %a3,-(%sp)')
            ins('eor.w %d0,(%sp)')
            ins('move.w (%sp)+,%d0')
        else:
            ins('eor.w %s,%%d0' % src)
    # d0 bit 12 = H; d1 bit 0 = C
    ins('and.b #0xc4,%d6')
    ins('and.b #1,%d1')
    ins('or.b %d1,%d6')
    ins('lsr.w #8,%d0')
    ins('and.b #0x10,%d0')
    ins('or.b %d0,%d6')
    ins('move.w %s,-(%%sp)' % dst)
    ins('move.b (%sp)+,%d0')
    ins('and.b #0x28,%d0')
    ins('or.b %d0,%d6')


def rlca():
    ins('rol.b #1,%d7')
    ins('move.b %d7,%d0')
    ins('and.b #0x29,%d0')
    ins('and.b #0xc4,%d6')
    ins('or.b %d0,%d6')


def rrca():
    ins('move.b %d7,%d0')
    ins('and.b #1,%d0')
    ins('ror.b #1,%d7')
    ins('move.b %d7,%d1')
    ins('and.b #0x28,%d1')
    ins('or.b %d1,%d0')
    ins('and.b #0xc4,%d6')
    ins('or.b %d0,%d6')


def rla_rra(right):
    ins('move.b %d6,%d0')
    ins('lsr.b #1,%d0')                         # X = carry
    ins(('roxr.b' if right else 'roxl.b') + ' #1,%d7')   # X = bit out
    ins('move.b %d7,%d0')
    ins('and.b #0x28,%d0')
    ins('and.b #0xc4,%d6')
    ins('or.b %d0,%d6')
    ins('moveq #0,%d0')
    ins('addx.b %d0,%d0')
    ins('or.b %d0,%d6')


def rla():
    rla_rra(False)


def rra():
    rla_rra(True)


def daa_op():
    """table T_DAA: [(f & 0x13) << 8 | a] -> a, f"""
    ins('move.b %d6,-(%sp)')
    ins('move.w (%sp)+,%d0')
    ins('and.w #0x1300,%d0')
    ins('move.b %d7,%d0')
    ins('add.w %d0,%d0')
    ins('add.w #0x%x,%%d0' % T_DAA)
    ins('move.b (%a6,%d0.w),%d7')
    ins('move.b 1(%a6,%d0.w),%d6')


def cpl():
    ins('not.b %d7')
    ins('move.b %d7,%d0')
    ins('and.b #0x28,%d0')
    ins('or.b #0x12,%d0')
    ins('and.b #0xc5,%d6')
    ins('or.b %d0,%d6')


def scf():
    ins('move.b %d7,%d0')
    ins('and.b #0x28,%d0')
    ins('addq.b #1,%d0')
    ins('and.b #0xc4,%d6')
    ins('or.b %d0,%d6')


def ccf():
    # f=(f&0xc4)|(cy^1)|(cy<<4)|(a&0x28)
    ins('move.b %d6,%d0')
    ins('and.b #1,%d0')
    ins('move.b %d0,%d1')
    ins('lsl.b #4,%d1')
    ins('eor.b #1,%d0')
    ins('or.b %d1,%d0')
    ins('move.b %d7,%d1')
    ins('and.b #0x28,%d1')
    ins('or.b %d1,%d0')
    ins('and.b #0xc4,%d6')
    ins('or.b %d0,%d6')


# ---- CB


def cb_op(val, kind, n):
    """apply CB op kind (0..7 rotate/shift, 'BIT','RES','SET') to the low
    byte of val (data register, not d0/d1). Sets F as xz80."""
    if kind == 'RES':
        ins('bclr #%d,%s' % (n, val))
        return
    if kind == 'SET':
        ins('bset #%d,%s' % (n, val))
        return
    if kind == 'BIT':
        # f=(f&1)|((x&(1<<n))?0x10:0x54)|(x&0x28)
        ins('move.b %s,%%d0' % val)
        ins('and.b #0x28,%d0')
        ins('btst #%d,%s' % (n, val))
        ins('bne.s 1f')
        ins('or.b #0x44,%d0')
        emit('1:')
        ins('or.b #0x10,%d0')
        ins('and.b #1,%d6')
        ins('or.b %d0,%d6')
        return
    # rotates/shifts: rflags(x,c) = c | SZ53P[x]
    if kind in (2, 3):              # RL, RR: X = carry in
        ins('move.b %d6,%d0')
        ins('lsr.b #1,%d0')
    if kind == 0:
        ins('rol.b #1,%s' % val)
    elif kind == 1:
        ins('ror.b #1,%s' % val)
    elif kind == 2:
        ins('roxl.b #1,%s' % val)
    elif kind == 3:
        ins('roxr.b #1,%s' % val)
    elif kind == 4:
        ins('add.b %s,%s' % (val, val))
    elif kind == 5:
        ins('asr.b #1,%s' % val)
    elif kind == 6:                 # SLL: (x<<1)|1
        ins('add.b %s,%s' % (val, val))
        ins('scs %d1')
        ins('bset #0,%s' % val)
        ins('move.w #0x%x,%%d0' % T_SZ53P)
        ins('move.b %s,%%d0' % val)
        ins('move.b (%a6,%d0.w),%d6')
        ins('neg.b %d1')
        ins('or.b %d1,%d6')
        return
    else:
        ins('lsr.b #1,%s' % val)
    ins('scs %d1')
    ins('move.w #0x%x,%%d0' % T_SZ53P)
    ins('move.b %s,%%d0' % val)
    ins('move.b (%a6,%d0.w),%d6')
    ins('neg.b %d1')
    ins('or.b %d1,%d6')


def cb_kind(op):
    x, y = op >> 6, (op >> 3) & 7
    if x == 0:
        return y, 0
    return ['', 'BIT', 'RES', 'SET'][x], y


def gen_cb(op):
    """CB op without prefix: CB (4) + 4, (HL) +7, BIT (HL) +4"""
    kind, n = cb_kind(op)
    z = op & 7
    ts = 8
    if z == 6:
        ins('move.l %d3,%d0')
        ins('move.b (%a5,%d0.l),%d1')
        if kind == 'BIT':
            ins('move.b %d1,%d2')
            cb_op('%d2', kind, n)
            finish(ts + 4)
            return
        ins('move.l %d0,-(%sp)')
        ins('move.b %d1,%d2')
        cb_op('%d2', kind, n)
        ins('move.l (%sp)+,%d0')
        ins('move.b %d2,%d1')
        store8('%d0', '%d1', ts + 7)
        finish(ts + 7)
        return
    reg = Reg8(R8[z])
    o = reg.low()
    if o and o != F:
        cb_op(o, kind, n)
    else:
        reg.load('%d2')
        cb_op('%d2', kind, n)
        if kind != 'BIT':
            reg.store('%d2')
    if op == 0x0a:              # RRC D: ROM trap (load)
        rom_trap(0x347, ts)
    finish(ts)


def gen_xcb(op, mode):
    """DDCB d op / FDCB d op: d0 = address (set by the prefix handler).
    DD 4 + CB 4 + 8, +7 (+4 for BIT); the result also goes to reg op&7"""
    kind, n = cb_kind(op)
    z = op & 7
    ts = 16
    ins('move.l %d2,%d0')
    ins('move.b (%a5,%d0.l),%d1')
    if kind == 'BIT':
        ins('move.b %d1,%d2')
        cb_op('%d2', kind, n)
        if z != 6:
            Reg8(R8[z]).store('%d2')
        finish(ts + 4)
        return
    ins('move.l %d0,-(%sp)')
    ins('move.b %d1,%d2')
    cb_op('%d2', kind, n)
    ins('move.l (%sp)+,%d0')
    ins('move.b %d2,%d1')
    store8('%d0', '%d1', ts + 7)
    if z != 6:
        Reg8(R8[z]).store('%d1')
    finish(ts + 7)


# ---- ED

def ed_in(dstname, base):
    """IN r,(C): var=in(b,c); tstates+=u>>8; f=(f&1)|SZ53P[var]"""
    ins('move.l %d1,_z_lastts')     # ts of the op before, for in()/out()
    ins('move.l %d5,%d0')
    ins('moveq #%d,%%d1' % base)
    ins('jsr z_in')
    ins('move.b %d0,%d2')
    ins('lsr.w #8,%d0')
    ins('move.w %d0,-(%sp)')
    ins('move.w #0x%x,%%d0' % T_SZ53P)
    ins('move.b %d2,%d0')
    ins('and.b #1,%d6')
    ins('or.b (%a6,%d0.w),%d6')
    if dstname:
        Reg8(dstname).store('%d2')
    ins('moveq #%d,%%d1' % base)
    ins('add.w (%sp)+,%d1')
    after_io()
    next_op()


def ed_out(srcname, base):
    ins('move.l %d1,_z_lastts')     # ts of the op before, for in()/out()
    ins('move.l %d5,%d0')
    ins('moveq #0,%d2')
    if srcname:
        r = Reg8(srcname)
        r.load('%d2')
    ins('moveq #%d,%%d1' % base)
    ins('jsr z_out')
    ins('moveq #%d,%%d1' % base)
    ins('add.l %d0,%d1')
    after_io()
    next_op()


def sbc_adc_hl(src, adc):
    """16-bit ADC/SBC HL,src (src: d3/d4/d5 or 'SP')"""
    if src == 'SP':
        ins('move.w %a3,%d2')
    else:
        ins('move.w %s,%%d2' % src)
    ins('move.w %d3,%d1')                # old hl
    ins('move.b %d6,%d0')
    ins('lsr.b #1,%d0')                  # X = carry
    ins(('addx.w' if adc else 'subx.w') + ' %d2,%d3')
    ins('GETCCR(%d0)')
    # H: bit 12 of old ^ src ^ new
    ins('eor.w %d3,%d1')
    ins('eor.w %d2,%d1')
    ins('lsr.w #8,%d1')
    ins('and.b #0x10,%d1')
    # V -> bit 2, C -> bit 0
    ins('move.b %d0,%d2')
    ins('and.b #1,%d2')
    ins('or.b %d2,%d1')
    ins('btst #1,%d0')
    ins('beq.s 1f')
    ins('or.b #4,%d1')
    emit('1:')
    # S, 5, 3 from the high byte, Z from the word
    ins('move.w %d3,-(%sp)')
    ins('move.b (%sp)+,%d0')
    ins('and.b #0xa8,%d0')
    ins('or.b %d0,%d1')
    ins('tst.w %d3')
    ins('bne.s 2f')
    ins('or.b #0x40,%d1')
    emit('2:')
    ins('addq.b #2,%d1')            # xz80 sets N for ADC HL too
    ins('move.b %d1,%d6')


def gen_ed(op):
    if op not in TED:
        finish(8)
        return
    base = 4 + TED[op]
    y = (op >> 3) & 7
    if 0x40 <= op < 0x80:
        z = op & 7
        regn = ['B', 'C', 'D', 'E', 'H', 'L', None, 'A'][y]
        if z == 0:
            ed_in(regn, base)
            return
        if z == 1:
            ed_out(regn, base)
            return
        if z == 2:
            src = [BC, DE, HL, 'SP'][y >> 1]
            sbc_adc_hl(src, y & 1)
            finish(base)
            return
        if z == 3:
            imm16('%d0')
            p = y >> 1
            if y & 1 == 0:      # LD (nn),rp
                if p == 3:
                    ins('move.w %a3,%d1')
                    store16('%d0', '%d1')
                else:
                    store16('%d0', [BC, DE, HL][p])
            else:
                if p == 3:
                    ins('moveq #0,%d1')
                    read16('%d0', '%d1')
                    ins('move.w %d1,%a3')
                else:
                    read16('%d0', [BC, DE, HL][p])
            finish(base)
            return
        if z == 4:              # NEG: a=-a; f=(a&0xa8)|Z|H((a&15)>0)|V(a==128)|2|C(a>0)
            ins('neg.b %d7')
            ins('move.w #0x%x,%%d0' % T_SZ53P)
            ins('move.b %d7,%d0')
            ins('move.b (%a6,%d0.w),%d6')
            ins('and.b #0xe8,%d6')         # S Z 5 3
            ins('addq.b #2,%d6')
            ins('tst.b %d7')
            ins('beq.s 1f')
            ins('addq.b #1,%d6')
            emit('1:')
            ins('cmp.b #0x80,%d7')
            ins('bne.s 2f')
            ins('addq.b #4,%d6')
            emit('2:')
            ins('move.b %d7,%d0')
            ins('and.b #15,%d0')
            ins('beq.s 3f')
            ins('or.b #0x10,%d6')
            emit('3:')
            finish(base)
            return
        if z == 5:              # RETN (45) / RET
            if op == 0x45:
                ins('move.b _iff2,_iff1')
                force_slow()
            ret_body()
            finish(base + 6)
            return
        if z == 6:              # IM
            ins('move.b #%d,_im' % {0x46: 0, 0x4e: 1, 0x56: 2, 0x5e: 3,
                                    0x66: 0, 0x6e: 1, 0x76: 2, 0x7e: 3}[op])
            finish(base)
            return
        if z == 7:
            if op == 0x47:      # LD I,A
                ins('move.b %d7,_i')
            elif op == 0x4f:    # LD R,A: r=a; radjust=r
                ins('move.b %d7,_r')
                ins('move.w %d6,-(%sp)')
                ins('move.b %d7,(%sp)')
                ins('move.w (%sp)+,%d6')
            elif op in (0x57, 0x5f):
                if op == 0x57:
                    ins('move.b _i,%d7')
                else:           # r=(r&0x80)|(radjust&0x7f); a=r
                    ins('move.w %d6,-(%sp)')
                    ins('move.b (%sp)+,%d0')
                    ins('and.b #0x7f,%d0')
                    ins('move.b _r,%d7')
                    ins('and.b #0x80,%d7')
                    ins('or.b %d0,%d7')
                    ins('move.b %d7,_r')
                # f=(f&1)|(a&0xa8)|((!a)<<6)|(iff2<<2)
                ins('move.w #0x%x,%%d0' % T_SZ53P)
                ins('move.b %d7,%d0')
                ins('move.b (%a6,%d0.w),%d1')
                ins('and.b #0xe8,%d1')
                ins('and.b #1,%d6')
                ins('or.b %d1,%d6')
                ins('tst.b _iff2')
                ins('beq.s 1f')
                ins('addq.b #4,%d6')
                emit('1:')
            elif op in (0x67, 0x6f):    # RRD / RLD
                ins('move.l %d3,%d0')
                ins('moveq #0,%d1')
                ins('move.b (%a5,%d0.l),%d1')   # t
                if op == 0x67:
                    # u=(a<<4)|(t>>4); a=(a&0xf0)|(t&0x0f)
                    ins('move.b %d7,%d2')
                    ins('lsl.b #4,%d2')
                    ins('move.b %d1,-(%sp)')
                    ins('lsr.b #4,%d1')
                    ins('or.b %d2,%d1')         # u
                    ins('move.b (%sp)+,%d2')
                    ins('and.b #0x0f,%d2')
                    ins('and.b #0xf0,%d7')
                    ins('or.b %d2,%d7')
                else:
                    # u=(a&0x0f)|(t<<4); a=(a&0xf0)|(t>>4)
                    ins('move.b %d1,%d2')
                    ins('lsr.b #4,%d2')
                    ins('lsl.b #4,%d1')
                    ins('move.b %d7,-(%sp)')
                    ins('and.b #0xf0,%d7')
                    ins('or.b %d2,%d7')
                    ins('move.b (%sp)+,%d2')
                    ins('and.b #0x0f,%d2')
                    ins('or.b %d2,%d1')
                store8('%d0', '%d1', base)
                ins('move.w #0x%x,%%d0' % T_SZ53P)
                ins('move.b %d7,%d0')
                ins('and.b #1,%d6')
                ins('or.b (%a6,%d0.w),%d6')
            finish(base)
            return
    # block ops
    blk(op, base)


def blk(op, base):
    inc = (op & 8) == 0
    rep = op >= 0xb0
    kind = op & 3
    step = 'addq.w' if inc else 'subq.w'
    if kind == 0:               # LDI/LDD/LDIR/LDDR
        ins('move.b (%a5,%d3.l),%d1')
        ins('move.l %d4,%d0')
        store8('%d0', '%d1', base)
        ins('%s #1,%%d3' % step)
        ins('%s #1,%%d4' % step)
        ins('subq.w #1,%d5')
        # f=(f&0xc1)|(x&0x28)|(((b|c)>0)<<2)
        ins('and.b #0xc1,%d6')
        ins('and.b #0x28,%d1')
        ins('or.b %d1,%d6')
        ins('tst.w %d5')
        ins('beq.s 1f')
        ins('addq.b #4,%d6')
        if rep:
            ins('subq.l #2,%a0')
            finish(base + 5)
        emit('1:')
        finish(base)
    elif kind == 1:             # CPI/CPD/CPIR/CPDR
        ins('move.b %d6,-(%sp)')        # carry
        ins('move.b (%a5,%d3.l),%d2')
        alu('CP', '%d2')
        ins('%s #1,%%d3' % step)
        ins('subq.w #1,%d5')
        # f=(f&0xfa)|carry|(((b|c)>0)<<2)
        ins('and.b #0xfa,%d6')
        ins('move.b (%sp)+,%d0')
        ins('and.b #1,%d0')
        ins('or.b %d0,%d6')
        ins('tst.w %d5')
        ins('beq.s 1f')
        ins('addq.b #4,%d6')
        emit('1:')
        if rep:                 # repeat while (f&0x44)==4
            ins('move.b %d6,%d0')
            ins('and.b #0x44,%d0')
            ins('cmp.b #4,%d0')
            ins('bne.s 2f')
            ins('subq.l #2,%a0')
            finish(base + 5)
            emit('2:')
        finish(base)
    elif kind == 2:             # INI/IND/INIR/INDR
        ins('move.l %d1,_z_lastts')     # ts of the op before, for in()/out()
        ins('move.l %d5,%d0')
        ins('moveq #%d,%%d1' % base)
        ins('jsr z_in')
        ins('move.w %d0,-(%sp)')        # u
        ins('move.l %d3,%d1')
        ins('move.b %d0,%d2')
        ins('exg %d0,%d1')
        ins('move.b %d2,%d1')
        store8('%d0', '%d1', base)
        ins('%s #1,%%d3' % step)
        ins('sub.w #0x100,%d5')
        # f=(b&0xa8)|((b>0)<<6)|2|((parity(b)^c[^4])&4)
        ins('move.w %d5,-(%sp)')
        ins('move.b (%sp)+,%d1')       # b
        ins('move.w #0x%x,%%d0' % T_SZ53P)
        ins('move.b %d1,%d0')
        ins('move.b (%a6,%d0.w),%d0')
        ins('and.b #4,%d0')             # parity(b)
        ins('move.b %d5,%d2')
        if not inc:
            ins('eor.b #4,%d2')
        ins('eor.b %d2,%d0')
        ins('and.b #4,%d0')
        ins('move.b %d1,%d6')
        ins('and.b #0xa8,%d6')
        ins('or.b %d0,%d6')
        ins('addq.b #2,%d6')
        ins('tst.b %d1')
        ins('beq.s 1f')
        ins('or.b #0x40,%d6')
        emit('1:')
        ins('moveq #0,%d1')
        ins('move.w (%sp)+,%d1')
        ins('lsr.w #8,%d1')
        if rep:
            ins('cmp.w #0x100,%d5')
            ins('bcs.s 2f')
            ins('subq.l #2,%a0')
            ins('addq.w #5,%d1')
            emit('2:')
        ins('add.w #%d,%%d1' % base)
        after_io()
        next_op()
    else:                       # OUTI/OUTD/OTIR/OTDR
        ins('move.l %d1,_z_lastts')     # ts of the op before, for in()/out()
        ins('move.b (%a5,%d3.l),%d2')   # x
        ins('move.l %d5,%d0')
        ins('moveq #%d,%%d1' % base)
        ins('jsr z_out')
        ins('move.w %d0,-(%sp)')        # extra tstates
        ins('%s #1,%%d3' % step)
        ins('sub.w #0x100,%d5')
        # f=(f&1)|0x12|(b&0xa8)|((b==0)<<6)
        ins('move.w %d5,-(%sp)')
        ins('move.b (%sp)+,%d1')
        ins('and.b #1,%d6')
        ins('or.b #0x12,%d6')
        ins('move.b %d1,%d0')
        ins('and.b #0xa8,%d0')
        ins('or.b %d0,%d6')
        ins('tst.b %d1')
        ins('bne.s 1f')
        ins('or.b #0x40,%d6')
        emit('1:')
        ins('moveq #0,%d1')
        ins('move.w (%sp)+,%d1')
        if rep:
            ins('cmp.w #0x100,%d5')
            ins('bcs.s 2f')
            ins('subq.l #2,%a0')
            ins('addq.w #5,%d1')
            emit('2:')
        ins('add.w #%d,%%d1' % base)
        after_io()
        next_op()


# ------------------------------------------------------------------ driver

def handler(name):
    emit('', '%s:' % name)


def dispatch_table(name, labels, base):
    emit('', '\t.even', '%s:' % name)
    for L in labels:
        ins('.word %s-%s' % (L, base))


def prefix_dispatch(tab, rinc=True):
    """dispatch on the next byte through the table tab (right after this)"""
    if rinc:
        ins('add.w #0x100,%d6')
    fetch_m('%d0')
    ins('and.w #0xff,%d0')
    ins('add.w %d0,%d0')
    ins('move.w %s(%%pc,%%d0.w),%%d0' % tab)
    ins('jmp %s(%%pc,%%d0.w)' % tab)


def gen_all():
    # ---- main ops, table in the middle
    main_labels = []
    for op in range(256):
        main_labels.append('op_%02x' % op)

    def gen_main_handler(op):
        handler('op_%02x' % op)
        if op == 0xcb:
            prefix_dispatch('tab_cb')
            dispatch_table('tab_cb', ['cb_%02x' % i for i in range(256)], 'tab_cb')
        elif op in (0xed, 0xdd, 0xfd):
            ins('jmp pre_%02x' % op)
        else:
            gen_main(op, None, 0)

    for op in range(128):
        gen_main_handler(op)
    dispatch_table('z_tab_main', main_labels, 'z_tab_main')
    for op in range(128, 256):
        gen_main_handler(op)

    # ---- CB
    for op in range(256):
        handler('cb_%02x' % op)
        gen_cb(op)
    # ---- ED
    handler('pre_ed')
    prefix_dispatch('tab_ed')
    dispatch_table('tab_ed', ['ed_%02x' % i for i in range(256)], 'tab_ed')
    for op in range(256):
        handler('ed_%02x' % op)
        gen_ed(op)
    # ---- DD / FD
    for mode, pre in (('IX', 'dd'), ('IY', 'fd')):
        handler('pre_%s' % pre)
        prefix_dispatch('tab_%s' % pre)
        dispatch_table('tab_%s' % pre, ['%s_%02x' % (pre, i) for i in range(256)],
                       'tab_%s' % pre)
        for op in range(256):
            handler('%s_%02x' % (pre, op))
            if op == 0xcb:
                # DDCB d op: d2 = IX+d, then dispatch on op (no R increment)
                ix_addr(mode, '%d2')
                prefix_dispatch('tab_%scb' % pre, rinc=False)
                dispatch_table('tab_%scb' % pre,
                               ['%scb_%02x' % (pre, i) for i in range(256)],
                               'tab_%scb' % pre)
            elif op in (0xdd, 0xfd, 0xed):
                # prefix chains: counted 4 tstates early (rare)
                ins('addq.w #4,%a1')
                ins('jmp op_%02x' % op)
            else:
                gen_main(op, mode, 4)
        for op in range(256):
            handler('%scb_%02x' % (pre, op))
            gen_xcb(op, mode)


def main():
    emit('| z80asm.S - generated by gen_z80asm.py, do not edit',
         '| The 68k Z80 core and ZX81 loop; see gen_z80asm.py and z80asm.txt.',
         '',
         '#ifdef Z80ASM_68000',
         '#define GETCCR(x) move.w %sr,x',
         '#else',
         '#define GETCCR(x) move.w %ccr,x',
         '#endif',
         '',
         '\t.text',
         '\t.even')
    emit(open(os.path.join(HERE, 'z80asm_loop.inc')).read())
    gen_all()
    # tables
    t = make_tables()
    emit('', '\t.data', '\t.even', 'z_tab:')
    for i in range(0, len(t), 16):
        ins('.byte ' + ','.join('0x%02x' % b for b in t[i:i + 16]))
    sys.stdout.write('\n'.join(out) + '\n')


if __name__ == '__main__':
    main()
