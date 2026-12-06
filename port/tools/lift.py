#!/usr/bin/env python3
"""
lift.py — V30MZ (x86-16) static lifter for the WSC native port.  v3

Runtime-exact near semantics: every block computes an entry delta
__d = runtime_ip - baked_entry_ip; all ip writes/pushes/near transfers
add __d and dispatch through the live CS (wsc_exec(c, (cs<<4)+ip)).
This matches real CPU behavior for author segments (e.g. 0x4FFF),
aligned banks, and cross-window entries alike. Lineage contexts are
used only to discover candidate roots statically.
"""
import argparse, json, os
from capstone import Cs, CS_ARCH_X86, CS_MODE_16
from capstone.x86 import X86_OP_REG, X86_OP_IMM, X86_OP_MEM, X86_REG_BP
import capstone.x86 as X

HERE = os.path.dirname(os.path.abspath(__file__))
# No default ROM path: callers must pass --rom (and usually --bios).
# Shipping a game filename here would encourage redistributing copyrighted dumps.
ROM_PATH = None
ROOTS_PATH = os.path.join(HERE, "lift_roots.json")
BIOS_ROOTS_PATH = os.path.join(HERE, "lift_bios_roots.json")
OUT_DIR = os.path.join(HERE, "../src/game/generated")

md = Cs(CS_ARCH_X86, CS_MODE_16)
md.detail = True

def _ids(names):
    return [getattr(X, "X86_INS_" + n) for n in names]

JCC = dict(zip(_ids(["JO","JNO","JB","JAE","JE","JNE","JBE","JA",
                     "JS","JNS","JP","JNP","JL","JGE","JLE","JG"]),
               [1,0,5,4,7,6,3,2,9,8,11,10,13,12,15,14]))
R16 = {X.X86_REG_AX:0, X.X86_REG_CX:1, X.X86_REG_DX:2, X.X86_REG_BX:3,
       X.X86_REG_SP:4, X.X86_REG_BP:5, X.X86_REG_SI:6, X.X86_REG_DI:7}
R8  = {X.X86_REG_AL:0, X.X86_REG_CL:1, X.X86_REG_DL:2, X.X86_REG_BL:3,
       X.X86_REG_AH:4, X.X86_REG_CH:5, X.X86_REG_DH:6, X.X86_REG_BH:7}
SEG = {X.X86_REG_ES:0, X.X86_REG_CS:1, X.X86_REG_SS:2, X.X86_REG_DS:3}
R16NAME = {0:"ax",1:"cx",2:"dx",3:"bx",4:"sp",5:"bp",6:"si",7:"di"}
SHIFTS = {"rol":0,"ror":1,"rcl":2,"rcr":3,"shl":4,"sal":4,"shr":5,"sar":6}
ALU = {"add":("+","add"), "or":("|","logic"), "and":("&","logic"),
       "xor":("^","logic"), "sub":("-","sub")}
STROPS = {"movsb":(0,0),"movsw":(0,1),"stosb":(1,0),"stosw":(1,1),
          "lodsb":(2,0),"lodsw":(2,1),"scasb":(3,0),"scasw":(3,1),
          "cmpsb":(4,0),"cmpsw":(4,1)}

