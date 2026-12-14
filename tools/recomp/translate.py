"""ARMv5TE / Thumb (ARM946E-S) instruction decoder that emits C for the EggOfTime runtime.

Each game function becomes one C function `void f_<module>_<addr>(CPU *cpu)`. Register state lives
in `cpu`; memory goes through rt_* accessors. See DESIGN.md for the control-flow model.
"""

from dataclasses import dataclass, field

COND = ["EQ", "NE", "CS", "CC", "MI", "PL", "VS", "VC", "HI", "LS", "GE", "LT", "GT", "LE", "AL", "NV"]
DP_NAMES = ["AND", "EOR", "SUB", "RSB", "ADD", "ADC", "SBC", "RSC", "TST", "TEQ", "CMP", "CMN", "ORR", "MOV", "BIC", "MVN"]
LOGICAL = {0, 1, 8, 9, 12, 13, 14, 15}
NO_WRITE = {8, 9, 10, 11}

SHIFT_LSL, SHIFT_LSR, SHIFT_ASR, SHIFT_ROR, SHIFT_RRX = range(5)
SHIFT_FN = ["lsl", "lsr", "asr", "ror"]

FN, FZ, FC, FV = 1, 2, 4, 8
FALL = FN | FZ | FC | FV
# Flags read by each ARM condition code (0..15).
COND_READS = [
    FZ, FZ,                 # EQ, NE
    FC, FC,                 # CS, CC
    FN, FN,                 # MI, PL
    FV, FV,                 # VS, VC
    FC | FZ, FC | FZ,       # HI, LS
    FN | FV, FN | FV,       # GE, LT
    FZ | FN | FV, FZ | FN | FV,  # GT, LE
    0, 0,                   # AL, NV
]


def sext(v, bits):
    m = 1 << (bits - 1)
    return (v & (m - 1)) - (v & m)


def h(v):
    return f"0x{v & 0xFFFFFFFF:08x}u"


@dataclass
class Decoded:
    addr: int
    size: int
    lines: list
    falls: bool = True  # execution may continue at addr + size
    local_targets: list = field(default_factory=list)
    computed: bool = False  # contains an intra-function computed jump (needs the dispatch switch)
    switch_targets: list = field(default_factory=list)  # resolved jump-table targets
    unimpl: bool = False
    cond: int = 14
    reads_flags: int = 0
    writes_flags: int = 0
    is_barrier: bool = False
    is_branch: bool = False
    modifies_lr: bool = False
    exits_outside: bool = False
    pure_ret_lr: bool = False