# ---- V30MZ cycle model (extracted from Mednafen src/wswan/v30mz.cpp) ----
# Values replace the old "1 insn = 1 cycle" approximation.  int = fixed CLK;
# (mem, reg) = CLKM(m, c): the mem value when any operand is memory (modrm
# < 0xc0), the reg value otherwise.  Mednafen charges no separate effective-
# address cost — the CLKM pair covers it.  No per-shift-bit charge: the
# rotate/shift macros in v30mz-private.h contain no CLK.
CYC = {
    # ALU r/m,r / r,r/m / acc,imm + stack + segment
    0x00:(3,1),0x01:(3,1),0x02:(2,1),0x03:(2,1),0x04:1,0x05:1,0x06:2,0x07:3,
    0x08:(3,1),0x09:(3,1),0x0a:(2,1),0x0b:(2,1),0x0c:1,0x0d:1,0x0e:2,
    0x10:(3,1),0x11:(3,1),0x12:(2,1),0x13:(2,1),0x14:1,0x15:1,0x16:2,0x17:3,
    0x18:(3,1),0x19:(3,1),0x1a:(2,1),0x1b:(2,1),0x1c:1,0x1d:1,0x1e:2,0x1f:3,
    0x20:(3,1),0x21:(3,1),0x22:(2,1),0x23:(2,1),0x24:1,0x25:1,0x27:10,
    0x28:(3,1),0x29:(3,1),0x2a:(2,1),0x2b:(2,1),0x2c:1,0x2d:1,0x2f:10,
    0x30:(3,1),0x31:(3,1),0x32:(2,1),0x33:(2,1),0x34:1,0x35:1,0x37:9,
    0x38:(2,1),0x39:(2,1),0x3a:(2,1),0x3b:(2,1),0x3c:1,0x3d:1,0x3f:9,
    # inc/dec/push/pop r16
    **{o:1 for o in range(0x40, 0x60)},
    0x60:9, 0x61:8, 0x62:13,                       # pusha/popa/bound
    0x68:1, 0x69:(4,3), 0x6a:1, 0x6b:(4,3),        # push imm / 186 imul imm
    **{o:1 for o in range(0x70, 0x80)},            # jcc (same taken or not)
    0x80:(3,1),0x81:(3,1),0x82:(3,1),0x83:(3,1),   # ALU group imm
    0x84:(2,1),0x85:(2,1),0x86:(5,3),0x87:(5,3),   # test / xchg
    0x88:1,0x89:1,0x8a:1,0x8b:1,0x8c:1,0x8d:1,0x8e:(3,2),0x8f:(3,1),
    **{o:3 for o in range(0x90, 0x98)},            # nop / xchg ax,r
    0x98:1,0x99:1,0x9a:10,0x9b:0,                  # cbw/cwd/callf/wait
    0x9c:2,0x9d:3,0x9e:4,0x9f:2,                   # pushf/popf/sahf/lahf
    0xa0:1,0xa1:1,0xa2:1,0xa3:1,0xa8:1,0xa9:1,     # mov moffs / test acc
    **{o:1 for o in range(0xb0, 0xc0)},            # mov r,imm
    0xc0:(5,3),0xc1:(5,3),                         # shift group imm8
    0xc2:6,0xc3:6,0xc4:6,0xc5:6,0xc6:1,0xc7:1,     # ret/les/lds/mov imm
    0xc9:2,0xca:9,0xcb:8,                          # leave/retf
    0xcc:9,0xcd:10,0xcf:10,                        # int3/int/iret (pushf +2 in wsc_do_int)
    0xd0:(5,3),0xd1:(5,3),0xd2:(5,3),0xd3:(5,3),   # shift group (no per-bit)
    0xd4:17,0xd5:6,0xd7:5,                         # aam/aad/xlat
    0xe4:6,0xe5:6,0xe6:6,0xe7:6,                   # in/out imm8
    0xe8:5,0xe9:4,0xea:7,0xeb:4,                   # call/jmp family
    0xec:6,0xed:6,0xee:6,0xef:6,                   # in/out dx
    0xf4:0,0xf5:4,                                 # hlt/cmc
    0xf8:4,0xf9:4,0xfa:4,0xfb:4,0xfc:4,0xfd:4,     # flag ops
    0xfe:(3,1),                                    # inc/dec group
}
GRP_F6 = {0:(2,1),1:(2,1),2:(3,1),3:(3,1),4:(4,3),5:(4,3),6:(16,15),7:(18,17)}
GRP_F7 = {0:(2,1),1:(2,1),2:(3,1),3:(3,1),4:(4,3),5:(4,3),6:(24,23),7:(25,24)}
GRP_FF = {0:(3,1),1:(3,1),2:(6,5),3:(12,1),4:(5,4),5:(10,1),6:(2,1),7:(2,1)}
_PREFIX_BYTES = (0xF0, 0xF2, 0xF3, 0x26, 0x2E, 0x36, 0x3E, 0x64, 0x65, 0x66, 0x67)

DEFAULT_BANK0 = 7

def signed32(v):
    v &= 0xFFFFFFFF
    return v - 0x100000000 if v >= 0x80000000 else v

class Emitter:
    def mem_op(self, insn, op):
        m = op.mem
        parts = []
        if m.base:  parts.append("c->" + R16NAME[R16[m.base]])
        if m.index: parts.append("c->" + R16NAME[R16[m.index]])
        if m.disp:  parts.append("0x%x" % (m.disp & 0xFFFF))
        ea = "(uint16_t)(" + ("+".join(parts) if parts else "0") + ")"
        if m.segment and m.segment in SEG: sidx = SEG[m.segment]
        elif m.base == X86_REG_BP:         sidx = 2
        else:                              sidx = 3
        return sidx, ea

    def src(self, insn, op, w):
        if op.type == X86_OP_IMM:
            return "0x%x" % (op.imm & (0xFFFF if w else 0xFF))
        if op.type == X86_OP_REG:
            if op.reg in R16: return "wsc_rw(c,%d)" % R16[op.reg]
            if op.reg in R8:  return "wsc_rb(c,%d)" % R8[op.reg]
            if op.reg in SEG: return "wsc_sg(c,%d)" % SEG[op.reg]
            raise ValueError("reg %d" % op.reg)
        sidx, ea = self.mem_op(insn, op)
        return ("wsc_mr16(c,%d,%s)" if w else "wsc_mr8(c,%d,%s)") % (sidx, ea)

    def dst_write(self, insn, op, w, val):
        if op.type == X86_OP_REG:
            if op.reg in R16: return "wsc_ww(c,%d,%s);" % (R16[op.reg], val)
            if op.reg in R8:  return "wsc_wb(c,%d,(uint8_t)%s);" % (R8[op.reg], val)
            if op.reg in SEG: return "wsc_ws(c,%d,%s);" % (SEG[op.reg], val)
            raise ValueError("reg")
        sidx, ea = self.mem_op(insn, op)
        return ("wsc_mw16(c,%d,%s,%s);" if w else "wsc_mw8(c,%d,%s,(uint8_t)%s);") % (sidx, ea, val)

EM = Emitter()

def width_of(insn):
    # Port addresses and shift counts have independent operand widths.
    op = insn.operands[1] if insn.mnemonic.removeprefix("lock ") == "out" else insn.operands[0]
    if op.size not in (1, 2):
        raise ValueError("unsupported operand width: %s %s" % (insn.mnemonic, insn.op_str))
    return int(op.size == 2)

BIOS_KEY_BASE = 0x02000000      # block-key space for the console boot ROM

class Lifter:
    def __init__(self, rom):
        self.rom = rom
        self.mask = (len(rom) >> 16) - 1
        self.bios = b""
        self.blocks = {}
        self.ctx = {}             # rom -> (seg, base_phys, base_rom) lineage (root discovery only)
        self.todo = []
        self.unsupported = []

    def set_bios(self, bios):
        self.bios = bios
        self.bios_roots = [(len(bios) - 0x10) & (len(bios) - 1)]   # reset @0xFFF0/0x1FF0 mirror
        # V30 reset: CS=0xFFFF, IP=0 -> phys 0xFFFF0; BIOS authored on 0xF000 base
        self.todo.append((BIOS_KEY_BASE + self.bios_roots[0], 0xFFFF, 0xFFFF0, BIOS_KEY_BASE))

    def img_read(self, key, n=16):
        if key >= BIOS_KEY_BASE:
            off = (key - BIOS_KEY_BASE) & (len(self.bios) - 1)
            return self.bios[off:off + n]
        return self.rom[key:key + n]

    def disasm_at(self, r, base_off):
        """Disasm at r; on failure retry without a leading 0xF0 LOCK byte.
        V30MZ treats LOCK as a plain ignorable prefix where x86 forbids it
        (e.g. `lock jmp` appears in Digimon BS title code)."""
        b = self.img_read(r)
        insns = list(md.disasm(b, base_off))
        if insns:
            return insns
        i = 0
        while i < len(b) and b[i] in (0xF0, 0xF2, 0xF3):
            i += 1
        if i:
            return list(md.disasm(b[i:], base_off + i))
        return []

    def rom_of_phys(self, phys):
        slot = (phys >> 16) & 0xF
        if slot <= 1:
            return None
        if slot == 0xF and self.bios:
            return BIOS_KEY_BASE + (phys & (len(self.bios) - 1))
        if slot == 2 or slot == 3:
            bank = 0               # unknowable statically; runtime handles
        else:
            bank = ((DEFAULT_BANK0 << 4) | slot) & self.mask
        return (bank << 16) | (phys & 0xFFFF)

    def push_root(self, rom, seg, base_phys, base_rom):
        in_range = (0 <= rom < len(self.rom)) or \
                   (rom >= BIOS_KEY_BASE and rom - BIOS_KEY_BASE < len(self.bios))
        if rom is not None and in_range:
            self.todo.append((rom, seg, base_phys, base_rom))

    def near_target(self, insn, r, ctx):
        seg, base_phys, base_rom = ctx
        disp = signed32(insn.operands[0].imm) - (insn.address + insn.size)
        true_next = (r - base_rom) + insn.size
        target_off = (true_next + disp) & 0xFFFF
        trom = base_rom + target_off
        return target_off, trom

    def cycle_cost(self, insn):
        """Static V30MZ cycle charge for one instruction, or None when the
        emit itself must charge dynamically (loop family, into, strings)."""
        mm = insn.mnemonic
        if mm.startswith("lock "):
            mm = mm[5:]
        if mm.split()[-1] in STROPS:            # rep movsw et al: helper-side
            return None
        ob = insn.bytes
        i = 0
        while i < len(ob) and ob[i] in _PREFIX_BYTES:
            i += 1
        if i >= len(ob):
            return 1
        op = ob[i]
        if op in (0xE0, 0xE1, 0xE2, 0xE3, 0xCE):   # loop*/jcxz/into: dynamic
            return None
        mem_hit = any(o.type == X86_OP_MEM for o in insn.operands)
        if op in (0xF6, 0xF7, 0xFF):
            tbl = {0xF6: GRP_F6, 0xF7: GRP_F7, 0xFF: GRP_FF}[op]
            sub = ((ob[i + 1] >> 3) & 7) if i + 1 < len(ob) else 0
            v = tbl.get(sub, (2, 1))
            return v[0] if mem_hit else v[1]
        v = CYC.get(op)
        if v is None:
            return 10
        return v[0] if mem_hit and isinstance(v, tuple) else \
               v[1] if isinstance(v, tuple) else v

    def lift_block(self, root, ctx):
        seg, base_phys, base_rom = ctx
        if base_rom is None:
            base_rom = root & 0xFFFF0000
        ctx = (seg, base_phys, base_rom)
        lines = []
        self.blocks[root] = lines
        self.ctx[root] = ctx
        entry_off = (root - base_rom) & 0xFFFF
        lines.append("    const uint16_t __d = (uint16_t)(c->ip - 0x%x);" % entry_off)
        r = root
        while True:
            if r != root and r in self.blocks:
                merge_off = (r - base_rom) & 0xFFFF
                lines.append("    c->ip = (uint16_t)(0x%x + __d); wsc_exec(c, ((uint32_t)c->cs<<4)+c->ip); return;"
                             % merge_off)
                return
            # lineage-true offset base: for author segments (e.g. base 0x74FFF0)
            # this differs from r & 0xFFFF by the segment's low-nibble skew
            base_off = (r - base_rom) & 0xFFFF
            insns = self.disasm_at(r, base_off)
            if not insns:
                lines.append('    wsc_park_report("decode-fail", 0x%x); c->halted = 3; return;' % r)
                self.unsupported.append(("decode", r))
                return
            insn = insns[0]
            true_off = (r - base_rom) & 0xFFFF
            cyc = self.cycle_cost(insn)
            if cyc is None:
                lines.append("    c->ip = (uint16_t)(0x%x + __d); /* %s %s */"
                             % (true_off, insn.mnemonic, insn.op_str))
            else:
                lines.append("    c->ip = (uint16_t)(0x%x + __d); c->icount += %d; /* %s %s */"
                             % (true_off, cyc, insn.mnemonic, insn.op_str))
            if self.emit_insn(insn, r, ctx, lines):
                return
            r += insn.size

    def emit_insn(self, insn, r, ctx, lines):
        seg, base_phys, base_rom = ctx
        ops, m, iid, L = insn.operands, insn.mnemonic, insn.id, lines.append
        if m.startswith("lock "):        # capstone merges F0 into the mnemonic
            m = m[5:]
        XFER = "((uint32_t)c->cs<<4)+c->ip"

        def root_from_off(off):
            trom = base_rom + off
            if 0 <= trom < len(self.rom):
                self.push_root(trom, seg, base_phys, base_rom)
            return trom

        # ---- control flow ----
        if iid in JCC:
            toff, trom = self.near_target(insn, r, ctx)
            root_from_off(toff)
            L("    if (wsc_cond(c,%d)) { c->ip = (uint16_t)(0x%x + __d); wsc_exec(c, %s); return; }"
              % (JCC[iid], toff, XFER))
            return False
        if m in ("jmp", "ljmp"):
            if ops and ops[0].type == X86_OP_IMM:
                if len(ops) > 1:                      # far: seg, off
                    fseg = ops[0].imm & 0xFFFF; foff = ops[1].imm & 0xFFFF
                    phys = ((fseg << 4) + foff) & 0xFFFFF
                    trom = self.rom_of_phys(phys)
                    if trom is not None:
                        self.push_root(trom, fseg, (fseg << 4) & 0xFFFFF,
                                       self.rom_of_phys((fseg << 4) & 0xFFFFF))
                    L("    c->cs = 0x%x; c->ip = 0x%x; wsc_exec(c, 0x%x); return;" % (fseg, foff, phys))
                else:
                    toff, trom = self.near_target(insn, r, ctx)
                    root_from_off(toff)
                    L("    c->ip = (uint16_t)(0x%x + __d); wsc_exec(c, %s); return;" % (toff, XFER))
                return True
            if ops[0].type == X86_OP_REG:
                L("    c->ip = %s; wsc_exec(c, %s); return;" % (EM.src(insn, ops[0], 1), XFER))
            elif m == "ljmp":
                # far indirect (FF /5): off at [ea], seg at [ea+2]
                sidx, ea = EM.mem_op(insn, ops[0])
                L("    { uint16_t o = wsc_mr16(c,%d,%s), s = wsc_mr16(c,%d,(uint16_t)(%s+2));"
                  " c->cs = s; c->ip = o; wsc_exec(c, ((uint32_t)s<<4)+o); } return;" % (sidx, ea, sidx, ea))
            else:
                # near indirect jmp (FF /4): load IP only, keep CS
                # (bug #6: was emitted as far jmp — the BIOS state machine
                #  `jmp word ptr [bx]` at 0x19bb jumped to 01cc:01bd garbage)
                sidx, ea = EM.mem_op(insn, ops[0])
                L("    c->ip = wsc_mr16(c,%d,%s); wsc_exec(c, %s); return;" % (sidx, ea, XFER))
            return True
        if m in ("call", "lcall"):
            ret_off = ((r - base_rom) + insn.size) & 0xFFFF
            if ops and ops[0].type == X86_OP_IMM:
                if len(ops) > 1:                      # far call: seg, off
                    fseg = ops[0].imm & 0xFFFF; foff = ops[1].imm & 0xFFFF
                    phys = ((fseg << 4) + foff) & 0xFFFFF
                    trom = self.rom_of_phys(phys)
                    if trom is not None:
                        self.push_root(trom, fseg, (fseg << 4) & 0xFFFFF,
                                       self.rom_of_phys((fseg << 4) & 0xFFFFF))
                    L("    wsc_push16(c, c->cs); wsc_push16(c, (uint16_t)(0x%x + __d));"
                      " c->cs = 0x%x; c->ip = 0x%x; wsc_exec(c, 0x%x); return;"
                      % (ret_off, fseg, foff, phys))
                    root_from_off(ret_off)
                else:
                    toff, trom = self.near_target(insn, r, ctx)
                    root_from_off(toff)
                    root_from_off(ret_off)
                    L("    wsc_push16(c, (uint16_t)(0x%x + __d)); c->ip = (uint16_t)(0x%x + __d);"
                      " wsc_exec(c, %s); return;" % (ret_off, toff, XFER))
                return True
            root_from_off(ret_off)
            if m == "lcall" and ops[0].type == X86_OP_MEM:
                # far indirect: off at [ea], seg at [ea+2]; x86 pushes CS then IP
                sidx, ea = EM.mem_op(insn, ops[0])
                L("    wsc_push16(c, c->cs); wsc_push16(c, (uint16_t)(0x%x + __d));" % ret_off)
                L("    { uint16_t o = wsc_mr16(c,%d,%s), s2 = wsc_mr16(c,%d,(uint16_t)(%s+2));"
                  " c->cs = s2; c->ip = o; wsc_exec(c, ((uint32_t)s2<<4)+o); } return;" % (sidx, ea, sidx, ea))
                return True
            L("    wsc_push16(c, (uint16_t)(0x%x + __d));" % ret_off)
            if ops[0].type == X86_OP_REG:
                L("    c->ip = %s; wsc_exec(c, %s); return;" % (EM.src(insn, ops[0], 1), XFER))
            else:
                sidx, ea = EM.mem_op(insn, ops[0])
                L("    c->ip = wsc_mr16(c,%d,%s); wsc_exec(c, %s); return;" % (sidx, ea, XFER))
            return True
        if m == "ret":
            extra = (ops[0].imm & 0xFFFF) if ops and ops[0].type == X86_OP_IMM else 0
            L("    { uint16_t o = wsc_pop16(c); c->sp += %d; c->ip = o; wsc_exec(c, %s); } return;"
              % (extra, XFER))
            return True
        if m in ("retf", "lret"):
            extra = (ops[0].imm & 0xFFFF) if ops and ops[0].type == X86_OP_IMM else 0
            L("    { uint16_t o = wsc_pop16(c), s = wsc_pop16(c); c->sp += %d;"
              " c->cs = s; c->ip = o; wsc_exec(c, ((uint32_t)s<<4)+o); } return;" % extra)
            return True
        if m in ("iret", "iretw"):
            L("    { uint16_t ip_ = wsc_pop16(c), cs_ = wsc_pop16(c), fl = wsc_pop16(c);"
              " wsc_set_flags(c, fl); c->cs = cs_; c->ip = ip_; wsc_exec(c, ((uint32_t)cs_<<4)+ip_); } return;")
            return True
        if m in ("int", "int3"):
            n = 3 if m == "int3" else (ops[0].imm & 0xFF)
            L("    wsc_do_int(c, %d); return;" % n)
            return True
        if m == "into":
            L("    if (c->flags & WSC_F_OF) { c->icount += 13; wsc_do_int(c, 4); return; }"
              " c->icount += 6;")
            return False
        if m == "hlt":
            # park with IP already past the hlt: on wake the dispatcher
            # re-enters at the instruction AFTER hlt — otherwise a block
            # like `sti; hlt; cmp` restarts at its head and parks forever,
            # never executing the code following the hlt (bug #8)
            hoff = (r - base_rom) & 0xFFFF
            L("    c->ip = (uint16_t)(0x%x + __d + 1); c->halted = 2; return;"
              % hoff)
            return True
        if m == "loop":
            toff, trom = self.near_target(insn, r, ctx)
            root_from_off(toff)
            L("    c->cx = (uint16_t)(c->cx - 1); c->icount += (c->cx) ? 5 : 2;")
            L("    if (c->cx) { c->ip = (uint16_t)(0x%x + __d);"
              " wsc_exec(c, %s); return; }" % (toff, XFER))
            return False
        if m in ("loope", "loopne"):
            toff, trom = self.near_target(insn, r, ctx)
            root_from_off(toff)
            zc = "" if m == "loope" else "!"
            L("    c->cx = (uint16_t)(c->cx - 1);"
              " c->icount += (c->cx && %s(c->flags & WSC_F_ZF)) ? 6 : 3;" % zc)
            L("    if (c->cx && %s(c->flags & WSC_F_ZF))"
              " { c->ip = (uint16_t)(0x%x + __d); wsc_exec(c, %s); return; }" % (zc, toff, XFER))
            return False
        if m == "jcxz":
            toff, trom = self.near_target(insn, r, ctx)
            root_from_off(toff)
            L("    c->icount += (c->cx) ? 1 : 4;")
            L("    if (!c->cx) { c->ip = (uint16_t)(0x%x + __d); wsc_exec(c, %s); return; }" % (toff, XFER))
            return False

        # ---- data movement ----
        if m == "mov":
            w = width_of(insn)
            if ops[0].type == X86_OP_REG and ops[0].reg in SEG: w = 1
            L("    " + EM.dst_write(insn, ops[0], w, EM.src(insn, ops[1], w)))
            return False
        if m == "xchg":
            w = width_of(insn)
            L("    { uint16_t t = %s; %s %s }" %
              (EM.src(insn, ops[0], w),
               EM.dst_write(insn, ops[0], w, EM.src(insn, ops[1], w)).rstrip(';') + ';',
               EM.dst_write(insn, ops[1], w, "t")))
            return False
        if m == "lea":
            sidx, ea = EM.mem_op(insn, ops[1])
            L("    " + EM.dst_write(insn, ops[0], 1, ea))
            return False
        if m == "push":
            L("    wsc_push16(c, %s);" % EM.src(insn, ops[0], 1))
            return False
        if m == "pop":
            if ops[0].type == X86_OP_REG and ops[0].reg in SEG:
                L("    wsc_ws(c,%d,wsc_pop16(c));" % SEG[ops[0].reg])
            else:
                L("    " + EM.dst_write(insn, ops[0], 1, "wsc_pop16(c)"))
            return False
        if m in ("pusha", "pushaw"):
            L("    { uint16_t osp = c->sp; wsc_push16(c,c->ax); wsc_push16(c,c->cx);"
              " wsc_push16(c,c->dx); wsc_push16(c,c->bx); wsc_push16(c,osp);"
              " wsc_push16(c,c->bp); wsc_push16(c,c->si); wsc_push16(c,c->di); }")
            return False
        if m in ("popa", "popaw"):
            L("    { c->di=wsc_pop16(c); c->si=wsc_pop16(c); c->bp=wsc_pop16(c); (void)wsc_pop16(c);"
              " c->bx=wsc_pop16(c); c->dx=wsc_pop16(c); c->cx=wsc_pop16(c); c->ax=wsc_pop16(c); }")
            return False
        if m in ("les", "lds"):
            sidx, ea = EM.mem_op(insn, ops[1])
            L("    { %s wsc_ws(c,%d,wsc_mr16(c,%d,(uint16_t)(%s+2))); }" %
              (EM.dst_write(insn, ops[0], 1, "wsc_mr16(c,%d,%s)" % (sidx, ea)).rstrip(';') + ';',
               0 if m == "les" else 3, sidx, ea))
            return False

        # ---- ALU ----
        if m in ALU:
            sym, kind = ALU[m]
            w = width_of(insn)
            a = EM.src(insn, ops[0], w)
            b = EM.src(insn, ops[1], w)
            cast = "(uint16_t)" if w else "(uint8_t)"
            expr = "%s(%s %s %s)" % (cast, a, sym, b)
            if kind == "add":
                L("    { uint32_t A=%s,B=%s,R=%s; %s wsc_f_add(c,A,B,0,R,%d); }" %
                  (a, b, expr, EM.dst_write(insn, ops[0], w, "R").rstrip(';') + ';', w))
            elif kind == "sub":
                L("    { uint32_t A=%s,B=%s,R=%s; %s wsc_f_sub(c,A,B,0,R,%d); }" %
                  (a, b, expr, EM.dst_write(insn, ops[0], w, "R").rstrip(';') + ';', w))
            else:
                L("    { uint32_t R=%s; %s wsc_f_logic(c,R,%d); }" %
                  (expr, EM.dst_write(insn, ops[0], w, "R").rstrip(';') + ';', w))
            return False
        if m == "cmp":
            w = width_of(insn)
            L("    { uint32_t A=%s,B=%s; wsc_f_sub(c,A,B,0,A-B,%d); }" %
              (EM.src(insn, ops[0], w), EM.src(insn, ops[1], w), w))
            return False
        if m == "test":
            w = width_of(insn)
            L("    { uint32_t A=%s,B=%s; wsc_f_logic(c,A&B,%d); }" %
              (EM.src(insn, ops[0], w), EM.src(insn, ops[1], w), w))
            return False
        if m in ("adc", "sbb"):
            w = width_of(insn)
            sym = "+" if m == "adc" else "-"
            cin = "(uint32_t)((c->flags & WSC_F_CF)?1:0)"
            a = EM.src(insn, ops[0], w); b = EM.src(insn, ops[1], w)
            cast = "(uint16_t)" if w else "(uint8_t)"
            fn = "wsc_f_add" if m == "adc" else "wsc_f_sub"
            L("    { uint32_t A=%s,B=%s,C=%s,R=(uint32_t)(%s(A %s B %s C));"
              " %s %s(c,A,B,C,R,%d); }" %
              (a, b, cin, cast, sym, sym,
               EM.dst_write(insn, ops[0], w, "R").rstrip(';') + ';', fn, w))
            return False
        if m in ("inc", "dec"):
            w = width_of(insn)
            sym = "+" if m == "inc" else "-"
            cast = "(uint16_t)" if w else "(uint8_t)"
            a = EM.src(insn, ops[0], w)
            L("    { uint32_t R=%s(%s %s 1); %s wsc_f_incdec(c,R,%d); }" %
              (cast, a, sym, EM.dst_write(insn, ops[0], w, "R").rstrip(';') + ';', w))
            return False
        if m == "neg":
            w = width_of(insn)
            a = EM.src(insn, ops[0], w)
            L("    { uint32_t B=%s,R=(uint32_t)(0-B); %s wsc_f_sub(c,0,B,0,R,%d); }" %
              (a, EM.dst_write(insn, ops[0], w, "R").rstrip(';') + ';', w))
            return False
        if m == "not":
            w = width_of(insn)
            mask = "0xFFFF" if w else "0xFF"
            L("    " + EM.dst_write(insn, ops[0], w, "(~%s & %s)" % (EM.src(insn, ops[0], w), mask)))
            return False
        if m in SHIFTS:
            w = width_of(insn)
            v = EM.src(insn, ops[0], w)
            cnt = "0x%x" % (ops[1].imm & 0xFF) if (len(ops) > 1 and ops[1].type == X86_OP_IMM) else "wsc_rb(c,1)"
            L("    { uint16_t R = wsc_shift(c,%d,%s,%s,%d); %s }" %
              (SHIFTS[m], v, cnt, w, EM.dst_write(insn, ops[0], w, "R").rstrip(';') + ';'))
            return False
        if m in ("mul", "imul", "div", "idiv"):
            w = width_of(insn)
            b = EM.src(insn, ops[0], w)
            if m in ("mul", "imul"):
                L("    wsc_%s(c, c->ax, %s, %d);" % (m, b, w))
            else:
                L("    wsc_%s(c, %s, %d);" % (m, b, w))
            return False
        if m in ("cbw", "cwde"):     # capstone names 0x98 'cwde' even in 16-bit
            L("    c->ax = (uint16_t)(int16_t)(int8_t)wsc_rb(c,0);")
            return False
        if m in ("cwd", "cdq"):
            L("    c->dx = (c->ax & 0x8000) ? 0xFFFF : 0;")
            return False
        if m == "in":
            w = width_of(insn)
            if ops[1].type == X86_OP_IMM:
                port = "0x%x" % (ops[1].imm & 0xFF)
                port2 = "0x%x" % ((ops[1].imm + 1) & 0xFF)
            else:
                port = "c->dx"; port2 = "(uint16_t)(c->dx+1)"
            if w:
                L("    c->ax = (uint16_t)(wsc_io_read(c->mem,%s) | (wsc_io_read(c->mem,%s)<<8));" % (port, port2))
            else:
                L("    wsc_wb(c,0,wsc_io_read(c->mem,%s));" % port)
            return False
        if m == "out":
            w = width_of(insn)
            if ops[0].type == X86_OP_IMM:
                port = "0x%x" % (ops[0].imm & 0xFF)
                port2 = "0x%x" % ((ops[0].imm + 1) & 0xFF)
            else:
                port = "c->dx"; port2 = "(uint16_t)(c->dx+1)"
            L("    wsc_io_write(c->mem,%s,wsc_rb(c,0));" % port)
            if w:
                L("    wsc_io_write(c->mem,%s,wsc_rb(c,4));" % port2)
            return False
        if m == "stc":  L("    c->flags |= WSC_F_CF;");  return False
        if m == "clc":  L("    c->flags &= ~WSC_F_CF;"); return False
        if m == "cmc":  L("    c->flags ^= WSC_F_CF;");  return False
        if m == "cli":  L("    c->flags &= ~WSC_F_IF;"); return False
        if m == "sti":  L("    c->flags |= WSC_F_IF;");  return False
        if m == "cld":  L("    c->flags &= ~WSC_F_DF;"); return False
        if m == "std":  L("    c->flags |= WSC_F_DF;");  return False
        if m == "sahf":
            L("    c->flags = (c->flags & ~0xD5u) | (wsc_rb(c,4) & 0xD5u);")
            return False
        if m == "lahf":
            L("    wsc_wb(c,4,(uint8_t)((c->flags & 0xD5u) | 0x02u));")
            return False
        if m in ("pushf", "pushfw"):
            L("    wsc_push16(c, wsc_get_flags(c));")
            return False
        if m in ("popf", "popfw"):
            L("    wsc_set_flags(c, wsc_pop16(c));")
            return False
        if m in STROPS or any(m == pfx + " " + s for pfx in ("rep", "repe", "repne") for s in STROPS):
            mm = m.split()[-1]
            op, w = STROPS[mm]
            rep, sidx = 0, 3
            if m.startswith("repne"): rep = 3
            elif m.startswith("rep"):  rep = 1
            for p in insn.prefix:
                if   p == X.X86_PREFIX_ES: sidx = 0
                elif p == X.X86_PREFIX_CS: sidx = 1
                elif p == X.X86_PREFIX_SS: sidx = 2
            L("    wsc_rep_str(c, %d, %d, %d, %d);" % (op, sidx, w, rep))
            return False
        if m in ("xlat", "xlatb"):
            sidx = 3
            for p in insn.prefix:
                if p == X.X86_PREFIX_ES: sidx = 0
            L("    wsc_wb(c,0,wsc_mr8(c,%d,(uint16_t)(c->bx+wsc_rb(c,0))));" % sidx)
            return False
        if m in ("daa", "das", "aaa", "aas"):
            L("    wsc_wb(c,0,wsc_bcd(c,%d,wsc_rb(c,0)));" % {"daa":0,"das":1,"aaa":2,"aas":3}[m])
            return False
        if m == "aam":
            L("    wsc_aam(c,%d);" % (ops[0].imm & 0xFF if ops else 10))
            return False
        if m == "aad":
            L("    wsc_aad(c,%d);" % (ops[0].imm & 0xFF if ops else 10))
            return False
        if m == "leave":                       # mov sp,bp ; pop bp
            L("    c->sp = c->bp; c->bp = wsc_pop16(c);")
            return False
        if m in ("nop", "wait", "lock", "fwait"):
            return False

        self.unsupported.append((m, r))
        L('    wsc_park_report("%s", 0x%x); c->halted = 3; return;' % (m, r))
        return True

    def run(self, seeds):
        self.todo.extend(list(seeds))     # extend: keep BIOS reset root from set_bios
        while self.todo:
            rom, seg, bphys, brom = self.todo.pop()
            if rom in self.blocks:
                continue
            try:
                self.lift_block(rom, (seg, bphys, brom))
            except Exception as e:
                # data-as-code (bulk BIOS roots) can hit undecodable operand
                # shapes — park that block instead of aborting the whole lift
                self.blocks[rom] = [
                    "    /* lift-error: %s */ c->halted = 3; return;" % e]
                self.ctx[rom] = (seg, bphys, brom)
                self.unsupported.append(("lift-error", rom))
        return self.blocks

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--rom", required=True, help="path to your .wsc dump")
    ap.add_argument("--bios", default=None,
                    help="path to your WSC boot ROM dump (8 KiB); lifted natively when present")
    ap.add_argument("--add-miss", default="recomp_miss.log")
    args = ap.parse_args()

    rom = open(args.rom, "rb").read()
    lifter = Lifter(rom)
    if args.bios and os.path.exists(args.bios):
        lifter.set_bios(open(args.bios, "rb").read())
        print("bios: %d bytes — console boot ROM lifted natively" % len(lifter.bios))
    elif args.bios:
        raise SystemExit("BIOS path not found: %s" % args.bios)

    if os.path.exists(ROOTS_PATH):
        roots = json.load(open(ROOTS_PATH))
    else:
        roots = [[0x74FFF0, 0x4FFF, 0x4FFF0, 0x74FFF0]]
    if os.path.exists(BIOS_ROOTS_PATH):
        for boff in json.load(open(BIOS_ROOTS_PATH)):
            if boff not in lifter.bios_roots:
                lifter.bios_roots.append(boff)

    if os.path.exists(args.add_miss):
        added = 0
        for line in open(args.add_miss):
            parts = line.split()
            if not parts: continue
            i = int(parts[0], 16)
            phys = int(parts[1], 16) if len(parts) > 1 else None
            if i >= 0x02000000:
                # BIOS id: re-root inside the boot ROM image (lineage 0xFFFF)
                boff = i - 0x02000000
                if boff < len(lifter.bios) and boff not in lifter.bios_roots:
                    lifter.bios_roots.append(boff)
                    added += 1
            elif i >= 0x01000000:
                off = i - 0x01000000
                if off < len(rom) and not any(x[0] == off for x in roots):
                    if phys is not None and phys >= 0x40000:
                        seg = (phys & 0xF0000) >> 4
                        bphys = (phys & 0xF0000)
                        brom = off - (phys & 0xFFFF)
                    else:
                        seg, bphys, brom = 0x2000, 0x20000, off & 0xFFFF0000
                    roots.append([off, seg, bphys, brom])
                    added += 1
            else:
                print("!! RAM/SRAM execution miss id=0x%08x" % i)
        os.remove(args.add_miss)
        print("roots +%d from miss log -> %d total" % (added, len(roots)))
    json.dump(roots, open(ROOTS_PATH, "w"))
    json.dump(sorted(set(lifter.bios_roots)), open(BIOS_ROOTS_PATH, "w"))
    for boff in lifter.bios_roots:
        lifter.todo.append((BIOS_KEY_BASE + boff, 0xFFFF, 0xFFFF0, BIOS_KEY_BASE))

    blocks = lifter.run([tuple(x) for x in roots])

    os.makedirs(OUT_DIR, exist_ok=True)
    with open(os.path.join(OUT_DIR, "gen_blocks.c"), "w") as f, \
         open(os.path.join(OUT_DIR, "gen_blocks.h"), "w") as h:
        f.write("/* generated by tools/lift.py v3 — do not edit */\n")
        f.write('#include "../../recomp/wsc_rt.h"\n\n')
        h.write("/* generated by tools/lift.py v3 — do not edit */\n")
        h.write('#include "../../recomp/wsc_rt.h"\n\n')
        for off in sorted(blocks):
            name = "b_%06x" % off
            h.write("void %s(WscCpu *c);\n" % name)
            f.write("/* rom 0x%06X */\nvoid %s(WscCpu *c) {\n" % (off, name))
            f.write("\n".join(blocks[off]))
            f.write("\n}\n\n")
    with open(os.path.join(OUT_DIR, "gen_registry.c"), "w") as f:
        f.write("/* generated by tools/lift.py v3 — do not edit */\n")
        f.write('#include "../../recomp/wsc_rt.h"\n#include "gen_blocks.h"\n\n')
        f.write("WscBlockFn wsc_block_lookup(uint32_t id) {\n    switch (id) {\n")
        for off in sorted(blocks):
            f.write("    case 0x%08x: return b_%06x;\n" %
                    (off if off >= BIOS_KEY_BASE else 0x01000000 + off, off))
        f.write("    default: return 0;\n    }\n}\n")

    print("lifted %d blocks (%d roots), unsupported=%d" %
          (len(blocks), len(roots), len(lifter.unsupported)))
    for m, r in lifter.unsupported[:15]:
        print("  unsupported: %s @rom 0x%x" % (m, r))

if __name__ == "__main__":
    main()