class FunctionTranslator:
    """Translates one function (or one extra entry copy of it)."""

    def __init__(self, ctx, func, entry=None, any_name=None):
        self.ctx = ctx  # Recompiler: resolves calls/branches and literal reads
        self.f = func
        self.entry = entry if entry is not None else func.addr
        # Whole-module mode (hand-written code copied at run time): one C function with every
        # instruction as an entry, `void any_name(CPU *cpu, uint32_t entry)`.
        self.any_name = any_name
        self.thumb = func.thumb
        self.labels = set()
        # Addresses where a saved thread can be resumed (save states): call return sites, poll targets, SWI/WFI, MSR.
        self.resume_sites = set()
        self.has_dispatch = False
        self.unimpl = 0
        self._cur_d = None
        self._count_unimpl = True
        self.is_pure_leaf = False

    # ---------------- helpers ----------------
    def in_func(self, a):
        return self.f.addr <= a < self.f.end

    def reg(self, n, pc):
        return h(pc) if n == 15 else f"R[{n}]"

    def u16(self, a):
        return self.f.module.u16(a)

    def u32(self, a):
        return self.f.module.u32(a)

    # Branch / call emission. `target` already has the Thumb bit stripped; `thumb` is the target mode.
    def branch(self, addr, target, link, ret, backward_poll=True, same_mode=True):
        """Returns (lines, local_target_or_None)."""
        d = self._cur_d
        if d is not None:
            d.is_branch = True
        if not link and self.in_func(target):
            lines = []
            if backward_poll and target <= addr:
                self.resume_sites.add(target & ~1)
                if d is not None:
                    d.is_barrier = True
                lines.append(f"RT_POLL_AT(cpu, {h(target)});")
            lines.append(f"goto L_{target:08x};")
            return lines, target
        if link and same_mode and not self.any_name and self.in_func(target) and target != self.f.addr:
            # Thumb `bl` as a long branch within the function (beyond the +-2 KB of `b`), e.g. to a shared
            # epilogue: lr is clobbered, nothing returns to it.
            if d is not None:
                d.modifies_lr = True
            lines = [f"R[14] = {h(ret)};"]
            if backward_poll and target <= addr:
                self.resume_sites.add(target & ~1)
                if d is not None:
                    d.is_barrier = True
                lines.append(f"RT_POLL_AT(cpu, {h(target)});")
            lines.append(f"goto L_{target:08x};")
            return lines, target
        if d is not None:
            d.is_barrier = True
            if link:
                d.modifies_lr = True
            else:
                d.exits_outside = True
        if link:
            self.resume_sites.add(ret & ~1)
        if link and self.any_name:
            # Hand-written code: every call can be returned to from deeper frames.
            if self.in_func(target):
                args = f"NULL, {self.any_name}, {h(target)}"
            else:
                name = self.ctx.resolve(self.f.module, addr, target)
                args = f"{name}, NULL, 0" if name else f"NULL, NULL, {h(target)}"
            return [f"rt_call_unwindable(cpu, {h(ret)}, {args});"], None
        name = self.ctx.resolve(self.f.module, addr, target)
        if link:
            if name:
                return [f"RT_CALL({name}, {h(ret)});"], None
            return [f"RT_CALL_ADDR({h(target)}, {h(ret)});"], None
        if name:
            return [f"{name}(cpu); return;"], None
        return [f"rt_jump(cpu, {h(target)}); return;"], None

    def reg_call(self, expr, ret):
        """Call through a register value."""
        if self._cur_d is not None:
            self._cur_d.is_barrier = True
            self._cur_d.modifies_lr = True
        self.resume_sites.add(ret & ~1)
        if self.any_name:
            return [f"t = {expr};", f"rt_call_unwindable(cpu, {h(ret)}, NULL, NULL, t);"]
        return [f"t = {expr};", f"RT_CALL_ADDR(t, {h(ret)});"]

    def computed_jump(self, expr):
        """Jump to a register value. Intra-function targets use the dispatch switch."""
        self.has_dispatch = True
        if self._cur_d is not None:
            self._cur_d.is_barrier = True
            self._cur_d.is_branch = True
        return [f"tgt = {expr};", "goto L__dispatch;"]

    # ---------------- shifter operands ----------------
    @staticmethod
    def shift_imm_expr(v, typ, n):
        """Value of an immediate-amount shift (n already normalised: LSR/ASR 1..32, ROR 1..31)."""
        if typ == SHIFT_LSL:
            return v if n == 0 else f"({v} << {n})"
        if typ == SHIFT_LSR:
            return "0u" if n == 32 else f"({v} >> {n})"
        if typ == SHIFT_ASR:
            return f"(uint32_t)((int32_t){v} >> {min(n, 31)})"
        if typ == SHIFT_ROR:
            return f"rt_ror({v}, {n})"
        return f"((cpu->c << 31) | ({v} >> 1))"  # RRX

    @staticmethod
    def shift_imm_carry(v, typ, n):
        if typ == SHIFT_LSL:
            return None if n == 0 else f"(({v} >> {32 - n}) & 1)"
        if typ in (SHIFT_LSR, SHIFT_ASR, SHIFT_ROR):
            return f"(({v} >> {min(n, 32) - 1}) & 1)"
        return f"({v} & 1)"

    def arm_op2(self, ins, pc, need_carry):
        """Returns (setup_lines, value_expr, carry_expr_or_None, uses_c). Carry None = unchanged."""
        if ins & (1 << 25):
            rot = ((ins >> 8) & 0xF) * 2
            imm = ins & 0xFF
            val = ((imm >> rot) | (imm << (32 - rot))) & 0xFFFFFFFF if rot else imm
            carry = (str(val >> 31) if rot else None) if need_carry else None
            return [], h(val), carry, False
        rm = ins & 0xF
        typ = (ins >> 5) & 3
        if ins & 0x10:  # register-specified shift
            rs = (ins >> 8) & 0xF
            src = self.reg(rm, pc + 4)
            lines = [f"m = {src}, sa = {self.reg(rs, pc + 4)} & 0xFF;"]
            if need_carry:
                lines.append(f"sc = cpu->c; o2 = rt_{SHIFT_FN[typ]}_rc(m, sa, &sc);")
                return lines, "o2", "sc", True
            lines.append(f"o2 = rt_{SHIFT_FN[typ]}_r(m, sa);")
            return lines, "o2", None, False
        n = (ins >> 7) & 0x1F
        if typ in (SHIFT_LSR, SHIFT_ASR) and n == 0:
            n = 32
        if typ == SHIFT_ROR and n == 0:
            typ = SHIFT_RRX
        src = self.reg(rm, pc)
        if typ == SHIFT_LSL and n == 0:
            return [], src, None, False
        lines = [f"m = {src};"]
        carry = self.shift_imm_carry("m", typ, n) if need_carry else None
        return lines, self.shift_imm_expr("m", typ, n), carry, (typ == SHIFT_RRX)

    # ---------------- data processing (shared by ARM and Thumb) ----------------
    @staticmethod
    def _arith_call(kind, cpu_expr, a, b, nf):
        if nf == 0:
            return {"add": f"{a} + {b}", "sub": f"{a} - {b}", "sub_rev": f"{b} - {a}",
                    "adc": f"{a} + {b} + cpu->c", "sbc": f"{a} - {b} - (cpu->c ^ 1)",
                    "sbc_rev": f"{b} - {a} - (cpu->c ^ 1)"}[kind]
        if kind == "add":
            fn = {FZ: "rt_add_z", FN: "rt_logic_n", FC: "rt_add_c", FN | FZ: "rt_add_nz",
                  FN | FZ | FC: "rt_add_nzc", FN | FV: "rt_add_nv", FN | FZ | FV: "rt_add_nzv"}.get(nf, "rt_add_s")
            if fn == "rt_logic_n":
                return f"rt_logic_n({cpu_expr}, {a} + {b})"
            return f"{fn}({cpu_expr}, {a}, {b})"
        if kind in ("sub", "sub_rev"):
            x, y = (b, a) if kind == "sub_rev" else (a, b)
            fn = {FZ: "rt_sub_z", FN: "rt_logic_n", FC: "rt_sub_c", FN | FZ: "rt_sub_nz",
                  FN | FZ | FC: "rt_sub_nzc", FN | FV: "rt_sub_nv", FN | FZ | FV: "rt_sub_nzv"}.get(nf, "rt_sub_s")
            if fn == "rt_logic_n":
                return f"rt_logic_n({cpu_expr}, {x} - {y})"
            return f"{fn}({cpu_expr}, {x}, {y})"
        if kind == "adc":
            return f"rt_adc_s({cpu_expr}, {a}, {b})"
        x, y = (b, a) if kind == "sbc_rev" else (a, b)
        return f"rt_sbc_s({cpu_expr}, {x}, {y})"

    @staticmethod
    def _logic_call(expr, nf):
        nz = nf & (FN | FZ)
        if nz == (FN | FZ):
            return f"rt_logic_s(cpu, {expr})"
        if nz == FZ:
            return f"rt_logic_z(cpu, {expr})"
        if nz == FN:
            return f"rt_logic_n(cpu, {expr})"
        return expr

    def dp(self, addr, op, s, rd, a_expr, b_lines, b_expr, b_carry, needed_flags=FALL, b_uses_c=False):
        """Emits a data-processing op. a_expr = Rn value, b = operand 2. Returns (lines, falls)."""
        d = self._cur_d
        if d is not None:
            if b_uses_c:
                d.reads_flags |= FC
            if s and rd == 15:
                d.reads_flags |= FALL
                d.is_barrier = True
            elif s:
                if op in {2, 3, 4, 5, 6, 7, 10, 11}:
                    d.writes_flags |= FALL
                    if op in {5, 6, 7}:
                        d.reads_flags |= FC
                elif op in LOGICAL:
                    d.writes_flags |= (FN | FZ | (FC if b_carry is not None else 0))
            else:
                if op in {5, 6, 7}:
                    d.reads_flags |= FC
            if op not in NO_WRITE and rd == 14:
                d.modifies_lr = True

        lines = list(b_lines)
        if len(b_lines):
            lines.append(f"o2v = {b_expr};")
            b_expr = "o2v"
            if b_carry and (needed_flags & FC):
                lines.append(f"scv = {b_carry};")
                b_carry = "scv"
        a, b = a_expr, b_expr
        nf = needed_flags & FALL
        if s:
            arith_kind = {2: "sub", 3: "sub_rev", 4: "add", 5: "adc", 6: "sbc", 7: "sbc_rev", 10: "sub", 11: "add"}
            if op in arith_kind:
                val = self._arith_call(arith_kind[op], "cpu", a, b, FALL if rd == 15 else nf)
            else:
                logic = {0: f"{a} & {b}", 1: f"{a} ^ {b}", 8: f"{a} & {b}", 9: f"{a} ^ {b}", 12: f"{a} | {b}",
                         13: f"{b}", 14: f"{a} & ~{b}", 15: f"~{b}"}[op]
                if op in NO_WRITE and (nf & (FN | FZ)) == 0:
                    val = None
                else:
                    val = self._logic_call(logic, FALL if rd == 15 else nf)
                if b_carry and (nf & FC):
                    lines.append(f"cpu->c = {b_carry};")
        else:
            val = {0: f"{a} & {b}", 1: f"{a} ^ {b}", 2: f"{a} - {b}", 3: f"{b} - {a}", 4: f"{a} + {b}",
                   5: f"{a} + {b} + cpu->c", 6: f"{a} - {b} - (cpu->c ^ 1)", 7: f"{b} - {a} - (cpu->c ^ 1)",
                   12: f"{a} | {b}", 13: f"{b}", 14: f"{a} & ~{b}", 15: f"~{b}"}.get(op)
            if val is None:  # TST/TEQ/CMP/CMN without S do not exist (MRS/MSR space); caller filters these
                return lines + [f"rt_unimpl(cpu, {h(addr)}, 0);"], True
        if op in NO_WRITE:
            if nf != 0 and val is not None:
                lines.append(f"(void)({val});")
            elif not lines:
                lines.append("/* dead flags */")
            return lines, True
        if rd != 15:
            lines.append(f"R[{rd}] = {val};")
            return lines, True
        # Writes to PC.
        if s:
            lines += [f"rt_exception_return(cpu, {val});", "return;"]
            return lines, False
        if op == 13 and b_expr == "R[14]" and not b_lines:
            if d is not None:
                d.is_barrier = True
                d.pure_ret_lr = True
            lines.append("RT_RETURN(R[14]);")
            return lines, False
        lines += self.computed_jump(val)
        return lines, False

    # ---------------- loads / stores ----------------
    def literal(self, a, size):
        return self.ctx.read_const(self.f.module, a, size)

    def load_expr(self, kind, addr_expr):
        return {"w": f"rt_ldr32({addr_expr})", "b": f"rt_r8({addr_expr})", "h": f"rt_r16({addr_expr})",
                "sb": f"(uint32_t)(int8_t)rt_r8({addr_expr})", "sh": f"rt_ldrsh({addr_expr})"}[kind]

    def store_stmt(self, kind, addr_expr, val):
        return {"w": f"rt_w32({addr_expr}, {val});", "b": f"rt_w8({addr_expr}, {val});",
                "h": f"rt_w16({addr_expr}, {val});"}[kind]

    def single_transfer(self, addr, load, kind, rd, rn, pre, up, wb, off_lines, off_expr, pc, is_const_off,
                        const_off=0):
        """Generic LDR/STR family. off_expr is the unsigned offset magnitude."""
        sign = "+" if up else "-"
        lines = list(off_lines)
        # PC-relative literal: fold to a constant when possible.
        if rn == 15 and load and pre and not wb and is_const_off and rd != 15:
            a = (pc + const_off) if up else (pc - const_off)
            size = {"w": 4, "b": 1, "h": 2, "sb": 1, "sh": 2}[kind]
            v = self.literal(a, size)
            if v is not None:
                if kind == "sb":
                    v = sext(v, 8)
                elif kind == "sh":
                    v = sext(v, 16)
                return [f"R[{rd}] = {h(v)};"], True
        base = self.reg(rn, pc)
        lines.append(f"ad = {base};")
        if pre:
            lines.append(f"ad = ad {sign} {off_expr};")
            new_base = "ad"
        else:
            lines.append(f"nb = ad {sign} {off_expr};")
            new_base = "nb"
        do_wb = (wb or not pre) and rn != 15
        d = self._cur_d
        if load:
            lines.append(f"v = {self.load_expr(kind, 'ad')};")
            if do_wb:
                lines.append(f"R[{rn}] = {new_base};")
                if d is not None and rn == 14:
                    d.modifies_lr = True
            if rd == 15:
                if rn == 13 and not pre and up and kind == "w":
                    if d is not None:
                        d.is_barrier = True
                    lines.append("RT_RETURN(v);")  # ldr pc, [sp], #4  (pop pc)
                    return lines, False
                lines += self.computed_jump("v")
                return lines, False
            if d is not None and rd == 14:
                d.modifies_lr = True
            lines.append(f"R[{rd}] = v;")
        else:
            val = h(pc + 4) if rd == 15 else f"R[{rd}]"
            lines.append(self.store_stmt(kind, "ad", val))
            if do_wb:
                lines.append(f"R[{rn}] = {new_base};")
                if d is not None and rn == 14:
                    d.modifies_lr = True
        return lines, True

    def block_transfer(self, addr, load, rn, regs, pre, up, wb, user, pc_val, thumb_ldm=False):
        n = len(regs)
        lines = []
        if user and not (load and 15 in regs):
            lines.append(f"rt_unimpl(cpu, {h(addr)}, 1); /* LDM/STM ^ user-bank transfer */")
            return lines, True, True
        if up:
            start = "4" if pre else "0"
        else:
            start = f"-{4 * n}" if pre else f"-{4 * n - 4}"
        lines.append(f"ob = R[{rn}], ad = ob + (uint32_t)({start});")
        wb_val = f"ob + {4 * n}u" if up else f"ob - {4 * n}u"
        if load:
            d = self._cur_d
            pc_loaded = False
            for i, r in enumerate(regs):
                if r == 15:
                    lines.append(f"npc = rt_r32(ad + {4 * i});")
                    pc_loaded = True
                else:
                    if d is not None and r == 14:
                        d.modifies_lr = True
                    lines.append(f"R[{r}] = rt_r32(ad + {4 * i});")
            if wb:
                if rn not in regs:
                    if d is not None and rn == 14:
                        d.modifies_lr = True
                    lines.append(f"R[{rn}] = {wb_val};")
                elif not thumb_ldm:
                    # ARM9: writeback still happens if Rn is the only register or not the last one.
                    if regs == [rn] or any(r > rn for r in regs):
                        if d is not None and rn == 14:
                            d.modifies_lr = True
                        lines.append(f"R[{rn}] = {wb_val};")
            if pc_loaded:
                if d is not None:
                    d.is_barrier = True
                if user:  # ldm ..., {..., pc}^ : exception return, CPSR = SPSR
                    lines += ["rt_exception_return(cpu, npc);", "return;"]
                elif rn == 13:
                    lines.append("RT_RETURN(npc);")
                else:
                    lines += self.computed_jump("npc")
                return lines, False, False
            return lines, True, False
        for i, r in enumerate(regs):
            val = "ob" if r == rn else (h(pc_val) if r == 15 else f"R[{r}]")
            lines.append(f"rt_w32(ad + {4 * i}, {val});")
        if wb:
            if self._cur_d is not None and rn == 14:
                self._cur_d.modifies_lr = True
            lines.append(f"R[{rn}] = {wb_val};")
        return lines, True, False

    # ---------------- ARM ----------------
    def decode_arm(self, addr, needed_flags=FALL):
        ins = self.u32(addr)
        pc = addr + 8
        cond = ins >> 28
        d = Decoded(addr, 4, [], cond=cond)
        self._cur_d = d
        if cond == 0xF:
            if (ins >> 25) & 7 == 5:  # BLX imm
                target = (pc + (sext(ins & 0xFFFFFF, 24) << 2) + ((ins >> 23) & 2)) & 0xFFFFFFFF
                d.lines, _ = self.branch(addr, target, True, addr + 4, same_mode=False)
                self._cur_d = None
                return d
            if (ins & 0x0D70F000) == 0x0550F000:  # PLD
                d.lines = ["/* pld */"]
                self._cur_d = None
                return d
            self._cur_d = None
            return self.unimpl_ins(d, ins)
        body, falls = self.arm_body(d, ins, addr, pc, needed_flags)
        self._cur_d = None
        if cond != 14:
            d.lines = [f"if (COND_{COND[cond]}) {{"] + ["    " + l for l in body] + ["}"]
            d.falls = True
            d.pure_ret_lr = False
        else:
            d.lines = body
            d.falls = falls
        return d

    def unimpl_ins(self, d, ins):
        d.lines = [f"rt_unimpl(cpu, {h(d.addr)}, {h(ins)});"]
        d.unimpl = True
        d.is_barrier = True
        if self._count_unimpl:
            self.unimpl += 1
        return d

    def arm_body(self, d, ins, addr, pc, needed_flags=FALL):
        """Returns (lines, falls_through_when_executed)."""
        top = (ins >> 25) & 7
        rd = (ins >> 12) & 0xF
        rn = (ins >> 16) & 0xF
        if top == 0:
            if (ins & 0x0FFFFFF0) == 0x012FFF10:  # BX
                return self.arm_bx(d, ins & 0xF, addr, link=False)
            if (ins & 0x0FFFFFF0) == 0x012FFF30:  # BLX reg
                return self.arm_bx(d, ins & 0xF, addr, link=True)
            if (ins & 0x0FFF0FF0) == 0x016F0F10:
                if rd == 14:
                    d.modifies_lr = True
                return [f"R[{rd}] = rt_clz(R[{ins & 0xF}]);"], True
            if (ins & 0x0F900FF0) == 0x01000050:
                if rd == 14:
                    d.modifies_lr = True
                op = ["rt_qadd(cpu, R[{m}], R[{n}])", "rt_qsub(cpu, R[{m}], R[{n}])",
                      "rt_qadd(cpu, R[{m}], rt_qadd(cpu, R[{n}], R[{n}]))",
                      "rt_qsub(cpu, R[{m}], rt_qadd(cpu, R[{n}], R[{n}]))"][(ins >> 21) & 3]
                return [f"R[{rd}] = {op.format(m=ins & 0xF, n=rn)};"], True
            if (ins & 0x0F900090) == 0x01000080:
                if ((ins >> 16) & 0xF) == 14 or ((ins >> 12) & 0xF) == 14:
                    d.modifies_lr = True
                return self.arm_dsp_mul(ins), True
            if (ins & 0x0FB00FF0) == 0x01000090:
                b = "8" if ins & (1 << 22) else "32"
                rm = ins & 0xF
                rd_, rn_ = rd, rn
                if rd_ == 14:
                    d.modifies_lr = True
                if b == "8":
                    return [f"t = rt_r8(R[{rn_}]); rt_w8(R[{rn_}], R[{rm}]); R[{rd_}] = t;"], True
                return [f"t = rt_ldr32(R[{rn_}]); rt_w32(R[{rn_}], R[{rm}]); R[{rd_}] = t;"], True
            if (ins & 0x0FC000F0) == 0x00000090:
                rd_, rn_, rs, rm = (ins >> 16) & 0xF, (ins >> 12) & 0xF, (ins >> 8) & 0xF, ins & 0xF
                if rd_ == 14:
                    d.modifies_lr = True
                val = f"R[{rm}] * R[{rs}]" + (f" + R[{rn_}]" if ins & (1 << 21) else "")
                lines = [f"R[{rd_}] = {val};"]
                if ins & (1 << 20):
                    d.writes_flags |= (FN | FZ)
                    if needed_flags & FN:
                        lines.append(f"cpu->n = R[{rd_}] >> 31;")
                    if needed_flags & FZ:
                        lines.append(f"cpu->z = R[{rd_}] == 0;")
                return lines, True
            if (ins & 0x0F8000F0) == 0x00800090:
                hi, lo, rs, rm = (ins >> 16) & 0xF, (ins >> 12) & 0xF, (ins >> 8) & 0xF, ins & 0xF
                if hi == 14 or lo == 14:
                    d.modifies_lr = True
                signed = ins & (1 << 22)
                ty = "int64_t" if signed else "uint64_t"
                cast = "(int64_t)(int32_t)" if signed else "(uint64_t)"
                lines = [f"r = (uint64_t)(({ty}){cast}R[{rm}] * {cast}R[{rs}]);"]
                if ins & (1 << 21):
                    lines.append(f"r += ((uint64_t)R[{hi}] << 32) | R[{lo}];")
                lines.append(f"R[{lo}] = (uint32_t)r; R[{hi}] = (uint32_t)(r >> 32);")
                if ins & (1 << 20):
                    d.writes_flags |= (FN | FZ)
                    if needed_flags & FN:
                        lines.append("cpu->n = (uint32_t)(r >> 63);")
                    if needed_flags & FZ:
                        lines.append("cpu->z = r == 0;")
                return lines, True
            if (ins & 0x0E000090) == 0x00000090 and (ins & 0x60):
                return self.arm_halfword(d, ins, addr, pc)
            if (ins & 0x0FBF0FFF) == 0x010F0000:
                d.reads_flags |= FALL
                d.is_barrier = True
                if rd == 14:
                    d.modifies_lr = True
                return [f"R[{rd}] = rt_mrs(cpu, {(ins >> 22) & 1});"], True
            if (ins & 0x0FB0FFF0) == 0x0120F000:
                d.is_barrier = True
                self.resume_sites.add(addr + 4)
                return [f"rt_msr(cpu, {(ins >> 22) & 1}, {(ins >> 16) & 0xF}, R[{ins & 0xF}]);",
                        f"RT_POLL_AT(cpu, {h(addr + 4)});"], True
            if (ins & 0x0FF000F0) == 0x01200070:
                d.is_barrier = True
                return [f"rt_bkpt(cpu, {h(addr)});"], True
            return self.arm_dp(d, ins, addr, pc, needed_flags)
        if top == 1:
            if (ins & 0x0FB0F000) == 0x0320F000:
                rot = ((ins >> 8) & 0xF) * 2
                imm = ins & 0xFF
                val = ((imm >> rot) | (imm << (32 - rot))) & 0xFFFFFFFF if rot else imm
                d.is_barrier = True
                self.resume_sites.add(addr + 4)
                return [f"rt_msr(cpu, {(ins >> 22) & 1}, {(ins >> 16) & 0xF}, {h(val)});", f"RT_POLL_AT(cpu, {h(addr + 4)});"], True
            return self.arm_dp(d, ins, addr, pc, needed_flags)
        if top in (2, 3):
            if top == 3 and ins & 0x10:
                self.unimpl_ins(d, ins)
                return d.lines, True
            load, byte = bool(ins & (1 << 20)), bool(ins & (1 << 22))
            pre, up, wb = bool(ins & (1 << 24)), bool(ins & (1 << 23)), bool(ins & (1 << 21))
            if top == 2:
                off = ins & 0xFFF
                off_lines, off_expr, const = [], h(off), True
            else:
                rm, typ, n = ins & 0xF, (ins >> 5) & 3, (ins >> 7) & 0x1F
                if typ in (SHIFT_LSR, SHIFT_ASR) and n == 0:
                    n = 32
                if typ == SHIFT_ROR and n == 0:
                    typ = SHIFT_RRX
                off_lines = [f"om = {self.reg(rm, pc)};"]
                off_expr = self.shift_imm_expr("om", typ, n)
                const, off = False, 0
            return self.single_transfer(addr, load, "b" if byte else "w", rd, rn, pre, up, wb, off_lines, off_expr,
                                        pc, const, off)
        if top == 4:
            regs = [r for r in range(16) if ins & (1 << r)]
            if not regs:
                self.unimpl_ins(d, ins)
                return d.lines, True
            lines, falls, unimpl = self.block_transfer(addr, bool(ins & (1 << 20)), rn, regs, bool(ins & (1 << 24)),
                                                       bool(ins & (1 << 23)), bool(ins & (1 << 21)),
                                                       bool(ins & (1 << 22)), addr + 12)
            if unimpl:
                self.unimpl += 1
                d.unimpl = True
            return lines, falls
        if top == 5:
            target = (pc + (sext(ins & 0xFFFFFF, 24) << 2)) & 0xFFFFFFFF
            link = bool(ins & (1 << 24))
            lines, local = self.branch(addr, target, link, addr + 4)
            if local is not None:
                d.local_targets.append(local)
            return lines, link
        if top == 7:
            if ins & (1 << 24):
                d.is_barrier = True
                self.resume_sites.add(addr)
                return [f"RT_SWI(cpu, {(ins >> 16) & 0xFF}, {h(addr)});"], True
            if ins & 0x10:
                cp, opc1, crn, crm, opc2 = (ins >> 8) & 0xF, (ins >> 21) & 7, rn, ins & 0xF, (ins >> 5) & 7
                if ins & (1 << 20):
                    if rd == 15:
                        d.is_barrier = True
                        return [f"rt_mrc_flags(cpu, {cp}, {opc1}, {crn}, {crm}, {opc2});"], True
                    if rd == 14:
                        d.modifies_lr = True
                    return [f"R[{rd}] = rt_mrc(cpu, {cp}, {opc1}, {crn}, {crm}, {opc2});"], True
                d.is_barrier = True
                self.resume_sites.add(addr)  # cp15 wait-for-interrupt halts here
                return [f"RT_MCR(cpu, {cp}, {opc1}, {crn}, {crm}, {opc2}, {self.reg(rd, pc + 4)}, {h(addr)});"], True
        self.unimpl_ins(d, ins)
        return d.lines, True

    def arm_bx(self, d, rm, addr, link):
        if link:
            return self.reg_call(f"R[{rm}]", addr + 4), True
        if rm == 14:
            d.is_barrier = True
            d.pure_ret_lr = True
            return ["RT_RETURN(R[14]);"], False
        prev = self.u32(addr - 4) if self.in_func(addr - 4) else None
        if prev is not None and (prev & 0x0FFFFFFF) == 0x01A0E00F:  # mov lr, pc ; bx rX  => call
            return self.reg_call(f"R[{rm}]", addr + 4), True
        d.is_barrier = True
        d.exits_outside = True
        return [f"rt_jump(cpu, R[{rm}]); return;"], False

    def arm_dp(self, d, ins, addr, pc, needed_flags=FALL):
        op = (ins >> 21) & 0xF
        s = bool(ins & (1 << 20))
        rd, rn = (ins >> 12) & 0xF, (ins >> 16) & 0xF
        if op in NO_WRITE and not s:
            self.unimpl_ins(d, ins)
            return d.lines, True
        need_carry = s and op in LOGICAL and (needed_flags & FC) != 0
        # mov lr, pc before a register call: lr = address after the following instruction.
        b_lines, b_expr, b_carry, b_uses_c = self.arm_op2(ins, pc, need_carry)
        a_expr = self.reg(rn, pc + 4 if (ins & 0x2000010) == 0x10 else pc)
        # Jump tables: addls pc, pc, rX, lsl #2 followed by a branch table.
        if rd == 15 and op == 4 and rn == 15 and not s and (ins & 0x2000FF0) == 0x100:
            count = self.arm_table_entries(addr, ins & 0xF, ins >> 28)
            targets = [addr + 8 + 4 * i for i in range(count)]
            d.switch_targets += targets
            d.local_targets += targets
        if (prev := self.mov_lr_pc_call(addr, ins, rd, op, s)) is not None:
            return prev, True
        lines, falls = self.dp(addr, op, s, rd, a_expr, b_lines, b_expr, b_carry, needed_flags=needed_flags, b_uses_c=b_uses_c)
        if rd == 15 and any("L__dispatch" in l for l in lines):
            d.computed = True
        return lines, falls

    def mov_lr_pc_call(self, addr, ins, rd, op, s):
        """`mov lr, pc ; mov pc, rX` call idiom: handle the second instruction as a call."""
        if rd == 15 and op == 13 and not s and not (ins & (1 << 25)) and (ins & 0xFF0) == 0:
            prev = self.u32(addr - 4) if self.in_func(addr - 4) else None
            if prev is not None and (prev & 0x0FFFFFFF) == 0x01A0E00F and (ins & 0xF) != 14:
                return self.reg_call(f"R[{ins & 0xF}]", addr + 4)
        return None

    @staticmethod
    def arm_cmp_imm(w, reg):
        """N if w is `cmp reg, #N`."""
        if (w & 0x0FFFF000) != (0x03500000 | (reg << 16)):
            return None
        rot = ((w >> 8) & 0xF) * 2
        imm = w & 0xFF
        return ((imm >> rot) | (imm << (32 - rot))) & 0xFFFFFFFF if rot else imm

    def arm_table_entries(self, addr, reg, cond):
        """Entry count of an MWCC `add<cond> pc, pc, reg, lsl #2` branch table."""
        LS, LE, CC, LT, HI, GT, CS, GE = 9, 13, 3, 11, 8, 12, 2, 10
        # `cmp reg, #N` just before, or with flag-preserving moves in between (`cmp r2, #4 ; mov r0, #0 ; addls`).
        for back in range(1, 5):
            a = addr - back * 4
            if not self.in_func(a):
                break
            w = self.u32(a)
            n = self.arm_cmp_imm(w, reg)
            if n is not None:
                if cond in (LS, LE, CC, LT):
                    return n + 1 if cond in (LS, LE) else n
                break
            # Only unconditional `mov rd, #imm` (no S) to another register may sit in between.
            if (w & 0xFFF00000) != 0xE3A00000 or ((w >> 12) & 0xF) in (reg, 15):
                break
        # Upper bound checked earlier: `cmp reg, #N ; b{hi,gt,cs,ge} default`.
        for back in range(1, 9):
            a = addr - back * 4
            if not self.in_func(a) or not self.in_func(a + 4):
                break
            n = self.arm_cmp_imm(self.u32(a), reg)
            nxt = self.u32(a + 4)
            if n is not None and (nxt & 0x0F000000) == 0x0A000000:
                bc = nxt >> 28
                if bc in (HI, GT):
                    return n + 1
                if bc in (CS, GE):
                    return n
        # Fallback: the table is a run of unconditional branches after the default branch.
        count, a = 0, addr + 8
        while self.in_func(a) and (self.u32(a) & 0xFF000000) == 0xEA000000:
            count += 1
            a += 4
        return count

    def arm_halfword(self, d, ins, addr, pc):
        load = bool(ins & (1 << 20))
        sh = (ins >> 5) & 3
        pre, up, wb = bool(ins & (1 << 24)), bool(ins & (1 << 23)), bool(ins & (1 << 21))
        rd, rn = (ins >> 12) & 0xF, (ins >> 16) & 0xF
        if ins & (1 << 22):
            off = ((ins >> 4) & 0xF0) | (ins & 0xF)
            off_lines, off_expr, const = [], h(off), True
        else:
            off_lines, off_expr, const, off = [], self.reg(ins & 0xF, pc), False, 0
        if not load and sh in (2, 3):  # LDRD / STRD
            if rd & 1 or rd == 14:
                self.unimpl_ins(d, ins)
                return d.lines, True
            sign = "+" if up else "-"
            lines = list(off_lines) + [f"ad = {self.reg(rn, pc)};"]
            if pre:
                lines.append(f"ad = ad {sign} {off_expr};")
            nb = "ad" if pre else f"ad {sign} {off_expr}"
            if sh == 2:
                if rd == 14 or rd + 1 == 14 or ((wb or not pre) and rn == 14):
                    d.modifies_lr = True
                lines += [f"v0 = rt_r32(ad), v1 = rt_r32(ad + 4);"]
                if wb or not pre:
                    lines.append(f"R[{rn}] = {nb};")
                lines.append(f"R[{rd}] = v0; R[{rd + 1}] = v1;")
            else:
                if (wb or not pre) and rn == 14:
                    d.modifies_lr = True
                lines += [f"rt_w32(ad, R[{rd}]); rt_w32(ad + 4, R[{rd + 1}]);"]
                if wb or not pre:
                    lines.append(f"R[{rn}] = {nb};")
            return lines, True
        kind = {1: "h", 2: "sb", 3: "sh"}[sh]
        return self.single_transfer(addr, load, kind, rd, rn, pre, up, wb, off_lines, off_expr, pc, const, off)

    def arm_dsp_mul(self, ins):
        op = (ins >> 21) & 3
        rd, rn, rs, rm = (ins >> 16) & 0xF, (ins >> 12) & 0xF, (ins >> 8) & 0xF, ins & 0xF
        x, y = (ins >> 5) & 1, (ins >> 6) & 1
        half = lambda r, top: f"(int32_t)(int16_t)(R[{r}] >> 16)" if top else f"(int32_t)(int16_t)R[{r}]"
        if op == 0:
            return [f"R[{rd}] = rt_qadd_flag(cpu, (uint32_t)({half(rm, x)} * {half(rs, y)}), R[{rn}]);"]
        if op == 1:
            prod = f"(uint32_t)(((int64_t)(int32_t)R[{rm}] * {half(rs, y)}) >> 16)"
            if x == 0:
                return [f"R[{rd}] = rt_qadd_flag(cpu, {prod}, R[{rn}]);"]
            return [f"R[{rd}] = {prod};"]
        if op == 2:
            return [f"acc = (((uint64_t)R[{rd}] << 32) | R[{rn}]) + (uint64_t)(int64_t)({half(rm, x)} * {half(rs, y)});",
                    f"R[{rn}] = (uint32_t)acc; R[{rd}] = (uint32_t)(acc >> 32);"]
        return [f"R[{rd}] = (uint32_t)({half(rm, x)} * {half(rs, y)});"]

    # ---------------- Thumb ----------------
    def decode_thumb(self, addr, needed_flags=FALL):
        hw = self.u16(addr)
        pc = addr + 4
        d = Decoded(addr, 2, [], cond=14)
        self._cur_d = d
        top5 = hw >> 11
        lo3 = hw & 7
        mid3 = (hw >> 3) & 7
        nf = needed_flags & FALL

        if top5 <= 2:  # shift by immediate
            typ = top5
            n = (hw >> 6) & 0x1F
            if typ in (SHIFT_LSR, SHIFT_ASR) and n == 0:
                n = 32
            carry = self.shift_imm_carry("m", typ, n) if (nf & FC) else None
            d.writes_flags = FN | FZ | (FC if self.shift_imm_carry("m", typ, n) else 0)
            lines = [f"m = R[{mid3}];"]
            if carry:
                lines.append(f"scv = {carry};")
            expr = self.shift_imm_expr("m", typ, n)
            lines.append(f"R[{lo3}] = {self._logic_call(expr, nf)};")
            if carry:
                lines.append("cpu->c = scv;")
            d.lines = lines
            self._cur_d = None
            return d
        if top5 == 3:  # add/sub register or imm3
            imm, sub = bool(hw & (1 << 10)), bool(hw & (1 << 9))
            v = (hw >> 6) & 7
            b = h(v) if imm else f"R[{v}]"
            d.lines, _ = self.dp(addr, 2 if sub else 4, True, lo3, f"R[{mid3}]", [], b, None, needed_flags=nf)
            self._cur_d = None
            return d
        if top5 <= 7:  # mov/cmp/add/sub imm8
            op = [13, 10, 4, 2][top5 - 4]
            rd = (hw >> 8) & 7
            d.lines, _ = self.dp(addr, op, True, rd, f"R[{rd}]", [], h(hw & 0xFF), None, needed_flags=nf)
            self._cur_d = None
            return d
        if (hw & 0xFC00) == 0x4000:  # ALU
            op = (hw >> 6) & 0xF
            rd, rs = lo3, mid3
            if op in (2, 3, 4, 7):  # register shifts
                fn = {2: "lsl", 3: "lsr", 4: "asr", 7: "ror"}[op]
                d.reads_flags = FC
                d.writes_flags = FN | FZ | FC
                if nf & FC:
                    d.lines = [f"sc = cpu->c; R[{rd}] = {self._logic_call(f'rt_{fn}_rc(R[{rd}], R[{rs}] & 0xFF, &sc)', nf)}; cpu->c = sc;"]
                else:
                    d.lines = [f"R[{rd}] = {self._logic_call(f'rt_{fn}_r(R[{rd}], R[{rs}] & 0xFF)', nf)};"]
                self._cur_d = None
                return d
            if op == 9:  # NEG
                d.writes_flags = FALL
                d.lines = [f"R[{rd}] = {self._arith_call('sub', 'cpu', '0', f'R[{rs}]', nf)};"]
                self._cur_d = None
                return d
            if op == 13:  # MUL
                d.writes_flags = FN | FZ
                d.lines = [f"R[{rd}] = {self._logic_call(f'R[{rd}] * R[{rs}]', nf)};"]
                self._cur_d = None
                return d
            dpop = {0: 0, 1: 1, 5: 5, 6: 6, 8: 8, 10: 10, 11: 11, 12: 12, 14: 14, 15: 15}[op]
            d.lines, _ = self.dp(addr, dpop, True, rd, f"R[{rd}]", [], f"R[{rs}]", None, needed_flags=nf)
            self._cur_d = None
            return d
        if (hw & 0xFC00) == 0x4400:  # hi register ops / BX
            op = (hw >> 8) & 3
            rd = lo3 | ((hw >> 4) & 8)
            rs = ((hw >> 3) & 0xF)
            src = self.reg(rs, pc)
            if op == 3:
                if hw & 0x80:  # BLX reg
                    d.lines = self.reg_call(f"R[{rs}]", addr + 2 | 1)
                    self._cur_d = None
                    return d
                if rs == 14:
                    d.is_barrier = True
                    d.pure_ret_lr = True
                    d.lines, d.falls = ["RT_RETURN(R[14]);"], False
                    self._cur_d = None
                    return d
                if rs == 15:  # bx pc: continue in ARM mode at (pc & ~3), via the dispatch table
                    d.is_barrier = True
                    d.exits_outside = True
                    d.lines, d.falls = [f"rt_jump(cpu, {h(pc & ~3)}); return;"], False
                    self._cur_d = None
                    return d
                d.is_barrier = True
                d.exits_outside = True
                d.lines, d.falls = [f"rt_jump(cpu, R[{rs}]); return;"], False
                self._cur_d = None
                return d
            if op == 1:
                d.lines, _ = self.dp(addr, 10, True, rd, self.reg(rd, pc), [], src, None, needed_flags=nf)
                self._cur_d = None
                return d
            dpop = 4 if op == 0 else 13
            if rd == 15:
                if dpop == 4:
                    targets = self.thumb_jump_table(addr, rs)
                    if targets:
                        d.switch_targets += targets
                        d.local_targets += targets
                    val = f"{h(pc)} + {src}"
                else:
                    if rs == 14:
                        d.is_barrier = True
                        d.pure_ret_lr = True
                        d.lines, d.falls = ["RT_RETURN(R[14]);"], False
                        self._cur_d = None
                        return d
                    val = src
                d.lines = self.computed_jump(f"({val}) & ~1u")
                d.computed, d.falls = True, False
                self._cur_d = None
                return d
            if rd == 14:
                d.modifies_lr = True
            a = self.reg(rd, pc)
            d.lines = [f"R[{rd}] = {a} + {src};"] if dpop == 4 else [f"R[{rd}] = {src};"]
            self._cur_d = None
            return d
        if (hw & 0xF800) == 0x4800:  # ldr rd, [pc, #imm]
            rd = (hw >> 8) & 7
            a = (pc & ~3) + (hw & 0xFF) * 4
            v = self.literal(a, 4)
            d.lines = [f"R[{rd}] = {h(v)};"] if v is not None else [f"R[{rd}] = rt_ldr32({h(a)});"]
            return d
        if (hw & 0xF000) == 0x5000:  # register offset
            op = (hw >> 9) & 7
            ro = (hw >> 6) & 7
            kind, load = [("w", False), ("h", False), ("b", False), ("sb", True), ("w", True), ("h", True),
                          ("b", True), ("sh", True)][op]
            d.lines, _ = self.single_transfer(addr, load, kind, lo3, mid3, True, True, False, [], f"R[{ro}]", pc, False)
            return d
        if (hw & 0xE000) == 0x6000:  # imm5 word/byte
            byte, load = bool(hw & (1 << 12)), bool(hw & (1 << 11))
            off = ((hw >> 6) & 0x1F) * (1 if byte else 4)
            d.lines, _ = self.single_transfer(addr, load, "b" if byte else "w", lo3, mid3, True, True, False, [],
                                              h(off), pc, True, off)
            return d
        if (hw & 0xF000) == 0x8000:  # imm5 halfword
            off = ((hw >> 6) & 0x1F) * 2
            d.lines, _ = self.single_transfer(addr, bool(hw & (1 << 11)), "h", lo3, mid3, True, True, False, [],
                                              h(off), pc, True, off)
            return d
        if (hw & 0xF000) == 0x9000:  # sp-relative
            rd, off = (hw >> 8) & 7, (hw & 0xFF) * 4
            d.lines, _ = self.single_transfer(addr, bool(hw & (1 << 11)), "w", rd, 13, True, True, False, [], h(off),
                                              pc, True, off)
            return d
        if (hw & 0xF000) == 0xA000:  # add rd, pc/sp, #imm
            rd, off = (hw >> 8) & 7, (hw & 0xFF) * 4
            d.lines = [f"R[{rd}] = R[13] + {h(off)};"] if hw & (1 << 11) else [f"R[{rd}] = {h((pc & ~3) + off)};"]
            return d
        if (hw & 0xFF00) == 0xB000:
            off = (hw & 0x7F) * 4
            d.lines = [f"R[13] {'-' if hw & 0x80 else '+'}= {h(off)};"]
            return d
        if (hw & 0xF600) == 0xB400:  # push / pop
            pop = bool(hw & (1 << 11))
            regs = [r for r in range(8) if hw & (1 << r)]
            if hw & 0x100:
                regs.append(15 if pop else 14)
            if not regs:
                return self.unimpl_ins(d, hw)
            if pop:
                d.lines, d.falls, _ = self.block_transfer(addr, True, 13, regs, False, True, True, False, 0, True)
            else:
                d.lines, d.falls, _ = self.block_transfer(addr, False, 13, regs, True, False, True, False, 0, True)
            return d
        if (hw & 0xFF00) == 0xBE00:
            d.lines = [f"rt_bkpt(cpu, {h(addr)});"]
            return d
        if (hw & 0xF000) == 0xC000:  # ldmia / stmia
            load = bool(hw & (1 << 11))
            rb = (hw >> 8) & 7
            regs = [r for r in range(8) if hw & (1 << r)]
            if not regs:
                return self.unimpl_ins(d, hw)
            d.lines, d.falls, _ = self.block_transfer(addr, load, rb, regs, False, True, True, False, 0, True)
            return d
        if (hw & 0xF000) == 0xD000:
            cond = (hw >> 8) & 0xF
            if cond == 0xF:
                d.is_barrier = True
                self.resume_sites.add(addr)
                d.lines = [f"RT_SWI(cpu, {hw & 0xFF}, {h(addr)});"]
                self._cur_d = None
                return d
            if cond == 0xE:
                res = self.unimpl_ins(d, hw)
                self._cur_d = None
                return res
            target = (pc + sext(hw & 0xFF, 8) * 2) & 0xFFFFFFFF
            body, local = self.branch(addr, target, False, 0)
            if local is not None:
                d.local_targets.append(local)
            d.reads_flags |= COND_READS[cond]
            d.is_branch = True
            d.lines = [f"if (COND_{COND[cond]}) {{"] + ["    " + l for l in body] + ["}"]
            self._cur_d = None
            return d
        if (hw & 0xF800) == 0xE000:
            target = (pc + sext(hw & 0x7FF, 11) * 2) & 0xFFFFFFFF
            d.lines, local = self.branch(addr, target, False, 0)
            if local is not None:
                d.local_targets.append(local)
            d.falls = False
            self._cur_d = None
            return d
        if (hw & 0xF800) == 0xF000:  # BL/BLX prefix
            hw2 = self.u16(addr + 2) if self.in_func(addr + 2) or addr + 2 < self.f.module.end else 0
            if (hw2 & 0xE800) == 0xE800:
                off = (sext(hw & 0x7FF, 11) << 12) + ((hw2 & 0x7FF) << 1)
                target = (pc + off) & 0xFFFFFFFF
                if not (hw2 & 0x1000):  # BLX: target is ARM, word-aligned
                    target &= ~3
                d.size = 4
                d.lines, local = self.branch(addr, target, True, (addr + 4) | 1, same_mode=bool(hw2 & 0x1000))
                if local is not None:
                    d.local_targets.append(local)
                self._cur_d = None
                return d
            d.modifies_lr = True
            d.lines = [f"R[14] = {h(pc + (sext(hw & 0x7FF, 11) << 12))};"]
            self._cur_d = None
            return d
        if (hw & 0xE800) == 0xE800:  # lone BL/BLX suffix
            off = (hw & 0x7FF) << 1
            mask = "" if hw & 0x1000 else " & ~3u"
            d.lines = self.reg_call(f"(R[14] + {h(off)}){mask}", (addr + 2) | 1)
            self._cur_d = None
            return d
        res = self.unimpl_ins(d, hw)
        self._cur_d = None
        return res

    def thumb_jump_table(self, addr, rx):
        """MWCC Thumb switch: `add rY, pc ; ldrh rX, [rY, #k] ; lsl/asr ; add pc, rX` with `cmp rZ, #N`."""
        for back in range(1, 6):
            a = addr - back * 2
            if not self.in_func(a):
                return None
            hw = self.u16(a)
            if (hw & 0xF800) == 0x8800 and (hw & 7) == rx:  # ldrh rx, [ry, #k]
                ry, k = (hw >> 3) & 7, ((hw >> 6) & 0x1F) * 2
                b = a - 2
                if not self.in_func(b) or self.u16(b) != (0x4478 | ry):  # add ry, pc
                    return None
                n = None
                for back2 in range(1, 6):
                    c = b - back2 * 2
                    if self.in_func(c) and (self.u16(c) & 0xF800) == 0x2800:
                        n = self.u16(c) & 0xFF
                        break
                if n is None:
                    return None
                base = b + 4 + k
                return [(addr + 4 + sext(self.u16(base + 2 * i), 16)) & ~1 for i in range(n + 1)]
        return None

    # ---------------- function emission ----------------
    def decode(self, addr, needed_flags=FALL):
        return self.decode_thumb(addr, needed_flags) if self.thumb else self.decode_arm(addr, needed_flags)

    def _dead_flag_pass(self, insns):
        """Performs backward flag liveness analysis per basic block and returns needed_flags[addr]."""
        if not insns:
            return {}
        addrs = sorted(insns)
        leaders = {self.entry} | (self.labels & insns.keys())
        for a in addrs:
            d = insns[a]
            if not d.falls or d.is_branch or d.is_barrier:
                nxt = a + d.size
                if nxt in insns:
                    leaders.add(nxt)
        blocks = []
        cur = []
        prev_end = None
        for a in addrs:
            if cur and (a in leaders or a != prev_end):
                blocks.append(cur)
                cur = []
            cur.append(a)
            prev_end = a + insns[a].size
        if cur:
            blocks.append(cur)

        needed = {}
        for blk in blocks:
            live = FALL
            for a in reversed(blk):
                d = insns[a]
                if d.is_barrier:
                    needed[a] = live
                    live = FALL
                elif d.cond != 14:
                    needed[a] = live & d.writes_flags
                    live = live | COND_READS[d.cond] | d.reads_flags
                else:
                    needed[a] = live & d.writes_flags
                    live = (live & ~d.writes_flags) | d.reads_flags
        return needed

    def translate(self):
        insns = {}
        computed = False
        work = [self.entry]
        while work:
            a = work.pop()
            if a in insns or not self.in_func(a):
                continue
            d = self.decode(a)
            insns[a] = d
            computed |= d.computed and not d.switch_targets
            for t in d.local_targets:
                self.labels.add(t)
                work.append(t)
            if d.falls:
                work.append(a + d.size)
        if computed or self.any_name:
            # Unresolved computed jump: decode the whole range linearly and make every instruction a target.
            a = self.f.addr
            while a < self.f.end:
                if a not in insns:
                    insns[a] = self.decode(a)
                a += insns[a].size
            self.labels |= set(insns)
        if self.any_name or any(d.computed for d in insns.values()):
            self.has_dispatch = True
        self.labels |= {a for a in self.resume_sites if a in insns}
        return insns, computed

    def _emit_body(self, name, insns, comments, leaf_mode=False):
        resume_cases = sorted(t for t in self.resume_sites if t in insns) if not self.any_name else []
        need_resume = (not leaf_mode) and bool(resume_cases)
        cases = sorted(t for t in self.labels if t in insns) if self.has_dispatch else []
        if self.any_name:
            out = [f"void {name}(CPU *restrict cpu, uint32_t entry) {{", "    uint32_t tgt = entry;", "    RT_SCRATCH;",
                   "    goto L__dispatch;"]
        else:
            out = [f"void {name}(CPU *restrict cpu) {{"]
            if self.has_dispatch or need_resume:
                out.append("    uint32_t tgt;")
            out.append("    RT_SCRATCH;")
            if need_resume:
                out.append("    if (__builtin_expect(cpu->resume_pc != 0, 0)) { tgt = cpu->resume_pc; cpu->resume_pc = 0; goto L__resume; }")
            if self.entry != min(insns, default=self.entry):
                out.append(f"    goto L_{self.entry:08x};")
        covered_end = None
        for a in sorted(insns):
            d = insns[a]
            if covered_end is not None and a < covered_end:
                continue  # second half of a 4-byte Thumb BL
            if a in self.labels:
                out.append(f"L_{a:08x}:;")
            text = f" /* {a:08x}: {comments(self.f.module, a, d.size, self.thumb)} */" if comments else ""
            out.append("    {" + text)
            lines = ["return;" if (leaf_mode and l == "RT_RETURN(R[14]);") else l for l in d.lines]
            out += ["        " + l for l in lines]
            nxt = a + d.size
            if d.falls and nxt not in insns:
                # Falls off the end of the function (dsd split) or into undecoded bytes: continue there.
                flines, _ = self.branch(a, nxt, False, 0, backward_poll=False)
                out += ["        " + l for l in flines]
            out.append("    }")
            covered_end = nxt
        if self.has_dispatch:
            out.append("L__dispatch:")
            if self.any_name:
                # Hand-written code returns with jumps such as `mov pc, r6` (Mobiclip's 0x01ffa45c): a jump to the
                # return address is a return, even when that address is also code of this module (as rt_jump).
                out.append("    if (((tgt ^ cpu->ret_stack[cpu->ret_depth - 1]) & ~1u) == 0) return;")
            out.append("    switch (tgt & ~1u) {")
            out += [f"    case {h(t)}: goto L_{t:08x};" for t in cases]
            out.append("    default: rt_jump(cpu, tgt); return;")
            out.append("    }")
        if need_resume:
            # Save states: re-enter a thread at a resume site or poll target.
            out.append("L__resume:")
            out.append("    switch (tgt & ~1u) {")
            out += [f"    case {h(t)}: goto L_{t:08x};" for t in resume_cases]
            out.append("    default: rt_resume_failed(cpu, tgt); return;")
            out.append("    }")
        out.append("}")
        return out

    def emit(self, name, comments):
        insns, _ = self.translate()
        if self.entry != min(insns, default=self.entry):
            self.labels.add(self.entry)
        needed = self._dead_flag_pass(insns)
        self._count_unimpl = False
        for a, nf in needed.items():
            if nf != FALL and insns[a].writes_flags:
                insns[a] = self.decode(a, needed_flags=nf)
        self._count_unimpl = True

        # Pure leaf functions: no calls/polls/jumps/dispatch/LR writes; every exit is RT_RETURN(R[14]) and no fall-off.
        has_falloff = any(d.falls and (a + d.size) not in insns for a, d in insns.items())
        self.is_pure_leaf = (
            not self.any_name
            and self.entry == self.f.addr
            and (self.f.module.name, self.f.addr) not in self.ctx.overrides
            and not self.has_dispatch
            and not self.resume_sites
            and not self.unimpl
            and not has_falloff
            and bool(insns)
            and all(
                not d.modifies_lr
                and not d.exits_outside
                and (d.falls or d.pure_ret_lr or (d.is_branch and not d.is_barrier))
                and not (d.is_barrier and not d.pure_ret_lr)
                for d in insns.values()
            )
        )
        if self.is_pure_leaf:
            leaf_name = f"{name}_leaf"
            out = self._emit_body(leaf_name, insns, comments, leaf_mode=True)
            out.append(f"void {name}(CPU *restrict cpu) {{ {leaf_name}(cpu); RT_RETURN(R[14]); }}")
            return out, insns

        return self._emit_body(name, insns, comments, leaf_mode=False), insns
