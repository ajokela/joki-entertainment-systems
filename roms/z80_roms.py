#!/usr/bin/env python3
"""
Genuine Z84C00 (Z80) & Asymmetric Dual-CPU (W65C02S + Z84C00) Native 9-Bit ROM Builders
for the Joki Entertainment System (JES Phase 0 Dual-CPU Console).

Produces:
  1. sdcard/roms/Z80 Star Swarm 9-Bit.jez      (100% Z84C00 Z80 @ 4.00 MHz, OTIR JPU + 6-Ch JAPU)
  2. sdcard/roms/Dual-CPU 6502+Z80 Co-Op.jes   (W65C02S @ 3.58 MHz + Z84C00 @ 4.00 MHz running together!)
"""

import math
import os
import subprocess


class Z80Asm:
    """Clean, deterministic two-pass symbolic Z80 machine-code assembler."""

    REG_CODE = {"B": 0, "C": 1, "D": 2, "E": 3, "H": 4, "L": 5, "(HL)": 6, "A": 7}

    def __init__(self, org: int = 0x0000):
        self.org = org
        self.buf = bytearray()
        self.labels = {}
        self.fixups = []  # (offset, kind, target_label, instr_pc)

    @property
    def pc(self) -> int:
        return self.org + len(self.buf)

    def label(self, name: str):
        if name in self.labels:
            raise ValueError(f"Duplicate Z80 label: {name}")
        self.labels[name] = self.pc

    def pad_to(self, addr: int, fill: int = 0x00):
        if self.pc > addr:
            raise ValueError(f"Z80 PC ${self.pc:04X} already past pad target ${addr:04X}")
        self.buf.extend([fill] * (addr - self.pc))

    def db(self, *vals):
        for v in vals:
            if isinstance(v, (bytes, bytearray)):
                self.buf.extend(v)
            else:
                self.buf.append(int(v) & 0xFF)

    def dw(self, *vals):
        for v in vals:
            if isinstance(v, str):
                self.fixups.append((len(self.buf), "abs16", v, self.pc))
                self.db(0, 0)
            else:
                iv = int(v) & 0xFFFF
                self.db(iv & 0xFF, iv >> 8)

    def asciiz(self, s: str):
        self.buf.extend(s.encode("ascii"))
        self.db(0)

    def _emit_u16(self, val_or_label):
        if isinstance(val_or_label, str):
            self.fixups.append((len(self.buf), "abs16", val_or_label, self.pc))
            self.db(0, 0)
        else:
            v = int(val_or_label) & 0xFFFF
            self.db(v & 0xFF, v >> 8)

    def _emit_rel8(self, opcode: int, label_name: str):
        ipc = self.pc
        self.db(opcode, 0)
        self.fixups.append((len(self.buf) - 1, "rel8", label_name, ipc + 2))

    # --- Z80 Instructions ---
    def nop(self): self.db(0x00)
    def di(self): self.db(0xF3)
    def ei(self): self.db(0xFB)
    def halt(self): self.db(0x76)
    def im1(self): self.db(0xED, 0x56)
    def ret(self): self.db(0xC9)
    def ret_z(self): self.db(0xC8)
    def ret_nz(self): self.db(0xC0)
    def ret_c(self): self.db(0xD8)
    def ret_nc(self): self.db(0xD0)
    def reti(self): self.db(0xED, 0x4D)
    def retn(self): self.db(0xED, 0x45)
    def exx(self): self.db(0xD9)
    def ex_de_hl(self): self.db(0xEB)
    def ex_af(self): self.db(0x08)
    def ldir(self): self.db(0xED, 0xB0)
    def otir(self): self.db(0xED, 0xB3)
    def cpl(self): self.db(0x2F)
    def neg(self): self.db(0xED, 0x44)
    def rlca(self): self.db(0x07)
    def rrca(self): self.db(0x0F)
    def rla(self): self.db(0x17)
    def rra(self): self.db(0x1F)
    def sra_a(self): self.db(0xCB, 0x2F)
    def srl_a(self): self.db(0xCB, 0x3F)
    def sla_a(self): self.db(0xCB, 0x27)

    def push_bc(self): self.db(0xC5)
    def push_de(self): self.db(0xD5)
    def push_hl(self): self.db(0xE5)
    def push_af(self): self.db(0xF5)
    def pop_bc(self): self.db(0xC1)
    def pop_de(self): self.db(0xD1)
    def pop_hl(self): self.db(0xE1)
    def pop_af(self): self.db(0xF1)

    def ld_r_r(self, dst: str, src: str):
        self.db(0x40 | (self.REG_CODE[dst] << 3) | self.REG_CODE[src])

    def ld_r_n(self, dst: str, imm: int):
        self.db(0x06 | (self.REG_CODE[dst] << 3), imm & 0xFF)

    def ld_bc(self, nn): self.db(0x01); self._emit_u16(nn)
    def ld_de(self, nn): self.db(0x11); self._emit_u16(nn)
    def ld_hl(self, nn): self.db(0x21); self._emit_u16(nn)
    def ld_sp(self, nn): self.db(0x31); self._emit_u16(nn)

    def ld_a_mem(self, nn): self.db(0x3A); self._emit_u16(nn)
    def ld_mem_a(self, nn): self.db(0x32); self._emit_u16(nn)
    def ld_hl_mem(self, nn): self.db(0x2A); self._emit_u16(nn)
    def ld_mem_hl(self, nn): self.db(0x22); self._emit_u16(nn)
    def ld_a_de(self): self.db(0x1A)
    def ld_de_a(self): self.db(0x12)
    def ld_a_bc(self): self.db(0x0A)
    def ld_bc_a(self): self.db(0x02)

    def inc_r(self, r: str): self.db(0x04 | (self.REG_CODE[r] << 3))
    def dec_r(self, r: str): self.db(0x05 | (self.REG_CODE[r] << 3))
    def inc_bc(self): self.db(0x03)
    def inc_de(self): self.db(0x13)
    def inc_hl(self): self.db(0x23)
    def dec_bc(self): self.db(0x0B)
    def dec_de(self): self.db(0x1B)
    def dec_hl(self): self.db(0x2B)

    def add_hl_bc(self): self.db(0x09)
    def add_hl_de(self): self.db(0x19)
    def add_hl_hl(self): self.db(0x29)

    def add_a_r(self, r: str): self.db(0x80 | self.REG_CODE[r])
    def sub_a_r(self, r: str): self.db(0x90 | self.REG_CODE[r])
    def and_a_r(self, r: str): self.db(0xA0 | self.REG_CODE[r])
    def xor_a_r(self, r: str): self.db(0xA8 | self.REG_CODE[r])
    def or_a_r(self, r: str):  self.db(0xB0 | self.REG_CODE[r])
    def cp_a_r(self, r: str):  self.db(0xB8 | self.REG_CODE[r])

    def add_a(self, n: int): self.db(0xC6, n & 0xFF)
    def sub_a(self, n: int): self.db(0xD6, n & 0xFF)
    def and_a(self, n: int): self.db(0xE6, n & 0xFF)
    def xor_a(self, n: int): self.db(0xEE, n & 0xFF)
    def or_a(self, n: int):  self.db(0xF6, n & 0xFF)
    def cp_a(self, n: int):  self.db(0xFE, n & 0xFF)

    def in_a(self, port: int):  self.db(0xDB, port & 0xFF)
    def out_a(self, port: int): self.db(0xD3, port & 0xFF)
    def out_c_r(self, r: str):  self.db(0xED, 0x41 | (self.REG_CODE[r] << 3))

    def jp(self, lbl):    self.db(0xC3); self._emit_u16(lbl)
    def jp_nz(self, lbl): self.db(0xC2); self._emit_u16(lbl)
    def jp_z(self, lbl):  self.db(0xCA); self._emit_u16(lbl)
    def jp_nc(self, lbl): self.db(0xD2); self._emit_u16(lbl)
    def jp_c(self, lbl):  self.db(0xDA); self._emit_u16(lbl)
    def call(self, lbl):  self.db(0xCD); self._emit_u16(lbl)

    def jr(self, lbl):    self._emit_rel8(0x18, lbl)
    def jr_nz(self, lbl): self._emit_rel8(0x20, lbl)
    def jr_z(self, lbl):  self._emit_rel8(0x28, lbl)
    def jr_nc(self, lbl): self._emit_rel8(0x30, lbl)
    def jr_c(self, lbl):  self._emit_rel8(0x38, lbl)
    def djnz(self, lbl):  self._emit_rel8(0x10, lbl)

    def finalize(self, pad_size: int) -> bytes:
        for off, kind, target, base_pc in self.fixups:
            if target not in self.labels:
                raise KeyError(f"Unresolved Z80 label: {target}")
            addr = self.labels[target]
            if kind == "abs16":
                self.buf[off] = addr & 0xFF
                self.buf[off + 1] = (addr >> 8) & 0xFF
            elif kind == "rel8":
                rel = addr - base_pc
                if not (-128 <= rel <= 127):
                    raise ValueError(f"Z80 relative branch to {target} out of range ({rel})")
                self.buf[off] = rel & 0xFF
        if len(self.buf) > pad_size:
            raise ValueError(f"Z80 binary ({len(self.buf)} B) exceeds {pad_size} B")
        return bytes(self.buf) + (b"\xFF" * (pad_size - len(self.buf)))


def _pack_palettes_512b(pal_list_16x16) -> bytes:
    out = bytearray()
    for pal in pal_list_16x16:
        words = list(pal) + [0] * (16 - len(pal))
        for w in words[:16]:
            out.append(w & 0xFF)
            out.append((w >> 8) & 0xFF)
    assert len(out) == 512
    return bytes(out)


# ============================================================================
# 1. PURE Z80 9-BIT CARTRIDGE: "Z80 Star Swarm 9-Bit.jez"
#    100% Real Z84C00 Z80 Machine Code @ 4.00 MHz (W65C02S Tri-Stated!)
# ============================================================================
def build_z80_star_swarm_jez(chr_8k: bytes) -> bytes:
    z = Z80Asm(org=0x0000)

    # Z80 Hardware I/O Ports
    P_SYS_CTRL   = 0x01
    P_PAD0_LO    = 0x08
    P_JPU_CTRL   = 0x10
    P_BG1_SCR_XL = 0x18
    P_BG1_SCR_XH = 0x19
    P_DMA_SRCL   = 0x20
    P_DMA_SRCH   = 0x21
    P_DMA_DSTL   = 0x22
    P_DMA_DSTH   = 0x23
    P_DMA_LENL   = 0x24
    P_DMA_LENH   = 0x25
    P_DMA_EXEC   = 0x26
    P_Z80_CTRL   = 0x34
    P_JAPU_CH0   = 0x40
    P_JAPU_CH1   = 0x48
    P_JAPU_CH2   = 0x50
    P_JAPU_CH4   = 0x60
    P_JAPU_CH5   = 0x68
    P_VADDR_LO   = 0x80
    P_VADDR_HI   = 0x81
    P_VDATA      = 0x82
    P_PADDR      = 0x83
    P_PDATA      = 0x84

    # Z80 Fast Work RAM ($C000-$DFFF)
    OAM_BUF      = 0xC000
    VAR_FRAME    = 0xC200
    VAR_SHIP_X   = 0xC201
    VAR_SHIP_Y   = 0xC202
    VAR_FIRE_CD  = 0xC203
    VAR_SCR_X    = 0xC204
    VAR_SCR_XH   = 0xC205
    VAR_SCORE0   = 0xC206  # 4 decimal digits (thousands..ones)
    VAR_SFX_T    = 0xC20A
    VAR_MUSIC_T  = 0xC20B
    VAR_MUSIC_S  = 0xC20C
    VAR_BOLTS    = 0xC210  # 4 bolts x 2 bytes (y, x); y >= 0xF0 means inactive
    VAR_ALIENS   = 0xC220  # 16 aliens alive byte (1=alive, 0=hit)

    # --- $0000: Z80 Cold Reset Vector ---
    z.di()
    z.ld_sp(0xDFF0)
    z.jp("boot_start")

    # --- $0038: Z80 IM 1 VBlank Interrupt Vector (60 Hz) ---
    z.pad_to(0x0038)
    z.jp("vblank_isr")

    # --- $0066: Z80 /NMI Vector ---
    z.pad_to(0x0066)
    z.retn()

    # --- Main Initialization ---
    z.label("boot_start")
    z.im1()
    z.ld_r_n("A", 0x07)         # Turbo + 9-Bit JPU + 6-Ch Stereo JAPU
    z.out_a(P_SYS_CTRL)
    z.ld_r_n("A", 0x05)         # Z80_RUN | Z80_VBL_INT
    z.out_a(P_Z80_CTRL)

    # Clear Z80 Work RAM ($C000..$C2FF): OAM=$F8, vars=$00
    z.ld_hl(OAM_BUF)
    z.ld_de(OAM_BUF + 1)
    z.ld_bc(511)
    z.ld_r_n("(HL)", 0xF8)
    z.ldir()

    z.ld_hl(0xC200)
    z.ld_de(0xC201)
    z.ld_bc(0x00FF)
    z.ld_r_n("(HL)", 0x00)
    z.ldir()

    # Upload 512 bytes of 9-Bit RGB333 ($0RGB) Palettes via two Z80 OTIR bursts!
    z.xor_a_r("A")
    z.out_a(P_PADDR)
    z.ld_hl("z80_palettes")
    z.ld_r_n("C", P_PDATA)
    z.ld_r_n("B", 0)            # 256 bytes burst 1
    z.otir()
    z.ld_r_n("B", 0)            # 256 bytes burst 2 = 512 bytes!
    z.otir()

    # Clear BG0 ($8000..$9FFF = 8192 bytes)
    z.xor_a_r("A")
    z.out_a(P_VADDR_LO)
    z.ld_r_n("A", 0x80)
    z.out_a(P_VADDR_HI)
    z.ld_r_n("D", 32)
    z.label("clr_bg0_outer")
    z.ld_r_n("B", 0)
    z.xor_a_r("A")
    z.label("clr_bg0_inner")
    z.out_a(P_VDATA)
    z.djnz("clr_bg0_inner")
    z.dec_r("D")
    z.jr_nz("clr_bg0_outer")

    # Populate BG1 ($A000..$BFFF): 9-Bit Twinkling Starfield + Dusk Ridge + Neon Cyber-Grid!
    z.xor_a_r("A")
    z.out_a(P_VADDR_LO)
    z.ld_r_n("A", 0xA0)
    z.out_a(P_VADDR_HI)
    z.ld_r_n("E", 0)            # Row 0..31
    z.label("bg1_row_lp")
    z.ld_r_n("D", 0)            # Col 0..63
    z.label("bg1_col_lp")
    z.ld_r_r("A", "E")
    z.cp_a(21)
    z.jr_z("bg1_ridge")
    z.jr_nc("bg1_grid")

    # Rows 0..20: Sparse starfield using (row*5 + col*3) & 0x1F == 0 or 7
    z.cp_a(3)
    z.jr_c("bg1_empty")
    z.add_a_r("D")
    z.xor_a_r("E")
    z.and_a(0x0F)
    z.cp_a(0x03)
    z.jr_z("bg1_star_a")
    z.cp_a(0x0B)
    z.jr_z("bg1_star_b")

    z.label("bg1_empty")
    z.xor_a_r("A")
    z.out_a(P_VDATA)
    z.out_a(P_VDATA)
    z.jr("bg1_next")

    z.label("bg1_star_a")
    z.ld_r_n("A", 67)
    z.out_a(P_VDATA)
    z.ld_r_n("A", 3 << 2)       # Pal 3
    z.out_a(P_VDATA)
    z.jr("bg1_next")

    z.label("bg1_star_b")
    z.ld_r_n("A", 68)
    z.out_a(P_VDATA)
    z.ld_r_n("A", 3 << 2)
    z.out_a(P_VDATA)
    z.jr("bg1_next")

    z.label("bg1_ridge")
    z.ld_r_r("A", "D")
    z.and_a(0x01)
    z.add_a(70)                 # Tile 70 / 71 mountain ridge
    z.out_a(P_VDATA)
    z.ld_r_n("A", 4 << 2)
    z.out_a(P_VDATA)
    z.jr("bg1_next")

    z.label("bg1_grid")
    z.ld_r_r("A", "E")
    z.cp_a(27)
    z.jr_nc("bg1_empty")
    z.ld_r_n("A", 69)           # Neon grid tile 69
    z.out_a(P_VDATA)
    z.ld_r_n("A", 4 << 2)
    z.out_a(P_VDATA)

    z.label("bg1_next")
    z.inc_r("D")
    z.ld_r_r("A", "D")
    z.cp_a(64)
    z.jr_c("bg1_col_lp")
    z.inc_r("E")
    z.ld_r_r("A", "E")
    z.cp_a(32)
    z.jr_c("bg1_row_lp")

    # Draw BG0 HUD Strings
    z.ld_bc(0x8000 + (1 * 64 + 2) * 2)
    z.ld_hl("str_z80_hdr")
    z.ld_r_n("E", 1 << 2)
    z.call("z80_print_bg0")

    z.ld_bc(0x8000 + (2 * 64 + 2) * 2)
    z.ld_hl("str_z80_sub")
    z.ld_r_n("E", 2 << 2)
    z.call("z80_print_bg0")

    z.ld_bc(0x8000 + (28 * 64 + 2) * 2)
    z.ld_hl("str_z80_ftr")
    z.ld_r_n("E", 0 << 2)
    z.call("z80_print_bg0")

    # Init Player Ship, 2 celebratory plasma bolts in flight, and 16-alien 9-bit Swarm!
    z.ld_r_n("A", 120)
    z.ld_mem_a(VAR_SHIP_X)
    z.ld_r_n("A", 184)
    z.ld_mem_a(VAR_SHIP_Y)

    # Inactive bolts = $F8, except bolt 0 & 1 active at boot so frame 1 is immediately exciting!
    z.ld_hl(VAR_BOLTS)
    z.ld_r_n("(HL)", 142); z.inc_hl(); z.ld_r_n("(HL)", 116); z.inc_hl()
    z.ld_r_n("(HL)", 112); z.inc_hl(); z.ld_r_n("(HL)", 128); z.inc_hl()
    z.ld_r_n("(HL)", 0xF8); z.inc_hl(); z.ld_r_n("(HL)", 0); z.inc_hl()
    z.ld_r_n("(HL)", 0xF8); z.inc_hl(); z.ld_r_n("(HL)", 0)

    z.call("respawn_aliens")

    # Enable BG0 + BG1 + Sprites and unmask Z80 VBlank Interrupts!
    z.ld_r_n("A", 0x07)
    z.out_a(P_JPU_CTRL)
    z.ei()

    z.label("idle_loop")
    z.halt()
    z.jp("idle_loop")

    # --- Helper: Print ASCIIZ at BG0 VADDR=BC, PaletteAttr=E ---
    z.label("z80_print_bg0")
    z.ld_r_r("A", "C")
    z.out_a(P_VADDR_LO)
    z.ld_r_r("A", "B")
    z.out_a(P_VADDR_HI)
    z.label("z80_pr_lp")
    z.ld_r_r("A", "(HL)")
    z.or_a_r("A")
    z.ret_z()
    z.sub_a(32)
    z.and_a(0x3F)
    z.out_a(P_VDATA)
    z.ld_r_r("A", "E")
    z.out_a(P_VDATA)
    z.inc_hl()
    z.jr("z80_pr_lp")

    # --- Helper: Respawn all 16 Alien Spheres ---
    z.label("respawn_aliens")
    z.ld_hl(VAR_ALIENS)
    z.ld_r_n("B", 16)
    z.ld_r_n("A", 1)
    z.label("resp_lp")
    z.ld_r_r("(HL)", "A")
    z.inc_hl()
    z.djnz("resp_lp")
    z.ret()

    # --- Helper: Add +25 to 4-digit BCD Score & Draw on BG0 Row 2 Col 8 ---
    z.label("add_score_25")
    z.ld_a_mem(VAR_SCORE0 + 3)
    z.add_a(5)
    z.cp_a(10)
    z.jr_c("sc_d3_ok")
    z.sub_a(10)
    z.ld_mem_a(VAR_SCORE0 + 3)
    z.ld_a_mem(VAR_SCORE0 + 2)
    z.inc_r("A")
    z.jr("sc_chk2")
    z.label("sc_d3_ok")
    z.ld_mem_a(VAR_SCORE0 + 3)
    z.ld_a_mem(VAR_SCORE0 + 2)
    z.label("sc_chk2")
    z.add_a(2)
    z.cp_a(10)
    z.jr_c("sc_d2_ok")
    z.sub_a(10)
    z.ld_mem_a(VAR_SCORE0 + 2)
    z.ld_a_mem(VAR_SCORE0 + 1)
    z.inc_r("A")
    z.cp_a(10)
    z.jr_c("sc_d1_ok")
    z.sub_a(10)
    z.ld_mem_a(VAR_SCORE0 + 1)
    z.ld_a_mem(VAR_SCORE0 + 0)
    z.inc_r("A")
    z.and_a(0x09)
    z.ld_mem_a(VAR_SCORE0 + 0)
    z.ret()
    z.label("sc_d1_ok")
    z.ld_mem_a(VAR_SCORE0 + 1)
    z.ret()
    z.label("sc_d2_ok")
    z.ld_mem_a(VAR_SCORE0 + 2)
    z.ret()

    # --- 60 Hz Z80 VBlank Interrupt Handler ($0038) ---
    z.label("vblank_isr")
    z.push_af()
    z.push_bc()
    z.push_de()
    z.push_hl()

    # 1. Advance frame counter & BG1 9-bit horizontal parallax scroll
    z.ld_hl(VAR_FRAME)
    z.inc_r("(HL)")

    z.ld_hl_mem(VAR_SCR_X)
    z.inc_hl()
    z.ld_mem_hl(VAR_SCR_X)
    z.ld_r_r("A", "L")
    z.out_a(P_BG1_SCR_XL)
    z.ld_r_r("A", "H")
    z.and_a(0x01)
    z.out_a(P_BG1_SCR_XH)

    # 2. Render live 4-digit Score on BG0 Row 2, Col 8
    z.ld_r_n("A", ((2 * 64 + 8) * 2) & 0xFF)
    z.out_a(P_VADDR_LO)
    z.ld_r_n("A", 0x80 | (((2 * 64 + 8) * 2) >> 8))
    z.out_a(P_VADDR_HI)
    z.ld_hl(VAR_SCORE0)
    z.ld_r_n("B", 4)
    z.label("draw_sc_lp")
    z.ld_r_r("A", "(HL)")
    z.add_a(16)                 # '0' - 32 = 16
    z.out_a(P_VDATA)
    z.ld_r_n("A", 2 << 2)
    z.out_a(P_VDATA)
    z.inc_hl()
    z.djnz("draw_sc_lp")

    # 3. Poll Gamepad 0 via Z80 IN A, ($08) & Move Starfighter
    z.in_a(P_PAD0_LO)
    z.ld_r_r("C", "A")

    # LEFT (bit 6 = $40)
    z.and_a(0x40)
    z.jr_z("no_left")
    z.ld_a_mem(VAR_SHIP_X)
    z.cp_a(14)
    z.jr_c("no_left")
    z.sub_a(2)
    z.ld_mem_a(VAR_SHIP_X)
    z.label("no_left")

    # RIGHT (bit 7 = $80)
    z.ld_r_r("A", "C")
    z.and_a(0x80)
    z.jr_z("no_right")
    z.ld_a_mem(VAR_SHIP_X)
    z.cp_a(234)
    z.jr_nc("no_right")
    z.add_a(2)
    z.ld_mem_a(VAR_SHIP_X)
    z.label("no_right")

    # UP (bit 4 = $10)
    z.ld_r_r("A", "C")
    z.and_a(0x10)
    z.jr_z("no_up")
    z.ld_a_mem(VAR_SHIP_Y)
    z.cp_a(120)
    z.jr_c("no_up")
    z.sub_a(2)
    z.ld_mem_a(VAR_SHIP_Y)
    z.label("no_up")

    # DOWN (bit 5 = $20)
    z.ld_r_r("A", "C")
    z.and_a(0x20)
    z.jr_z("no_down")
    z.ld_a_mem(VAR_SHIP_Y)
    z.cp_a(196)
    z.jr_nc("no_down")
    z.add_a(2)
    z.ld_mem_a(VAR_SHIP_Y)
    z.label("no_down")

    # FIRE (A=$01 or B=$02) with cooldown
    z.ld_a_mem(VAR_FIRE_CD)
    z.or_a_r("A")
    z.jr_z("chk_fire_btn")
    z.dec_r("A")
    z.ld_mem_a(VAR_FIRE_CD)
    z.jr("step_bolts")

    z.label("chk_fire_btn")
    z.ld_r_r("A", "C")
    z.and_a(0x03)
    z.jr_z("step_bolts")

    # Spawn free plasma bolt slot
    z.ld_hl(VAR_BOLTS)
    z.ld_r_n("B", 4)
    z.label("find_bolt")
    z.ld_r_r("A", "(HL)")
    z.cp_a(0xF0)
    z.jr_nc("spawn_here")
    z.inc_hl()
    z.inc_hl()
    z.djnz("find_bolt")
    z.jr("step_bolts")

    z.label("spawn_here")
    z.ld_a_mem(VAR_SHIP_Y)
    z.sub_a(6)
    z.ld_r_r("(HL)", "A")
    z.inc_hl()
    z.ld_a_mem(VAR_SHIP_X)
    z.ld_r_r("(HL)", "A")
    z.ld_r_n("A", 8)
    z.ld_mem_a(VAR_FIRE_CD)

    # Play stereo laser pulse on JAPU CH4
    z.ld_r_n("A", 0x90); z.out_a(P_JAPU_CH4 + 0)
    z.ld_r_n("A", 0x0A); z.out_a(P_JAPU_CH4 + 1)
    z.ld_r_n("A", 0xBB); z.out_a(P_JAPU_CH4 + 2)
    z.ld_r_n("A", 0xC1); z.out_a(P_JAPU_CH4 + 3)
    z.ld_r_n("A", 5);    z.ld_mem_a(VAR_SFX_T)

    # 4. Step Bolts Upward & Write Sprites 0..4 into $C000 OAM
    z.label("step_bolts")
    # Decay SFX channels
    z.ld_a_mem(VAR_SFX_T)
    z.or_a_r("A")
    z.jr_z("sfx_done")
    z.dec_r("A")
    z.ld_mem_a(VAR_SFX_T)
    z.jr_nz("sfx_done")
    z.xor_a_r("A")
    z.out_a(P_JAPU_CH4 + 3)
    z.out_a(P_JAPU_CH5 + 3)
    z.label("sfx_done")

    # Sprite 0 = Player 9-Bit Starfighter (Tile 72, Sprite Pal 8 -> attr=0)
    z.ld_hl(OAM_BUF)
    z.ld_a_mem(VAR_SHIP_Y); z.ld_r_r("(HL)", "A"); z.inc_hl()
    z.ld_r_n("(HL)", 72);   z.inc_hl()
    z.ld_r_n("(HL)", 0x00); z.inc_hl()
    z.ld_a_mem(VAR_SHIP_X); z.ld_r_r("(HL)", "A"); z.inc_hl()

    # Sprites 1..4 = Plasma Bolts (Tile 73, Sprite Pal 9 -> attr=1)
    z.ld_de(VAR_BOLTS)
    z.ld_r_n("B", 4)
    z.label("bolt_oam_lp")
    z.ld_a_de()
    z.cp_a(0xF0)
    z.jr_nc("bolt_inactive")
    z.sub_a(4)
    z.cp_a(28)
    z.jr_nc("bolt_keep")
    z.ld_r_n("A", 0xF8)
    z.label("bolt_keep")
    z.ld_de_a()
    z.label("bolt_inactive")
    z.ld_r_r("(HL)", "A"); z.inc_hl()      # Y
    z.ld_r_n("(HL)", 73);  z.inc_hl()      # Tile 73
    z.ld_r_n("(HL)", 0x01); z.inc_hl()     # Sprite Pal 9
    z.inc_de()
    z.ld_a_de()
    z.ld_r_r("(HL)", "A"); z.inc_hl()      # X
    z.inc_de()
    z.djnz("bolt_oam_lp")

    # 5. Update 16-Alien 9-Bit Shaded Swarm (Sprites 5..20) + Collision Check!
    # Swarm weave offset C = sine[(frame >> 1) & 31]
    z.ld_a_mem(VAR_FRAME)
    z.rrca()
    z.and_a(0x1F)
    z.ld_hl("swarm_sine_x")
    z.add_a_r("L")
    z.ld_r_r("L", "A")
    z.jr_nc("sin_nc")
    z.inc_r("H")
    z.label("sin_nc")
    z.ld_r_r("C", "(HL)")       # C = horizontal weave offset (8..40)

    z.ld_hl(OAM_BUF + 20)       # Sprite 5
    z.ld_de(VAR_ALIENS)
    z.ld_r_n("B", 0)            # Alien index 0..15; E_alive_count in stack/var
    z.label("alien_lp")
    z.ld_a_de()
    z.or_a_r("A")
    z.jp_z("alien_dead")

    # Compute Alien X = C + (idx & 7) * 24, Alien Y = 50/76
    z.push_de()
    z.ld_r_r("A", "B")
    z.and_a(0x07)
    z.sla_a(); z.sla_a(); z.sla_a()  # *8
    z.ld_r_r("D", "A")
    z.sla_a()                        # *16
    z.add_a_r("D")                   # *24
    z.add_a_r("C")                   # + weave X
    z.ld_r_r("E", "A")               # E = Alien X

    z.ld_r_r("A", "B")
    z.and_a(0x08)
    z.jr_z("row0_y")
    z.ld_r_n("A", 76)
    z.jr("row_y_add")
    z.label("row0_y")
    z.ld_r_n("A", 50)
    z.label("row_y_add")
    z.ld_r_r("D", "A")               # D = Alien Y

    # Check against Bolt 0 & Bolt 1..3
    z.push_hl()
    z.push_bc()
    z.ld_hl(VAR_BOLTS)
    z.ld_r_n("B", 4)
    z.label("hit_chk_lp")
    z.ld_r_r("A", "(HL)")            # bolt Y
    z.cp_a(0xF0)
    z.jr_nc("hit_next_b")
    # |bolt_y - alien_y| < 10 -> (bolt_y + 6 - alien_y) < 14
    z.add_a(6)
    z.sub_a_r("D")
    z.cp_a(14)
    z.jr_nc("hit_next_b")
    z.inc_hl()
    z.ld_r_r("A", "(HL)")            # bolt X
    z.dec_hl()
    z.add_a(6)
    z.sub_a_r("E")
    z.cp_a(14)
    z.jr_nc("hit_next_b")

    # HIT! Deactivate bolt, mark alien destroyed, add +25 score, play explosion synth!
    z.ld_r_n("(HL)", 0xF8)
    z.pop_bc()
    z.pop_hl()
    z.pop_de()
    z.xor_a_r("A")
    z.ld_de_a()
    z.push_hl()
    z.push_de()
    z.push_bc()
    z.call("add_score_25")
    z.ld_r_n("A", 0x30); z.out_a(P_JAPU_CH5 + 0)
    z.ld_r_n("A", 0x02); z.out_a(P_JAPU_CH5 + 1)
    z.ld_r_n("A", 0xDD); z.out_a(P_JAPU_CH5 + 2)
    z.ld_r_n("A", 0xC5); z.out_a(P_JAPU_CH5 + 3)
    z.ld_r_n("A", 10);   z.ld_mem_a(VAR_SFX_T)
    z.pop_bc()
    z.pop_de()
    z.pop_hl()
    z.jr("alien_dead")

    z.label("hit_next_b")
    z.inc_hl()
    z.inc_hl()
    z.djnz("hit_chk_lp")

    z.pop_bc()
    z.pop_hl()
    # Emit live 9-Bit Shaded Alien Sphere Sprite (Tile 74, Palettes 10..13 = attr 2..5)
    z.ld_r_r("(HL)", "D"); z.inc_hl()
    z.ld_r_n("(HL)", 74);  z.inc_hl()
    z.ld_r_r("A", "B")
    z.and_a(0x03)
    z.add_a(2)
    z.ld_r_r("(HL)", "A"); z.inc_hl()
    z.ld_r_r("(HL)", "E"); z.inc_hl()
    z.pop_de()
    z.jr("alien_nx")

    z.label("alien_dead")
    z.ld_r_n("(HL)", 0xF8); z.inc_hl()
    z.ld_r_n("(HL)", 74);   z.inc_hl()
    z.ld_r_n("(HL)", 0);    z.inc_hl()
    z.ld_r_n("(HL)", 0);    z.inc_hl()

    z.label("alien_nx")
    z.inc_de()
    z.inc_r("B")
    z.ld_r_r("A", "B")
    z.cp_a(16)
    z.jp_c("alien_lp")

    # Respawn wave if all 16 aliens cleared!
    z.ld_hl(VAR_ALIENS)
    z.ld_r_n("B", 16)
    z.xor_a_r("A")
    z.label("chk_any_alive")
    z.or_a_r("(HL)")
    z.inc_hl()
    z.djnz("chk_any_alive")
    z.or_a_r("A")
    z.jr_nz("wave_still_on")
    z.call("respawn_aliens")
    z.label("wave_still_on")

    # 6. Z80 3-Channel Stereo Synth Sequencer (120 BPM driving arcade bass + stereo arpeggio)
    z.ld_a_mem(VAR_MUSIC_T)
    z.or_a_r("A")
    z.jr_z("music_step")
    z.dec_r("A")
    z.ld_mem_a(VAR_MUSIC_T)
    z.jr("do_oam_dma")

    z.label("music_step")
    z.ld_r_n("A", 7)
    z.ld_mem_a(VAR_MUSIC_T)
    z.ld_a_mem(VAR_MUSIC_S)
    z.inc_r("A")
    z.and_a(0x0F)
    z.ld_mem_a(VAR_MUSIC_S)
    z.sla_a()
    z.ld_r_r("C", "A")
    z.ld_r_n("B", 0)

    # CH0 Stereo Bass (Preset 7 Crispy Bass)
    z.ld_hl("z80_bass_notes")
    z.add_hl_bc()
    z.ld_r_r("A", "(HL)"); z.out_a(P_JAPU_CH0 + 0); z.inc_hl()
    z.ld_r_r("A", "(HL)"); z.out_a(P_JAPU_CH0 + 1)
    z.ld_r_n("A", 0xAA);   z.out_a(P_JAPU_CH0 + 2)
    z.ld_r_n("A", 0xC7);   z.out_a(P_JAPU_CH0 + 3)

    # CH1 Left-Panned Lead Arp (Preset 1 Saw) & CH2 Right-Panned Harmony (Preset 6 Organ)
    z.ld_hl("z80_arp_notes")
    z.add_hl_bc()
    z.ld_r_r("E", "(HL)"); z.inc_hl()
    z.ld_r_r("D", "(HL)")
    z.ld_r_r("A", "E");  z.out_a(P_JAPU_CH1 + 0)
    z.ld_r_r("A", "D");  z.out_a(P_JAPU_CH1 + 1)
    z.ld_r_n("A", 0xB4); z.out_a(P_JAPU_CH1 + 2)
    z.ld_r_n("A", 0xC1); z.out_a(P_JAPU_CH1 + 3)

    z.srl_a()  # harmless
    z.ld_r_r("A", "E");  z.add_a(3); z.out_a(P_JAPU_CH2 + 0)
    z.ld_r_r("A", "D");  z.out_a(P_JAPU_CH2 + 1)
    z.ld_r_n("A", 0x4B); z.out_a(P_JAPU_CH2 + 2)
    z.ld_r_n("A", 0xC6); z.out_a(P_JAPU_CH2 + 3)

    # 7. Trigger Hardware OAM DMA from Z80 $C000 -> JPU 512-byte OAM!
    z.label("do_oam_dma")
    z.xor_a_r("A")
    z.out_a(P_DMA_SRCL)
    z.ld_r_n("A", 0xC0)
    z.out_a(P_DMA_SRCH)
    z.xor_a_r("A")
    z.out_a(P_DMA_DSTL)
    z.out_a(P_DMA_DSTH)
    z.out_a(P_DMA_LENL)
    z.ld_r_n("A", 0x02)
    z.out_a(P_DMA_LENH)
    z.ld_r_n("A", 0x01)         # Target 1 = JPU 512B OAM
    z.out_a(P_DMA_EXEC)

    z.pop_hl()
    z.pop_de()
    z.pop_bc()
    z.pop_af()
    z.ei()
    z.reti()

    # --- Read-Only Strings, Tables & 9-Bit Palettes ---
    z.label("str_z80_hdr")
    z.asciiz("Z84C00 Z80 @ 4.00MHZ  9-BIT")
    z.label("str_z80_sub")
    z.asciiz("SCORE:0000  Z80-OTIR SWARM")
    z.label("str_z80_ftr")
    z.asciiz("DPAD:FLY   A/Z:PLASMA FIRE")

    z.label("swarm_sine_x")
    sine32 = [int(round(26 + 16 * math.sin(2 * math.pi * i / 32.0))) for i in range(32)]
    z.db(*sine32)

    z.label("z80_bass_notes")
    for hz in [110, 110, 146.8, 110, 164.8, 146.8, 130.8, 98.0,
               110, 110, 146.8, 164.8, 196.0, 164.8, 146.8, 130.8]:
        z.dw(int(round(hz * 65536.0 / 48000.0)))

    z.label("z80_arp_notes")
    for hz in [440, 523.3, 659.3, 880, 587.3, 698.5, 880, 1046.5,
               523.3, 659.3, 784.0, 987.8, 440, 659.3, 523.3, 784.0]:
        z.dw(int(round(hz * 65536.0 / 48000.0)))

    z.label("z80_palettes")
    pals = [
        # BG 0..7
        [0x0001, 0x0000, 0x0456, 0x0677, 0x0777],
        [0x0001, 0x0012, 0x0157, 0x0377, 0x0777],
        [0x0001, 0x0210, 0x0640, 0x0761, 0x0774],
        [0x0001, 0x0124, 0x0246, 0x0467, 0x0777, 0x0757],
        [0x0001, 0x0103, 0x0305, 0x0517, 0x0737, 0x0767],
        [0x0001, 0x0021, 0x0163, 0x0375, 0x0676],
        [0x0001, 0x0302, 0x0752, 0x0775, 0x0777],
        [0x0001, 0x0112, 0x0234, 0x0456, 0x0777],
        # Sprite 8: 10-color 9-Bit Player Starfighter
        [0x0000, 0x0112, 0x0234, 0x0345, 0x0147, 0x0267, 0x0577, 0x0777,
         0x0730, 0x0761, 0x0774, 0x0714, 0x0747, 0x0474, 0x0677, 0x0777],
        # Sprite 9: Cyan-White Plasma Bolts
        [0x0000, 0,0,0,0,0,0,0, 0,0,0, 0x0157, 0x0377, 0x0577, 0x0677, 0x0777],
        # Sprite 10: Ruby-Solar 3D Shaded Sphere
        [0x0000, 0x0200, 0x0401, 0x0611, 0x0721, 0x0742, 0x0763, 0x0775,
         0,0,0,0,0,0,0, 0x0777],
        # Sprite 11: Emerald-Aqua 3D Shaded Sphere
        [0x0000, 0x0021, 0x0042, 0x0063, 0x0174, 0x0375, 0x0576, 0x0677,
         0,0,0,0,0,0,0, 0x0777],
        # Sprite 12: Violet-Neon 3D Shaded Sphere
        [0x0000, 0x0203, 0x0305, 0x0516, 0x0627, 0x0747, 0x0767, 0x0777,
         0,0,0,0,0,0,0, 0x0777],
        # Sprite 13: Cyber-Gold 3D Shaded Sphere
        [0x0000, 0x0210, 0x0420, 0x0630, 0x0750, 0x0761, 0x0773, 0x0776,
         0,0,0,0,0,0,0, 0x0777],
        [0x0000],
        [0x0000],
    ]
    z.db(_pack_palettes_512b(pals))

    prg_16k = z.finalize(16384)
    hdr = bytearray(16)
    hdr[0:4] = b"JEZ\x1A"
    hdr[4] = 0x01
    hdr[5] = 2                  # 2 x 8KB PRG banks
    hdr[6] = len(chr_8k) // 8192
    hdr[7] = 1                  # 1 x 8KB WRAM
    hdr[8] = 0x06               # 4.00 MHz + 9-Bit JPU & JAPU
    return bytes(hdr) + prg_16k + chr_8k


# ============================================================================
# 2. ASYMMETRIC DUAL-CPU CARTRIDGE: "Dual-CPU 6502+Z80 Co-Op.jes"
#    U1A: W65C02S @ 3.58 MHz (9-Bit Oscilloscope, VU Meters & Interactive UI)
#    U1B: Z84C00  @ 4.00 MHz (Real-Time Wavetable Morph DSP + 6-Ch Synth)
# ============================================================================
def _build_z80_coop_coprocessor_16k() -> bytes:
    """
    16 KB Z80 firmware placed in PRG Banks 0 & 1 (mapped at Z80 $0000-$3FFF).
    Shares 8 KB Dual-CPU WRAM ($E000-$FFFF on Z80 == $6000-$7FFF on 65C02)
    and Hardware Mailbox Ports $38-$3F ($4138-$413F on 65C02)!
    """
    z = Z80Asm(org=0x0000)

    P_WHOAMI    = 0x37
    P_MBOX0_KEY = 0x38          # 65C02 -> Z80 pitch transpose (0..7)
    P_MBOX1_SPD = 0x39          # 65C02 -> Z80 morph speed (1..8)
    P_MBOX2_FRM = 0x3A          # Z80 -> 65C02 VBlank counter
    P_MBOX3_STP = 0x3B          # Z80 -> 65C02 sequencer step (0..15)
    P_MBOX4_NMI = 0x3C          # Z80 -> 65C02 /NMI stinger count
    P_MBOX5_ID  = 0x3D          # Z80 -> 65C02 Z80 hardware bus ID ($80)
    P_JAPU_BASE = 0x40
    P_WT_IDX    = 0x88
    P_WT_DATA   = 0x89

    # Shared Dual-CPU WRAM ($E100 on Z80 == $6100 on 65C02!)
    SH_DSP_CNT  = 0xE100        # 16-bit live Z80 scanline DSP loop counter
    SH_MORPH    = 0xE102        # Current Z80 waveform morph phase
    SH_VU       = 0xE110        # 6 bytes: live VU levels (0..15) for CH0..CH5
    SH_WAVE32   = 0xE120        # 32 bytes: signed waveform samples (-48..+48)

    LOC_TICK    = 0xC100
    LOC_STEP    = 0xC101
    LOC_STING   = 0xC102
    LOC_NMI_CNT = 0xC103
    LOC_VBL_CNT = 0xC104

    # $0000: Z80 Cold Reset
    z.di()
    z.ld_sp(0xDFF0)
    z.jp("coop_z80_init")

    # $0038: Z80 IM 1 VBlank Interrupt (60 Hz Synth & OTIR Wavetable Upload)
    z.pad_to(0x0038)
    z.jp("coop_z80_vblank")

    # $0066: Z80 /NMI Handler (Triggered directly by W65C02S writing $02 to $4136!)
    z.pad_to(0x0066)
    z.jp("coop_z80_nmi")

    z.label("coop_z80_init")
    z.im1()
    # Report hardware CPU_WHOAMI ($80) into MAILBOX5 so 65C02 verifies live Z80 silicon!
    z.in_a(P_WHOAMI)
    z.out_a(P_MBOX5_ID)

    # Zero Z80 local state & shared telemetry block
    z.xor_a_r("A")
    for addr in [LOC_TICK, LOC_STEP, LOC_STING, LOC_NMI_CNT, LOC_VBL_CNT,
                 SH_DSP_CNT, SH_DSP_CNT + 1, SH_MORPH]:
        z.ld_mem_a(addr)

    z.ld_r_n("A", 10)
    for ch in range(6):
        z.ld_mem_a(SH_VU + ch)

    # Seed initial waveform & enable interrupts
    z.call("synthesize_wave32")
    z.ei()

    # Continuous Scanline DSP Worker Loop: counts real Z80 scanline slices between VBlanks!
    z.label("dsp_scanline_loop")
    z.ld_hl_mem(SH_DSP_CNT)
    z.inc_hl()
    z.ld_mem_hl(SH_DSP_CNT)
    z.jp("dsp_scanline_loop")

    # --- Real-Time Z80 Harmonic / PWM Morphing Waveform Synthesizer ---
    # Synthesizes 32 signed samples into Shared WRAM $E120..$E13F:
    #   sample[i] = sine32[(i + phase) & 31] + (tri32[(i*2 + (phase>>1)) & 31] >> 1)
    z.label("synthesize_wave32")
    z.ld_a_mem(SH_MORPH)
    z.ld_r_r("C", "A")          # C = morph phase
    z.ld_de(SH_WAVE32)
    z.ld_r_n("B", 0)            # sample index 0..31
    z.label("wave_gen_lp")
    # Fundamental: sine32[(B + (C >> 2)) & 31]
    z.ld_r_r("A", "C")
    z.rrca(); z.rrca()
    z.and_a(0x1F)
    z.add_a_r("B")
    z.and_a(0x1F)
    z.ld_hl("dsp_sine32")
    z.add_a_r("L")
    z.ld_r_r("L", "A")
    z.jr_nc("wg_nc1")
    z.inc_r("H")
    z.label("wg_nc1")
    z.ld_r_r("A", "(HL)")       # -48..+48
    z.push_af()

    # 2nd Harmonic FM/PWM bite: tri32[(B*2 + (C >> 1)) & 31]
    z.ld_r_r("A", "C")
    z.rrca()
    z.and_a(0x1F)
    z.ld_r_r("L", "A")
    z.ld_r_r("A", "B")
    z.add_a_r("A")
    z.add_a_r("L")
    z.and_a(0x1F)
    z.ld_hl("dsp_tri32")
    z.add_a_r("L")
    z.ld_r_r("L", "A")
    z.jr_nc("wg_nc2")
    z.inc_r("H")
    z.label("wg_nc2")
    z.ld_r_r("L", "(HL)")       # -32..+32
    z.pop_af()
    z.add_a_r("L")              # combined -80..+80 (fits signed int8!)
    z.ld_de_a()
    z.inc_de()
    z.inc_r("B")
    z.ld_r_r("A", "B")
    z.cp_a(32)
    z.jr_c("wave_gen_lp")
    z.ret()

    # --- 60 Hz VBlank ISR ($0038): OTIR Wavetable Upload + 6-Ch Stereo Synth ---
    z.label("coop_z80_vblank")
    z.push_af()
    z.push_bc()
    z.push_de()
    z.push_hl()

    # Increment VBlank counter & publish to MAILBOX2
    z.ld_a_mem(LOC_VBL_CNT)
    z.inc_r("A")
    z.ld_mem_a(LOC_VBL_CNT)
    z.out_a(P_MBOX2_FRM)

    # Advance morph phase by MAILBOX1 speed (default 2 if 0)
    z.in_a(P_MBOX1_SPD)
    z.and_a(0x07)
    z.jr_nz("spd_ok")
    z.ld_r_n("A", 2)
    z.label("spd_ok")
    z.ld_hl(SH_MORPH)
    z.add_a_r("(HL)")
    z.ld_r_r("(HL)", "A")

    # Synthesize fresh morphed 32-byte waveform atomically inside VBlank (zero mid-buffer clicks!)
    z.call("synthesize_wave32")

    # Blast 32-byte morphed waveform from Shared WRAM $E120 -> JAPU Wavetable 0 via Z80 OTIR!
    z.xor_a_r("A")
    z.out_a(P_WT_IDX)
    z.ld_hl(SH_WAVE32)
    z.ld_r_n("C", P_WT_DATA)
    z.ld_r_n("B", 32)
    z.otir()

    # Decay VU bars smoothly every 2 frames
    z.ld_a_mem(LOC_VBL_CNT)
    z.and_a(0x01)
    z.jr_nz("skip_vu_decay")
    z.ld_hl(SH_VU)
    z.ld_r_n("B", 6)
    z.label("vu_dec_lp")
    z.ld_r_r("A", "(HL)")
    z.cp_a(3)
    z.jr_c("vu_floor")
    z.dec_r("A")
    z.ld_r_r("(HL)", "A")
    z.label("vu_floor")
    z.inc_hl()
    z.djnz("vu_dec_lp")
    z.label("skip_vu_decay")

    # Decay NMI brass stinger on CH5
    z.ld_a_mem(LOC_STING)
    z.or_a_r("A")
    z.jr_z("no_sting_dec")
    z.dec_r("A")
    z.ld_mem_a(LOC_STING)
    z.jr_nz("no_sting_dec")
    z.xor_a_r("A")
    z.out_a(P_JAPU_BASE + 5 * 8 + 3)
    z.label("no_sting_dec")

    # Step 16-note 6-channel stereo sequencer every 7 frames
    z.ld_a_mem(LOC_TICK)
    z.or_a_r("A")
    z.jp_z("seq_advance")
    z.dec_r("A")
    z.ld_mem_a(LOC_TICK)
    z.jp("vbl_done")

    z.label("seq_advance")
    z.ld_r_n("A", 6)
    z.ld_mem_a(LOC_TICK)

    z.ld_a_mem(LOC_STEP)
    z.inc_r("A")
    z.and_a(0x0F)
    z.ld_mem_a(LOC_STEP)
    z.out_a(P_MBOX3_STP)
    z.ld_r_r("E", "A")          # E = step (0..15)

    # Read interactive pitch transpose (0..7) from 65C02 via MAILBOX0!
    z.in_a(P_MBOX0_KEY)
    z.and_a(0x07)
    z.add_a_r("E")
    z.and_a(0x0F)
    z.sla_a()
    z.ld_r_r("C", "A")
    z.ld_r_n("B", 0)

    # CH0: Custom Z80-Morphed Wavetable 0 (wave select 8 -> $C8), Center-Left Stereo
    z.ld_hl("coop_lead_notes")
    z.add_hl_bc()
    z.ld_r_r("E", "(HL)"); z.inc_hl()
    z.ld_r_r("D", "(HL)")
    z.ld_r_r("A", "E");  z.out_a(P_JAPU_BASE + 0 * 8 + 0)
    z.ld_r_r("A", "D");  z.out_a(P_JAPU_BASE + 0 * 8 + 1)
    z.ld_r_n("A", 0xD8); z.out_a(P_JAPU_BASE + 0 * 8 + 2)
    z.ld_r_n("A", 0xC8); z.out_a(P_JAPU_BASE + 0 * 8 + 3)  # Custom Wavetable 0!
    z.ld_r_n("A", 15);   z.ld_mem_a(SH_VU + 0)

    # CH1: Stereo Detuned Custom Wavetable 0 Chorus, Center-Right
    z.ld_r_r("A", "E");  z.add_a(4); z.out_a(P_JAPU_BASE + 1 * 8 + 0)
    z.ld_r_r("A", "D");  z.out_a(P_JAPU_BASE + 1 * 8 + 1)
    z.ld_r_n("A", 0x7D); z.out_a(P_JAPU_BASE + 1 * 8 + 2)
    z.ld_r_n("A", 0xC8); z.out_a(P_JAPU_BASE + 1 * 8 + 3)
    z.ld_r_n("A", 13);   z.ld_mem_a(SH_VU + 1)

    # CH2: Driving Bassline (Preset 7 Crispy Bass)
    z.ld_hl("coop_bass_notes")
    z.add_hl_bc()
    z.ld_r_r("A", "(HL)"); z.out_a(P_JAPU_BASE + 2 * 8 + 0); z.inc_hl()
    z.ld_r_r("A", "(HL)"); z.out_a(P_JAPU_BASE + 2 * 8 + 1)
    z.ld_r_n("A", 0xCC);   z.out_a(P_JAPU_BASE + 2 * 8 + 2)
    z.ld_r_n("A", 0xC7);   z.out_a(P_JAPU_BASE + 2 * 8 + 3)
    z.ld_r_n("A", 14);     z.ld_mem_a(SH_VU + 2)

    # CH3: High Shimmer Arp (Preset 4 Smooth Triangle), Wide Left
    z.ld_hl("coop_arp_notes")
    z.add_hl_bc()
    z.ld_r_r("A", "(HL)"); z.out_a(P_JAPU_BASE + 3 * 8 + 0); z.inc_hl()
    z.ld_r_r("A", "(HL)"); z.out_a(P_JAPU_BASE + 3 * 8 + 1)
    z.ld_r_n("A", 0xC4);   z.out_a(P_JAPU_BASE + 3 * 8 + 2)
    z.ld_r_n("A", 0xC4);   z.out_a(P_JAPU_BASE + 3 * 8 + 3)
    z.ld_r_n("A", 12);     z.ld_mem_a(SH_VU + 3)

    # CH4: Warm Pad Fifth (Preset 6 Hollow Organ), Wide Right
    z.ld_hl("coop_pad_notes")
    z.add_hl_bc()
    z.ld_r_r("A", "(HL)"); z.out_a(P_JAPU_BASE + 4 * 8 + 0); z.inc_hl()
    z.ld_r_r("A", "(HL)"); z.out_a(P_JAPU_BASE + 4 * 8 + 1)
    z.ld_r_n("A", 0x4A);   z.out_a(P_JAPU_BASE + 4 * 8 + 2)
    z.ld_r_n("A", 0xC6);   z.out_a(P_JAPU_BASE + 4 * 8 + 3)
    z.ld_r_n("A", 10);     z.ld_mem_a(SH_VU + 4)

    z.label("vbl_done")
    z.pop_hl()
    z.pop_de()
    z.pop_bc()
    z.pop_af()
    z.ei()
    z.reti()

    # --- Hardware 65C02 -> Z80 /NMI Handler ($0066): Plays FM Brass Fanfare Hit! ---
    z.label("coop_z80_nmi")
    z.push_af()
    z.ld_a_mem(LOC_NMI_CNT)
    z.inc_r("A")
    z.ld_mem_a(LOC_NMI_CNT)
    z.out_a(P_MBOX4_NMI)

    z.ld_r_n("A", 0xC0); z.out_a(P_JAPU_BASE + 5 * 8 + 0)
    z.ld_r_n("A", 0x04); z.out_a(P_JAPU_BASE + 5 * 8 + 1)
    z.ld_r_n("A", 0xFF); z.out_a(P_JAPU_BASE + 5 * 8 + 2)
    z.ld_r_n("A", 0xC5); z.out_a(P_JAPU_BASE + 5 * 8 + 3)
    z.ld_r_n("A", 14);   z.ld_mem_a(LOC_STING)
    z.ld_r_n("A", 15);   z.ld_mem_a(SH_VU + 5)
    z.pop_af()
    z.retn()

    # --- DSP & Note Tables ---
    z.label("dsp_sine32")
    z.db(*[(int(round(46 * math.sin(2 * math.pi * i / 32.0))) & 0xFF) for i in range(32)])

    z.label("dsp_tri32")
    tri = [(-30 + i * 4) if i < 16 else (30 - (i - 16) * 4) for i in range(32)]
    z.db(*[(v & 0xFF) for v in tri])

    def emit_hz(lbl, notes):
        z.label(lbl)
        for hz in notes:
            z.dw(int(round(hz * 65536.0 / 48000.0)))

    emit_hz("coop_lead_notes", [
        261.6, 329.6, 392.0, 523.3, 493.9, 392.0, 329.6, 392.0,
        293.7, 349.2, 440.0, 587.3, 523.3, 440.0, 392.0, 329.6,
    ])
    emit_hz("coop_bass_notes", [
        130.8, 130.8, 130.8, 196.0, 110.0, 110.0, 110.0, 164.8,
        146.8, 146.8, 146.8, 220.0, 98.0,  98.0,  146.8, 196.0,
    ])
    emit_hz("coop_arp_notes", [
        523.3, 659.3, 784.0, 1046.5, 659.3, 784.0, 987.8, 1318.5,
        587.3, 698.5, 880.0, 1174.7, 784.0, 987.8, 1174.7, 1568.0,
    ])
    emit_hz("coop_pad_notes", [
        196.0, 196.0, 196.0, 196.0, 164.8, 164.8, 164.8, 164.8,
        220.0, 220.0, 220.0, 220.0, 196.0, 196.0, 246.9, 246.9,
    ])

    return z.finalize(16384)


LD_CFG_16K_HI = """
MEMORY {
    ZP:  start = $0000, size = $0100, type = rw, define = yes;
    RAM: start = $0200, size = $1E00, type = rw, define = yes;
    ROM: start = $C000, size = $4000, type = ro, file = %O, fill = yes, fillval = $FF;
}
SEGMENTS {
    ZEROPAGE: load = ZP,  type = zp;
    BSS:      load = RAM, type = bss;
    CODE:     load = ROM, type = ro, start = $C000;
    RODATA:   load = ROM, type = ro;
    VECTORS:  load = ROM, type = ro, start = $FFFA;
}
"""

DUAL_65C02_ASM = r"""
; ============================================================================
; W65C02S Side of Asymmetric Dual-CPU Co-Op Showcase ($C000-$FFFF)
; Runs simultaneously with Z84C00 Z80 every scanline:
;   - Sends interactive Key Transpose (MAILBOX0 $4138) & Morph Rate ($4139)
;   - Fires real hardware 65C02 -> Z80 /NMI ($4136) when Player presses A/Z!
;   - Reads live Z80 DSP telemetry, 32-sample custom waveform ($6120-$613F),
;     and 6-channel stereo VU envelopes ($6110-$6115) from Shared Dual-CPU WRAM!
; ============================================================================
.setcpu "65C02"

JPU_VADDR_LO = $2008
JPU_VADDR_HI = $2009
JPU_VDATA    = $200A
SYS_CTRL     = $4101
IRQ_ENABLE   = $4103
PAD0_LO      = $4108
JPU_CTRL     = $4110
BG1_SCROLL_X = $4118
DMA_SRC_LO   = $4120
DMA_SRC_HI   = $4121
DMA_DST_LO   = $4122
DMA_DST_HI   = $4123
DMA_LEN_LO   = $4124
DMA_LEN_HI   = $4125
DMA_EXEC     = $4126

Z80_CTRL     = $4134
Z80_IRQ_TRIG = $4136
CPU_WHOAMI   = $4137
MBOX0_KEY    = $4138
MBOX1_SPD    = $4139
MBOX2_ZFRM   = $413A
MBOX3_ZSTP   = $413B
MBOX4_ZNMI   = $413C
MBOX5_ZID    = $413D
JES_UNLOCK   = $41FF

SH_Z80_DSP   = $6100          ; 16-bit Z80 scanline DSP loop counter
SH_Z80_VU    = $6110          ; 6 bytes Z80 JAPU channel VU levels
SH_Z80_WAVE  = $6120          ; 32 bytes Z80 live morphed waveform

OAM_SHADOW   = $0300

.segment "ZEROPAGE"
ptr_lo:      .res 1
ptr_hi:      .res 1
vram_lo:     .res 1
pal_bits:    .res 1
cnt65_lo:    .res 1
cnt65_hi:    .res 1
prev_pad:    .res 1
cur_pad:     .res 1
new_pad:     .res 1
key_val:     .res 1
spd_val:     .res 1
scr_lo:      .res 1
scr_hi:      .res 1
tmp_ch:      .res 1
tmp_lvl:     .res 1

.segment "CODE"
reset:
    sei
    cld
    ldx #$FF
    txs

    lda #$4A
    sta JES_UNLOCK
    lda #$53
    sta JES_UNLOCK

    lda #$07
    sta SYS_CTRL

    stz cnt65_lo
    stz cnt65_hi
    stz prev_pad
    stz key_val
    lda #2
    sta spd_val
    stz MBOX0_KEY
    sta MBOX1_SPD
    stz scr_lo
    stz scr_hi

    ; Load 9-Bit RGB333 Dual-CPU Studio Palettes via DMA
    lda #<coop_palettes
    sta DMA_SRC_LO
    lda #>coop_palettes
    sta DMA_SRC_HI
    stz DMA_DST_LO
    stz DMA_DST_HI
    lda #<(16 * 16 * 2)
    sta DMA_LEN_LO
    lda #>(16 * 16 * 2)
    sta DMA_LEN_HI
    lda #$02
    sta DMA_EXEC

    ; Clear OAM shadow to $F8
    ldx #0
    lda #$F8
@clr_oam:
    sta OAM_SHADOW,x
    sta OAM_SHADOW+256,x
    inx
    bne @clr_oam

    jsr init_studio_screen

    ; Ensure Z80 Coprocessor is running with VBlank ~INT enabled
    lda #$05
    sta Z80_CTRL

    lda #$07
    sta JPU_CTRL
    lda #$80
    sta IRQ_ENABLE

main_lp:
    wai
    bra main_lp

nmi:
    pha
    phx
    phy

    inc cnt65_lo
    bne :+
    inc cnt65_hi
:
    ; Slow horizontal parallax drift on BG1 bottom grid
    lda cnt65_lo
    and #$01
    bne :+
    inc scr_lo
    bne :+
    lda scr_hi
    eor #$01
    sta scr_hi
:   lda scr_lo
    sta BG1_SCROLL_X
    lda scr_hi
    sta BG1_SCROLL_X+1

    ; Poll Controller & Send Commands across Hardware Mailbox to Z80!
    lda PAD0_LO
    sta cur_pad
    eor prev_pad
    and cur_pad
    sta new_pad
    lda cur_pad
    sta prev_pad

    ; RIGHT ($80) / LEFT ($40) -> Musical Key Transpose in MAILBOX0
    lda new_pad
    and #$80
    beq @chk_l
    lda key_val
    inc
    and #$07
    sta key_val
    sta MBOX0_KEY
@chk_l:
    lda new_pad
    and #$40
    beq @chk_u
    lda key_val
    dec
    and #$07
    sta key_val
    sta MBOX0_KEY
@chk_u:
    ; UP ($10) / DOWN ($20) -> Z80 Wavetable Morph Speed in MAILBOX1
    lda new_pad
    and #$10
    beq @chk_d
    lda spd_val
    cmp #7
    bcs @chk_d
    inc spd_val
    lda spd_val
    sta MBOX1_SPD
@chk_d:
    lda new_pad
    and #$20
    beq @chk_btn_a
    lda spd_val
    cmp #2
    bcc @chk_btn_a
    dec spd_val
    lda spd_val
    sta MBOX1_SPD

@chk_btn_a:
    ; Pressing A ($01) or B ($02) fires a REAL HARDWARE /NMI into the Z84C00 Z80!
    lda new_pad
    and #$03
    beq @draw_telem
    lda #$02                  ; Bit 1 = Trigger Z80 /NMI ($0066)!
    sta Z80_IRQ_TRIG

@draw_telem:
    ; 1. Update Live Hex Telemetry from BOTH CPUs on BG0!
    ; Row 4 Col 22: 65C02 16-bit frame counter
    ldx #22
    ldy #4
    jsr set_bg0_xy
    lda #(2 << 2)
    sta pal_bits
    lda cnt65_hi
    jsr put_hex8
    lda cnt65_lo
    jsr put_hex8

    ; Row 5 Col 22: Z80 VBlank counter (MAILBOX2) + Z80 Bus ID (MAILBOX5 = $80)
    ldx #22
    ldy #5
    jsr set_bg0_xy
    lda #(1 << 2)
    sta pal_bits
    lda MBOX5_ZID
    jsr put_hex8
    lda MBOX2_ZFRM
    jsr put_hex8

    ; Row 6 Col 22: Z80 16-bit Scanline DSP Loop Counter from Shared WRAM $6100!
    ldx #22
    ldy #6
    jsr set_bg0_xy
    lda #(7 << 2)
    sta pal_bits
    lda SH_Z80_DSP+1
    jsr put_hex8
    lda SH_Z80_DSP+0
    jsr put_hex8

    ; Row 8: KEY, MORPH SPD, SEQ STEP, Z80 /NMI COUNT
    ldx #6
    ldy #8
    jsr set_bg0_xy
    lda #(2 << 2)
    sta pal_bits
    lda key_val
    jsr put_hex4

    ldx #15
    ldy #8
    jsr set_bg0_xy
    lda #(1 << 2)
    sta pal_bits
    lda spd_val
    jsr put_hex4

    ldx #26
    ldy #8
    jsr set_bg0_xy
    lda #(7 << 2)
    sta pal_bits
    lda MBOX4_ZNMI
    jsr put_hex8

    ; 2. Draw 6-Channel Stereo JAPU VU Bars (Rows 18..23, driven by Z80 $6110..$6115!)
    stz tmp_ch
@vu_row_lp:
    lda tmp_ch
    clc
    adc #18
    tay
    ldx #8
    jsr set_bg0_xy
    ldx tmp_ch
    lda SH_Z80_VU,x
    and #$0F
    sta tmp_lvl
    ldy #0
@vu_bar_lp:
    cpy tmp_lvl
    bcs @vu_empty
    lda #84                   ; Solid glowing swatch tile
    sta JPU_VDATA
    cpy #11
    bcs @vu_hot
    lda #(5 << 2)             ; Emerald green/cyan bar
    bra @vu_emit_p
@vu_hot:
    lda #(7 << 2)             ; Peak magenta-gold bar
@vu_emit_p:
    sta JPU_VDATA
    bra @vu_nx
@vu_empty:
    lda #('-' - 32)
    sta JPU_VDATA
    lda #(3 << 2)
    sta JPU_VDATA
@vu_nx:
    iny
    cpy #16
    bcc @vu_bar_lp

    inc tmp_ch
    lda tmp_ch
    cmp #6
    bcc @vu_row_lp

    ; 3. Plot 32 Live Oscilloscope Sprites from Z80 Morphed Waveform ($6120..$613F)!
    ldx #0
    ldy #0
@osc_lp:
    ; Signed sample in $6120,x (-78..+78) -> divide by 4 -> center around Y = 106
    lda SH_Z80_WAVE,x
    cmp #$80
    ror                       ; arithmetic >> 1
    cmp #$80
    ror                       ; arithmetic >> 2 (-20..+20)
    clc
    adc #106
    sta OAM_SHADOW,y          ; Y
    iny
    lda #74                   ; Shaded 9-bit glowing sphere tile!
    sta OAM_SHADOW,y
    iny
    txa
    lsr
    lsr
    and #$03
    clc
    adc #$02                  ; Sprite Palettes 10..13 rainbow wave!
    sta OAM_SHADOW,y
    iny
    txa
    asl
    asl
    asl                       ; X = sample_idx * 8 (0..248 across full screen!)
    clc
    adc #4
    sta OAM_SHADOW,y
    iny
    inx
    cpx #32
    bcc @osc_lp

    ; DMA 512-byte OAM shadow -> JPU OAM
    stz DMA_SRC_LO
    lda #>OAM_SHADOW
    sta DMA_SRC_HI
    stz DMA_DST_LO
    stz DMA_DST_HI
    stz DMA_LEN_LO
    lda #$02
    sta DMA_LEN_HI
    lda #$01
    sta DMA_EXEC

    ply
    plx
    pla
    rti

irq:
    rti

; --- Hex & Screen Helpers ---
put_hex8:
    pha
    lsr
    lsr
    lsr
    lsr
    jsr put_hex4
    pla
    and #$0F
put_hex4:
    and #$0F
    tax
    lda hex_lut,x
    sta JPU_VDATA
    lda pal_bits
    sta JPU_VDATA
    rts

set_bg0_xy:
    tya
    lsr
    ora #$80
    sta JPU_VADDR_HI
    lda #0
    ror
    sta vram_lo
    txa
    asl
    ora vram_lo
    sta JPU_VADDR_LO
    rts

print_str:
    ldy #0
@lp:
    lda (ptr_lo),y
    beq @dn
    sec
    sbc #32
    and #$3F
    sta JPU_VDATA
    lda pal_bits
    sta JPU_VDATA
    iny
    bra @lp
@dn:
    rts

init_studio_screen:
    ; Clear BG0 ($8000..$9FFF)
    stz JPU_VADDR_LO
    lda #$80
    sta JPU_VADDR_HI
    ldy #$20
    ldx #0
@c0:
    stz JPU_VDATA
    dex
    bne @c0
    dey
    bne @c0

    ; Subtle BG1 cyber grid at bottom rows 25..27
    stz JPU_VADDR_LO
    lda #$A0
    sta JPU_VADDR_HI
    ldy #0
@b1r:
    ldx #0
@b1c:
    cpy #25
    bcc @b1z
    cpy #27
    bcs @b1z
    lda #69
    sta JPU_VDATA
    lda #(4 << 2)
    sta JPU_VDATA
    bra @b1n
@b1z:
    stz JPU_VDATA
    stz JPU_VDATA
@b1n:
    inx
    cpx #64
    bcc @b1c
    iny
    cpy #32
    bcc @b1r

    ; Draw Static Studio Labels
    ldx #2
    ldy #1
    jsr set_bg0_xy
    lda #<s_hdr1
    sta ptr_lo
    lda #>s_hdr1
    sta ptr_hi
    lda #(1 << 2)
    sta pal_bits
    jsr print_str

    ldx #2
    ldy #2
    jsr set_bg0_xy
    lda #<s_hdr2
    sta ptr_lo
    lda #>s_hdr2
    sta ptr_hi
    lda #(7 << 2)
    sta pal_bits
    jsr print_str

    ldx #2
    ldy #4
    jsr set_bg0_xy
    lda #<s_u1a
    sta ptr_lo
    lda #>s_u1a
    sta ptr_hi
    lda #(2 << 2)
    sta pal_bits
    jsr print_str

    ldx #2
    ldy #5
    jsr set_bg0_xy
    lda #<s_u1b
    sta ptr_lo
    lda #>s_u1b
    sta ptr_hi
    lda #(1 << 2)
    sta pal_bits
    jsr print_str

    ldx #2
    ldy #6
    jsr set_bg0_xy
    lda #<s_dsp
    sta ptr_lo
    lda #>s_dsp
    sta ptr_hi
    lda #(0 << 2)
    sta pal_bits
    jsr print_str

    ldx #2
    ldy #8
    jsr set_bg0_xy
    lda #<s_ctl
    sta ptr_lo
    lda #>s_ctl
    sta ptr_hi
    lda #(0 << 2)
    sta pal_bits
    jsr print_str

    ldx #2
    ldy #10
    jsr set_bg0_xy
    lda #<s_osc
    sta ptr_lo
    lda #>s_osc
    sta ptr_hi
    lda #(3 << 2)
    sta pal_bits
    jsr print_str

    ; Channel labels CH0..CH5 on rows 18..23
    stz tmp_ch
@chl_lp:
    lda tmp_ch
    clc
    adc #18
    tay
    ldx #2
    jsr set_bg0_xy
    lda #('C' - 32)
    sta JPU_VDATA
    lda #(0 << 2)
    sta JPU_VDATA
    lda #('H' - 32)
    sta JPU_VDATA
    lda #(0 << 2)
    sta JPU_VDATA
    lda tmp_ch
    clc
    adc #('0' - 32)
    sta JPU_VDATA
    lda #(1 << 2)
    sta JPU_VDATA
    lda #(':' - 32)
    sta JPU_VDATA
    lda #(0 << 2)
    sta JPU_VDATA
    inc tmp_ch
    lda tmp_ch
    cmp #6
    bcc @chl_lp

    ldx #2
    ldy #28
    jsr set_bg0_xy
    lda #<s_ftr
    sta ptr_lo
    lda #>s_ftr
    sta ptr_hi
    lda #(1 << 2)
    sta pal_bits
    jsr print_str
    rts

.segment "RODATA"
hex_lut:
    .byte '0'-32,'1'-32,'2'-32,'3'-32,'4'-32,'5'-32,'6'-32,'7'-32
    .byte '8'-32,'9'-32,'A'-32,'B'-32,'C'-32,'D'-32,'E'-32,'F'-32

s_hdr1: .asciiz "ASYMMETRIC DUAL-CPU CO-OP"
s_hdr2: .asciiz "W65C02S 3.58M + Z84C00 4.00M"
s_u1a:  .asciiz "U1A 65C02 VBL COUNT $"
s_u1b:  .asciiz "U1B Z80 ID+VBL      $"
s_dsp:  .asciiz "Z80 SCANLINE DSP    $"
s_ctl:  .asciiz "KEY:   SPD:    Z80 NMI:$"
s_osc:  .asciiz "-- Z80 OTIR WAVETABLE OSC --"
s_ftr:  .asciiz "D-PAD:KEY/MORPH  A/Z:Z80 NMI"

coop_palettes:
    .word $0002, $0001, $0456, $0677, $0777, 0,0,0,0,0,0,0,0,0,0,0
    .word $0002, $0012, $0157, $0377, $0777, 0,0,0,0,0,0,0,0,0,0,0
    .word $0002, $0210, $0640, $0761, $0774, 0,0,0,0,0,0,0,0,0,0,0
    .word $0002, $0001, $0235, $0346, $0457, 0,0,0,0,0,0,0,0,0,0,0
    .word $0002, $0103, $0305, $0517, $0737, $0767, 0,0,0,0,0,0,0,0,0,0
    .word $0002, $0021, $0163, $0275, $0476, $0677, 0,0,0,0,0,0,0,0,0,0
    .word $0002, $0302, $0752, $0775, $0777, 0,0,0,0,0,0,0,0,0,0,0
    .word $0002, $0202, $0516, $0737, $0767, $0777, 0,0,0,0,0,0,0,0,0,0
    ; Sprite Palettes 8..15 (Glowing 9-Bit Oscilloscope Spheres)
    .word $0000, 0,0,0,0,0,0,0, 0,0,0,0,0,0,0,0
    .word $0000, 0,0,0,0,0,0,0, 0,0,0,0,0,0,0,0
    .word $0000, $0013, $0035, $0157, $0267, $0477, $0677, $0777, 0,0,0,0,0,0,0, $0777
    .word $0000, $0021, $0043, $0164, $0275, $0476, $0677, $0777, 0,0,0,0,0,0,0, $0777
    .word $0000, $0210, $0420, $0640, $0751, $0762, $0774, $0777, 0,0,0,0,0,0,0, $0777
    .word $0000, $0203, $0405, $0616, $0727, $0747, $0767, $0777, 0,0,0,0,0,0,0, $0777
    .repeat 32
        .word $0000
    .endrepeat

.segment "VECTORS"
    .word nmi
    .word reset
    .word irq
"""


def build_dual_cpu_synth_coop_jes(work_dir: str, chr_8k: bytes) -> bytes:
    os.makedirs(work_dir, exist_ok=True)
    cfg_path = os.path.join(work_dir, "rom16k_hi.cfg")
    asm_path = os.path.join(work_dir, "dual_65c02.s")
    obj_path = os.path.join(work_dir, "dual_65c02.o")
    bin_path = os.path.join(work_dir, "dual_65c02.bin")

    with open(cfg_path, "w") as f:
        f.write(LD_CFG_16K_HI)
    with open(asm_path, "w") as f:
        f.write(DUAL_65C02_ASM)

    subprocess.run(["/opt/homebrew/bin/ca65", "--cpu", "65C02", asm_path, "-o", obj_path], cwd=work_dir, check=True)
    subprocess.run(["/opt/homebrew/bin/ld65", "-C", cfg_path, obj_path, "-o", bin_path], cwd=work_dir, check=True)
    prg_65c02_16k = open(bin_path, "rb").read()
    assert len(prg_65c02_16k) == 16384

    prg_z80_16k = _build_z80_coop_coprocessor_16k()
    assert len(prg_z80_16k) == 16384

    # 32 KB Combined Dual-Silicon PRG-ROM:
    #   Banks 0 & 1 ($0000-$3FFF): Z84C00 Z80 Coprocessor Firmware (Z80_BOOT_BANK = 0)
    #   Banks 2 & 3 ($C000-$FFFF): W65C02S Main Engine & 9-Bit Visualizer
    prg_32k = prg_z80_16k + prg_65c02_16k

    hdr = bytearray(16)
    hdr[0:4] = b"JES\x1A"
    hdr[4] = 0x01
    hdr[5] = 4                  # 4 x 8KB PRG banks (32 KB)
    hdr[6] = len(chr_8k) // 8192
    hdr[7] = 1                  # 1 x 8KB Shared Dual-CPU WRAM
    hdr[8] = 0x02 | 0x04 | 0x08 # TURBO_3M58 | JPU+JAPU | DUAL_CPU_COOP!
    hdr[9] = 0x00               # Z80 boots from PRG Bank 0
    return bytes(hdr) + prg_32k + chr_8k


# ============================================================================
# 3. REAL SEGA MASTER SYSTEM (.sms) CARTRIDGE: "SMS Emerald Hill Runner.sms"
#    Authentic 32KB TMR SEGA ROM: Z80 @ 3.58MHz + 315-5124 Mode 4 VDP + SN76489 PSG
# ============================================================================
def _sms_rgb(r2: int, g2: int, b2: int) -> int:
    return ((b2 & 3) << 4) | ((g2 & 3) << 2) | (r2 & 3)


def _pack_sms_4bpp_tile(rows_hex) -> bytes:
    """Convert 8x8 hex nibbles ('0'..'F') into 32-byte SMS Mode 4 4bpp planar tile."""
    out = bytearray(32)
    for y in range(8):
        p0 = p1 = p2 = p3 = 0
        row = rows_hex[y]
        for x in range(8):
            c = int(row[x], 16)
            bit = 7 - x
            if c & 1: p0 |= (1 << bit)
            if c & 2: p1 |= (1 << bit)
            if c & 4: p2 |= (1 << bit)
            if c & 8: p3 |= (1 << bit)
        out[y * 4 + 0] = p0
        out[y * 4 + 1] = p1
        out[y * 4 + 2] = p2
        out[y * 4 + 3] = p3
    return bytes(out)


def _mono_to_sms_tile(rows_1bpp, fg_top=2, fg_bot=12, shadow=15, bg=1) -> bytes:
    grid = []
    for y in range(8):
        r = rows_1bpp[y]
        rp = rows_1bpp[y - 1] if y > 0 else 0
        fg = fg_top if y < 4 else fg_bot
        s = []
        for x in range(8):
            bit = (r >> (7 - x)) & 1
            sh = (rp >> (7 - (x - 1))) & 1 if (not bit and x > 0 and y > 0) else 0
            c = fg if bit else (shadow if sh else bg)
            s.append(f"{c:X}")
        grid.append("".join(s))
    return _pack_sms_4bpp_tile(grid)


def _psg_period(hz: float) -> int:
    # SN76489 period = 3579545 / (32 * f_Hz)
    return max(1, min(1023, int(round(3579545.0 / (32.0 * hz)))))


def build_sms_emerald_runner_sms(font_8x8: dict) -> bytes:
    """
    Build a genuine 32 KB Sega Master System (.sms) ROM with:
      - Authentic TMR SEGA header & 16-bit checksum at $7FF0-$7FFF
      - 315-5124 VDP Mode 4 4bpp planar graphics + R0 top-2-row scroll lock
      - Smooth 60fps Emerald Hill checkered terrain + palm trees + ocean + clouds
      - Playable 16x16 blue speed runner (jump physics, ring collection, buzz-bots)
      - Authentic TI SN76489 4-channel PSG music + jump/ring/hit SFX + Pause (/NMI)
    """
    # Build 96 SMS 4bpp planar tiles (3072 bytes)
    tiles = [bytes(32) for _ in range(96)]
    for code in range(32, 96):
        ch = chr(code)
        tiles[code - 32] = _mono_to_sms_tile(font_8x8.get(ch, font_8x8['?']))

    # Tile 64: Bright Azure Sky (color 0)
    tiles[64] = _pack_sms_4bpp_tile(["00000000"] * 8)
    # Tiles 65..66: Fluffy White Cloud Left & Right
    tiles[65] = _pack_sms_4bpp_tile([
        "00002220",
        "00222222",
        "02222222",
        "22222222",
        "32222222",
        "03333333",
        "00000000",
        "00000000",
    ])
    tiles[66] = _pack_sms_4bpp_tile([
        "22000000",
        "22220000",
        "22222200",
        "22222220",
        "22222230",
        "33333300",
        "00000000",
        "00000000",
    ])
    # Tile 67: Shimmering Deep Cobalt Ocean
    tiles[67] = _pack_sms_4bpp_tile([
        "BBAAAABB",
        "AAAAAAAA",
        "AAABBAAA",
        "AAAAAAAA",
        "BBAAAAAA",
        "AAAABBAA",
        "AAAAAAAA",
        "AAAAAABB",
    ])
    # Tile 68: Distant Teal Emerald Mountain Peak
    tiles[68] = _pack_sms_4bpp_tile([
        "000EE000",
        "00EEEE00",
        "0EEEEE50",
        "EEEEEE55",
        "EEEE5555",
        "EEE55556",
        "EE555566",
        "E5555666",
    ])
    # Tile 69: Iconic Master System Emerald Grass-Top over Checkered Dirt!
    tiles[69] = _pack_sms_4bpp_tile([
        "44444444",
        "44544454",
        "55554555",
        "65655656",
        "77676788",
        "77778888",
        "77778888",
        "77778888",
    ])
    # Tile 70: Iconic Master System Checkered Terracotta Dirt!
    tiles[70] = _pack_sms_4bpp_tile([
        "77778888",
        "77778888",
        "77778889",
        "77788899",
        "88887777",
        "88887777",
        "88897777",
        "88997778",
    ])
    # Tile 71: Palm Tree Trunk
    tiles[71] = _pack_sms_4bpp_tile([
        "00078900",
        "00088900",
        "00077800",
        "00089900",
        "00078900",
        "00088900",
        "00077800",
        "00089900",
    ])
    # Tiles 72..73: Lush Palm Tree Fronds Left & Right
    tiles[72] = _pack_sms_4bpp_tile([
        "00004444",
        "00444555",
        "04455566",
        "45560045",
        "56000456",
        "00004560",
        "00000000",
        "00000000",
    ])
    tiles[73] = _pack_sms_4bpp_tile([
        "44440000",
        "55544400",
        "66555440",
        "54006554",
        "65400065",
        "06540000",
        "00000000",
        "00000000",
    ])
    # Tile 74: HUD Solid Navy Fill
    tiles[74] = _pack_sms_4bpp_tile(["11111111"] * 8)

    # Sprites (palette indices 1..F map to CRAM 17..31: 2=Cobalt, 3=BrightBlue, 4=Tan, 5=Red, 6=White, 7=Black, 8=Gold, 9=Amber, A=Bronze, B=BotRed, C=DarkRed, D=Steel)
    # 16x16 Hero Frame 0 (4 tiles: 80=TL, 81=TR, 82=BL, 83=BR)
    tiles[80] = _pack_sms_4bpp_tile([
        "00002222",
        "00223322",
        "02233222",
        "00222222",
        "02222266",
        "00222667",
        "00022667",
        "00002444",
    ])
    tiles[81] = _pack_sms_4bpp_tile([
        "22200000",
        "23322000",
        "22322200",
        "22222200",
        "66222000",
        "76644000",
        "76644400",
        "44444000",
    ])
    tiles[82] = _pack_sms_4bpp_tile([
        "00022444",
        "00222444",
        "00222244",
        "00022220",
        "00555002",
        "05565500",
        "05555500",
        "00000000",
    ])
    tiles[83] = _pack_sms_4bpp_tile([
        "44220000",
        "44222000",
        "42220000",
        "22200000",
        "22555000",
        "05565500",
        "05555500",
        "00000000",
    ])
    # 16x16 Hero Frame 1 (alternate running stride: 84=TL, 85=TR, 86=BL, 87=BR)
    tiles[84] = tiles[80]
    tiles[85] = tiles[81]
    tiles[86] = _pack_sms_4bpp_tile([
        "00022444",
        "00222444",
        "00222244",
        "00022220",
        "00002255",
        "00055655",
        "00055555",
        "00000000",
    ])
    tiles[87] = _pack_sms_4bpp_tile([
        "44220000",
        "44222000",
        "42220000",
        "22555000",
        "55655000",
        "55550000",
        "00000000",
        "00000000",
    ])
    # Spinning Gold Ring (Tiles 88 & 89)
    tiles[88] = _pack_sms_4bpp_tile([
        "00888800",
        "08866890",
        "8860089A",
        "8800009A",
        "8800009A",
        "890009AA",
        "09989AA0",
        "00AAAA00",
    ])
    tiles[89] = _pack_sms_4bpp_tile([
        "00088000",
        "00868900",
        "00868A00",
        "00889A00",
        "00889A00",
        "0089AA00",
        "009AA000",
        "000AA000",
    ])
    # Hovering Red Buzz-Bot (Tiles 90 & 91)
    tiles[90] = _pack_sms_4bpp_tile([
        "00DD0DD0",
        "0D66D66D",
        "00BBBB00",
        "0B68BBB0",
        "BB78BBBC",
        "0BBBBCC0",
        "00CC0CC0",
        "00000000",
    ])
    tiles[91] = _pack_sms_4bpp_tile([
        "00000000",
        "0DD00DD0",
        "00BBBB00",
        "0B68BBB0",
        "BB78BBBC",
        "0BBBBCC0",
        "00CC0CC0",
        "00000000",
    ])

    sms_tiles_blob = b"".join(tiles)  # 96 * 32 = 3072 bytes

    # --- Assemble Genuine Z80 Master System Machine Code ---
    z = Z80Asm(org=0x0000)

    P_PSG      = 0x7F
    P_VDP_DATA = 0xBE
    P_VDP_CTRL = 0xBF
    P_JOY1     = 0xDC

    # SMS Work RAM ($C000-$DFFF)
    RAM_FRAME   = 0xC000
    RAM_PAUSED  = 0xC001
    RAM_SCR_X   = 0xC002
    RAM_HERO_X  = 0xC003
    RAM_HERO_Y  = 0xC004
    RAM_HERO_VY = 0xC005   # signed 8-bit vertical velocity
    RAM_ON_GND  = 0xC006
    RAM_PREV_J  = 0xC007
    RAM_RINGS0  = 0xC008   # 3 decimal digits (hundreds, tens, ones)
    RAM_SFX_T   = 0xC00B
    RAM_MUS_T   = 0xC00C
    RAM_MUS_S   = 0xC00D
    RAM_INV_T   = 0xC00E   # brief blink timer after buzz-bot bump
    RAM_RINGS_X = 0xC020   # 6 rings x 2 bytes (x, y); y == 0xD8 means collected
    RAM_BOTS_X  = 0xC030   # 2 buzz-bots x 2 bytes (x, y)
    SAT_Y_BUF   = 0xC100   # 64 bytes Sprite Y table
    SAT_XN_BUF  = 0xC180   # 128 bytes Sprite X/Pattern table

    # --- $0000: SMS Cold Boot ---
    z.di()
    z.im1()
    z.ld_sp(0xDFF0)
    z.jp("sms_init")

    # --- $0038: SMS VDP Frame Interrupt Vector ---
    z.pad_to(0x0038)
    z.jp("sms_vblank_isr")

    # --- $0066: SMS Pause Button /NMI Vector ---
    z.pad_to(0x0066)
    z.jp("sms_pause_nmi")

    z.label("sms_init")
    # Initialize Standard Sega Mapper slots ($FFFC-$FFFF)
    z.ld_hl(0xFFFC)
    z.ld_r_n("(HL)", 0x00); z.inc_hl()
    z.ld_r_n("(HL)", 0x00); z.inc_hl()
    z.ld_r_n("(HL)", 0x01); z.inc_hl()
    z.ld_r_n("(HL)", 0x02)

    # Silence all 4 SN76489 PSG channels immediately
    for ch in range(4):
        z.ld_r_n("A", 0x9F | (ch << 5))
        z.out_a(P_PSG)

    # Clear SMS Work RAM ($C000-$C2FF)
    z.ld_hl(0xC000)
    z.ld_de(0xC001)
    z.ld_bc(0x02FF)
    z.ld_r_n("(HL)", 0x00)
    z.ldir()

    # Configure 315-5124 VDP Registers (Display OFF while uploading tiles/map)
    z.ld_hl("vdp_init_regs")
    z.ld_r_n("B", 11 * 2)
    z.ld_r_n("C", P_VDP_CTRL)
    z.otir()

    # Load 32 bytes of 6-bit CRAM Palette ($C000 write command -> $00, $C0)
    z.ld_r_n("A", 0x00); z.out_a(P_VDP_CTRL)
    z.ld_r_n("A", 0xC0); z.out_a(P_VDP_CTRL)
    z.ld_hl("sms_cram_pal")
    z.ld_r_n("B", 32)
    z.ld_r_n("C", P_VDP_DATA)
    z.otir()

    # Upload 96 4bpp Planar Tiles (3072 bytes = 12 x 256B OTIR!) to VRAM $0000 ($4000 cmd)
    z.ld_r_n("A", 0x00); z.out_a(P_VDP_CTRL)
    z.ld_r_n("A", 0x40); z.out_a(P_VDP_CTRL)
    z.ld_hl("sms_tiles_data")
    z.ld_r_n("D", 12)
    z.ld_r_n("C", P_VDP_DATA)
    z.label("tile_upload_lp")
    z.ld_r_n("B", 0)            # 256 bytes
    z.otir()
    z.dec_r("D")
    z.jr_nz("tile_upload_lp")

    # Build 32x24 Emerald Hill Mode 4 Name Table at VRAM $3800 ($7800 write cmd)
    z.ld_r_n("A", 0x00); z.out_a(P_VDP_CTRL)
    z.ld_r_n("A", 0x78); z.out_a(P_VDP_CTRL)
    z.ld_hl("sms_nametable_bg")
    z.ld_r_n("D", 6)            # 6 x 256 = 1536 bytes (32 x 24 x 2)
    z.ld_r_n("C", P_VDP_DATA)
    z.label("nt_upload_lp")
    z.ld_r_n("B", 0)
    z.otir()
    z.dec_r("D")
    z.jr_nz("nt_upload_lp")

    # Print Top-2-Row Frozen HUD Banner at $3800 & $3840
    z.ld_de(0x3800 + 2 * 2)
    z.ld_hl("str_sms_hdr1")
    z.call("sms_print_hud")
    z.ld_de(0x3840 + 2 * 2)
    z.ld_hl("str_sms_hdr2")
    z.call("sms_print_hud")

    # Init Hero & Objects
    z.ld_r_n("A", 52);  z.ld_mem_a(RAM_HERO_X)
    z.ld_r_n("A", 128); z.ld_mem_a(RAM_HERO_Y)   # Ground level (feet on row 18 grass = Y=144!)
    z.ld_r_n("A", 1);   z.ld_mem_a(RAM_ON_GND)

    # Init 6 Gold Rings in a classic Sonic arc across the screen
    z.ld_hl("init_rings_xy")
    z.ld_de(RAM_RINGS_X)
    z.ld_bc(12)
    z.ldir()

    # Init 2 Buzz-Bots patrolling overhead & low
    z.ld_hl(RAM_BOTS_X)
    z.ld_r_n("(HL)", 196); z.inc_hl(); z.ld_r_n("(HL)", 134); z.inc_hl()
    z.ld_r_n("(HL)", 108); z.inc_hl(); z.ld_r_n("(HL)", 96)

    # Turn VDP Display ON + Frame IRQ ON (R1 = $E0 -> write $E0, $81 to $BF)
    z.ld_r_n("A", 0xE0); z.out_a(P_VDP_CTRL)
    z.ld_r_n("A", 0x81); z.out_a(P_VDP_CTRL)
    z.in_a(P_VDP_CTRL)          # Clear any pending VDP status before EI
    z.ei()

    z.label("sms_main_loop")
    z.halt()
    z.jp("sms_main_loop")

    # --- Helper: Print ASCIIZ to SMS Name Table VRAM address DE ---
    z.label("sms_print_hud")
    z.ld_r_r("A", "E"); z.out_a(P_VDP_CTRL)
    z.ld_r_r("A", "D"); z.or_a(0x40); z.out_a(P_VDP_CTRL)
    z.label("hud_pr_lp")
    z.ld_r_r("A", "(HL)")
    z.or_a_r("A")
    z.ret_z()
    z.sub_a(32)
    z.out_a(P_VDP_DATA)
    z.ld_r_n("A", 0x10)         # High priority over sprites (bit 4 of high byte)
    z.out_a(P_VDP_DATA)
    z.inc_hl()
    z.jr("hud_pr_lp")

    # --- Helper: Play 10-bit SN76489 Tone on Channel C (0..2), Period in HL, Vol in A (0..15) ---
    z.label("psg_set_ch")
    z.push_af()
    z.ld_r_r("A", "C")
    z.rlca(); z.rlca(); z.rlca(); z.rlca(); z.rlca()  # ch << 5
    z.or_a(0x80)
    z.ld_r_r("B", "A")
    z.ld_r_r("A", "L")
    z.and_a(0x0F)
    z.or_a_r("B")
    z.out_a(P_PSG)              # Latch low 4 bits of period
    # Upper 6 bits: (HL >> 4) & 0x3F
    z.ld_r_r("A", "H")
    z.rlca(); z.rlca(); z.rlca(); z.rlca()
    z.and_a(0x30)
    z.ld_r_r("D", "A")
    z.ld_r_r("A", "L")
    z.rrca(); z.rrca(); z.rrca(); z.rrca()
    z.and_a(0x0F)
    z.or_a_r("D")
    z.out_a(P_PSG)              # Data byte upper 6 bits
    # Volume byte
    z.pop_af()
    z.and_a(0x0F)
    z.or_a(0x10)
    z.or_a_r("B")
    z.out_a(P_PSG)
    z.ret()

    # --- SMS Pause Button /NMI ($0066) ---
    z.label("sms_pause_nmi")
    z.push_af()
    z.ld_a_mem(RAM_PAUSED)
    z.xor_a(0x01)
    z.ld_mem_a(RAM_PAUSED)
    z.jr_z("unpaused_nmi")
    for ch in range(4):
        z.ld_r_n("A", 0x9F | (ch << 5))
        z.out_a(P_PSG)
    z.label("unpaused_nmi")
    z.pop_af()
    z.retn()

    # --- Helper: Increment 3-digit Ring Counter ---
    z.label("inc_rings")
    z.ld_hl(RAM_RINGS0 + 2)
    z.inc_r("(HL)")
    z.ld_r_r("A", "(HL)")
    z.cp_a(10)
    z.ret_c()
    z.ld_r_n("(HL)", 0)
    z.dec_hl()
    z.inc_r("(HL)")
    z.ld_r_r("A", "(HL)")
    z.cp_a(10)
    z.ret_c()
    z.ld_r_n("(HL)", 0)
    z.dec_hl()
    z.inc_r("(HL)")
    z.ld_r_r("A", "(HL)")
    z.cp_a(10)
    z.ret_c()
    z.ld_r_n("(HL)", 0)
    z.ret()

    # --- 60 Hz SMS VDP VBlank Interrupt Handler ($0038) ---
    z.label("sms_vblank_isr")
    z.push_af()
    z.push_bc()
    z.push_de()
    z.push_hl()

    z.in_a(P_VDP_CTRL)          # Acknowledge VDP Frame IRQ!

    z.ld_a_mem(RAM_PAUSED)
    z.or_a_r("A")
    z.jp_nz("sms_vbl_exit")

    # 1. Advance frame counter & scroll Emerald Hill smoothly right-to-left (decrement R8 by 2)
    z.ld_hl(RAM_FRAME)
    z.inc_r("(HL)")

    z.ld_a_mem(RAM_SCR_X)
    z.sub_a(2)
    z.ld_mem_a(RAM_SCR_X)
    z.out_a(P_VDP_CTRL)         # Write Scroll X to VDP Register 8!
    z.ld_r_n("A", 0x88)
    z.out_a(P_VDP_CTRL)

    # 2. Update 3-digit RINGS counter on frozen HUD row 1 ($3840 + 8*2 = $3850)
    z.ld_r_n("A", 0x50); z.out_a(P_VDP_CTRL)
    z.ld_r_n("A", 0x78); z.out_a(P_VDP_CTRL)
    z.ld_hl(RAM_RINGS0)
    z.ld_r_n("B", 3)
    z.label("draw_rings_lp")
    z.ld_r_r("A", "(HL)")
    z.add_a(16)                 # '0' - 32
    z.out_a(P_VDP_DATA)
    z.ld_r_n("A", 0x10)
    z.out_a(P_VDP_DATA)
    z.inc_hl()
    z.djnz("draw_rings_lp")

    # 3. Poll SMS Controller Port $DC (Active-Low -> invert with CPL!)
    z.in_a(P_JOY1)
    z.cpl()                     # Active-High: [0]U [1]D [2]L [3]R [4]Btn1 [5]Btn2
    z.ld_r_r("C", "A")
    z.ld_a_mem(RAM_PREV_J)
    z.xor_a_r("C")
    z.and_a_r("C")
    z.ld_r_r("B", "A")          # B = newly pressed buttons
    z.ld_r_r("A", "C")
    z.ld_mem_a(RAM_PREV_J)

    # Move Hero Left/Right
    z.ld_r_r("A", "C")
    z.and_a(0x04)               # LEFT
    z.jr_z("no_sms_l")
    z.ld_a_mem(RAM_HERO_X)
    z.cp_a(18)
    z.jr_c("no_sms_l")
    z.sub_a(2)
    z.ld_mem_a(RAM_HERO_X)
    z.label("no_sms_l")

    z.ld_r_r("A", "C")
    z.and_a(0x08)               # RIGHT
    z.jr_z("no_sms_r")
    z.ld_a_mem(RAM_HERO_X)
    z.cp_a(216)
    z.jr_nc("no_sms_r")
    z.add_a(2)
    z.ld_mem_a(RAM_HERO_X)
    z.label("no_sms_r")

    # Jump on Button 1 ($10), Button 2 ($20), or UP ($01) when on ground!
    z.ld_r_r("A", "B")
    z.and_a(0x31)
    z.jr_z("apply_gravity")
    z.ld_a_mem(RAM_ON_GND)
    z.or_a_r("A")
    z.jr_z("apply_gravity")
    z.xor_a_r("A")
    z.ld_mem_a(RAM_ON_GND)
    z.ld_r_n("A", 0xF8)         # vy = -8 px/frame jump impulse!
    z.ld_mem_a(RAM_HERO_VY)
    # Jump SFX on PSG Channel 2
    z.ld_r_n("C", 2)
    z.ld_hl(_psg_period(620.0))
    z.ld_r_n("A", 2)
    z.call("psg_set_ch")
    z.ld_r_n("A", 8)
    z.ld_mem_a(RAM_SFX_T)

    # Gravity & Ground Collision (Ground Y = 128)
    z.label("apply_gravity")
    z.ld_a_mem(RAM_ON_GND)
    z.or_a_r("A")
    z.jr_nz("hero_on_gnd")
    z.ld_a_mem(RAM_HERO_VY)
    z.ld_r_r("E", "A")
    z.ld_a_mem(RAM_HERO_Y)
    z.add_a_r("E")
    z.cp_a(128)
    z.jr_c("still_air")
    z.ld_r_n("A", 128)
    z.ld_mem_a(RAM_HERO_Y)
    z.xor_a_r("A")
    z.ld_mem_a(RAM_HERO_VY)
    z.ld_r_n("A", 1)
    z.ld_mem_a(RAM_ON_GND)
    z.jr("hero_on_gnd")

    z.label("still_air")
    z.ld_mem_a(RAM_HERO_Y)
    # Apply gravity every 2nd frame for lofty Sonic-like jump arc!
    z.ld_a_mem(RAM_FRAME)
    z.and_a(0x01)
    z.jr_nz("hero_on_gnd")
    z.ld_a_mem(RAM_HERO_VY)
    z.inc_r("A")
    z.ld_mem_a(RAM_HERO_VY)
    z.label("hero_on_gnd")

    # Decrement invincibility & SFX timers
    z.ld_a_mem(RAM_INV_T)
    z.or_a_r("A")
    z.jr_z("no_inv_dec")
    z.dec_r("A")
    z.ld_mem_a(RAM_INV_T)
    z.label("no_inv_dec")

    z.ld_a_mem(RAM_SFX_T)
    z.or_a_r("A")
    z.jr_z("no_sfx_dec")
    z.dec_r("A")
    z.ld_mem_a(RAM_SFX_T)
    z.jr_nz("no_sfx_dec")
    z.ld_r_n("A", 0xDF)         # Silence PSG Ch 2 SFX
    z.out_a(P_PSG)
    z.ld_r_n("A", 0xFF)         # Silence PSG Ch 3 noise SFX too!
    z.out_a(P_PSG)
    z.label("no_sfx_dec")

    # 4. Scroll 6 Gold Rings & Check Hero Collection!
    z.ld_hl(RAM_RINGS_X)
    z.ld_r_n("B", 6)
    z.label("ring_upd_lp")
    z.ld_r_r("A", "(HL)")       # Ring X
    z.sub_a(2)
    z.ld_r_r("(HL)", "A")
    z.cp_a(250)                 # Wrapped past left edge -> respawn visible!
    z.jr_c("ring_not_wrap")
    z.inc_hl()
    z.ld_r_r("A", "(HL)")
    z.cp_a(0xD8)
    z.jr_nz("ring_wrap_ok")
    z.ld_r_n("(HL)", 114)       # Restore collected ring
    z.label("ring_wrap_ok")
    z.dec_hl()
    z.label("ring_not_wrap")
    z.ld_r_r("E", "(HL)")       # E = ring X
    z.inc_hl()
    z.ld_r_r("D", "(HL)")       # D = ring Y
    z.ld_r_r("A", "D")
    z.cp_a(0xD8)
    z.jr_z("ring_skip_hit")
    # Hitbox: |ring_x - (hero_x+4)| < 12 and |ring_y - (hero_y+4)| < 14
    z.ld_a_mem(RAM_HERO_X)
    z.add_a(12)
    z.sub_a_r("E")
    z.cp_a(18)
    z.jr_nc("ring_skip_hit")
    z.ld_a_mem(RAM_HERO_Y)
    z.add_a(14)
    z.sub_a_r("D")
    z.cp_a(20)
    z.jr_nc("ring_skip_hit")
    # COLLECTED GOLD RING!
    z.ld_r_n("(HL)", 0xD8)
    z.push_hl()
    z.push_bc()
    z.call("inc_rings")
    # Iconic high-pitched SMS ring chime on PSG Ch 2!
    z.ld_r_n("C", 2)
    z.ld_hl(_psg_period(2093.0))  # C7 sparkle!
    z.ld_r_n("A", 1)
    z.call("psg_set_ch")
    z.ld_r_n("A", 6)
    z.ld_mem_a(RAM_SFX_T)
    z.pop_bc()
    z.pop_hl()
    z.label("ring_skip_hit")
    z.inc_hl()
    z.djnz("ring_upd_lp")

    # 5. Scroll 2 Buzz-Bots & Check Bump!
    z.ld_hl(RAM_BOTS_X)
    z.ld_r_n("B", 2)
    z.label("bot_upd_lp")
    z.ld_r_r("A", "(HL)")
    z.sub_a(3)                  # Buzz-bots fly slightly faster than ground!
    z.ld_r_r("(HL)", "A")
    z.ld_r_r("E", "A")
    z.inc_hl()
    z.ld_r_r("D", "(HL)")
    z.ld_a_mem(RAM_INV_T)
    z.or_a_r("A")
    z.jr_nz("bot_no_hit")
    z.ld_a_mem(RAM_HERO_X)
    z.add_a(10)
    z.sub_a_r("E")
    z.cp_a(14)
    z.jr_nc("bot_no_hit")
    z.ld_a_mem(RAM_HERO_Y)
    z.add_a(12)
    z.sub_a_r("D")
    z.cp_a(16)
    z.jr_nc("bot_no_hit")
    z.ld_r_n("A", 30)
    z.ld_mem_a(RAM_INV_T)
    # Crisp short bump SFX on PSG Ch 3 (decays cleanly via RAM_SFX_T!)
    z.ld_r_n("A", 0xE6); z.out_a(P_PSG)
    z.ld_r_n("A", 0xF7); z.out_a(P_PSG)
    z.ld_r_n("A", 4);    z.ld_mem_a(RAM_SFX_T)
    z.label("bot_no_hit")
    z.inc_hl()
    z.djnz("bot_upd_lp")

    # 6. Upload SMS Sprite Attribute Table ($3F00 & $3F80): 4 Hero + 6 Rings + 2 Buzz-Bots = 12 sprites!
    z.label("upload_sat_direct")
    # Write 12 Sprite Y coordinates + $D0 terminator to VRAM $3F00 ($7F00 cmd)
    z.ld_r_n("A", 0x00); z.out_a(P_VDP_CTRL)
    z.ld_r_n("A", 0x7F); z.out_a(P_VDP_CTRL)
    # 4 Hero Ys
    z.ld_a_mem(RAM_HERO_Y); z.dec_r("A"); z.out_a(P_VDP_DATA); z.out_a(P_VDP_DATA)
    z.ld_a_mem(RAM_HERO_Y); z.add_a(7);   z.out_a(P_VDP_DATA); z.out_a(P_VDP_DATA)
    # 6 Ring Ys
    z.ld_hl(RAM_RINGS_X + 1)
    z.ld_r_n("B", 6)
    z.label("sat_ry_lp")
    z.ld_r_r("A", "(HL)"); z.out_a(P_VDP_DATA)
    z.inc_hl(); z.inc_hl()
    z.djnz("sat_ry_lp")
    # 2 Buzz-Bot Ys
    z.ld_a_mem(RAM_BOTS_X + 1); z.out_a(P_VDP_DATA)
    z.ld_a_mem(RAM_BOTS_X + 3); z.out_a(P_VDP_DATA)
    # $D0 Sprite List Terminator!
    z.ld_r_n("A", 0xD0); z.out_a(P_VDP_DATA)

    # Write 12 Sprite (X, Pattern) pairs to VRAM $3F80 ($7F80 cmd)
    z.ld_r_n("A", 0x80); z.out_a(P_VDP_CTRL)
    z.ld_r_n("A", 0x7F); z.out_a(P_VDP_CTRL)
    # 4 Hero (X, Tile)
    z.ld_a_mem(RAM_FRAME)
    z.rrca(); z.rrca()
    z.and_a(0x01)
    z.rlca(); z.rlca()
    z.add_a(80)
    z.ld_r_r("C", "A")
    z.ld_a_mem(RAM_HERO_X); z.ld_r_r("D", "A")
    z.ld_r_r("A", "D"); z.out_a(P_VDP_DATA); z.ld_r_r("A", "C"); z.out_a(P_VDP_DATA)
    z.ld_r_r("A", "D"); z.add_a(8); z.out_a(P_VDP_DATA); z.ld_r_r("A", "C"); z.inc_r("A"); z.out_a(P_VDP_DATA)
    z.ld_r_r("A", "D"); z.out_a(P_VDP_DATA); z.ld_r_r("A", "C"); z.add_a(2); z.out_a(P_VDP_DATA)
    z.ld_r_r("A", "D"); z.add_a(8); z.out_a(P_VDP_DATA); z.ld_r_r("A", "C"); z.add_a(3); z.out_a(P_VDP_DATA)

    # 6 Ring (X, Tile 88/89)
    z.ld_a_mem(RAM_FRAME)
    z.rrca(); z.rrca(); z.rrca()
    z.and_a(0x01)
    z.add_a(88)
    z.ld_r_r("C", "A")
    z.ld_hl(RAM_RINGS_X)
    z.ld_r_n("B", 6)
    z.label("sat_rx_lp")
    z.ld_r_r("A", "(HL)"); z.out_a(P_VDP_DATA)
    z.ld_r_r("A", "C");    z.out_a(P_VDP_DATA)
    z.inc_hl(); z.inc_hl()
    z.djnz("sat_rx_lp")

    # 2 Buzz-Bot (X, Tile 90/91 flapping wings!)
    z.ld_a_mem(RAM_FRAME)
    z.rrca(); z.rrca()
    z.and_a(0x01)
    z.add_a(90)
    z.ld_r_r("C", "A")
    z.ld_a_mem(RAM_BOTS_X + 0); z.out_a(P_VDP_DATA)
    z.ld_r_r("A", "C");         z.out_a(P_VDP_DATA)
    z.ld_a_mem(RAM_BOTS_X + 2); z.out_a(P_VDP_DATA)
    z.ld_r_r("A", "C");         z.out_a(P_VDP_DATA)

    # 7. Bouncy Sega Master System SN76489 PSG Chiptune (Ch 0 Lead + Ch 1 Bass + Ch 3 Snare)
    z.ld_a_mem(RAM_MUS_T)
    z.or_a_r("A")
    z.jr_z("sms_mus_step")
    z.dec_r("A")
    z.ld_mem_a(RAM_MUS_T)
    # Short snare decay on Ch 3
    z.cp_a(5)
    z.jr_nz("sms_vbl_exit")
    z.ld_r_n("A", 0xFF); z.out_a(P_PSG)
    z.jr("sms_vbl_exit")

    z.label("sms_mus_step")
    z.ld_r_n("A", 7)
    z.ld_mem_a(RAM_MUS_T)
    z.ld_a_mem(RAM_MUS_S)
    z.inc_r("A")
    z.and_a(0x0F)
    z.ld_mem_a(RAM_MUS_S)
    z.ld_r_r("E", "A")
    z.sla_a()
    z.ld_r_r("C", "A")
    z.ld_r_n("B", 0)

    # Ch 0: Upbeat Green Hill Lead Melody
    z.ld_hl("sms_lead_tbl")
    z.add_hl_bc()
    z.ld_r_r("A", "(HL)"); z.inc_hl()
    z.ld_r_r("H", "(HL)")
    z.ld_r_r("L", "A")
    z.push_bc()
    z.push_de()
    z.ld_r_n("C", 0)
    z.ld_r_n("A", 5)            # Warm clean lead volume
    z.call("psg_set_ch")
    z.pop_de()
    z.pop_bc()

    # Ch 1: Bouncy Master System Bass
    z.ld_hl("sms_bass_tbl")
    z.add_hl_bc()
    z.ld_r_r("A", "(HL)"); z.inc_hl()
    z.ld_r_r("H", "(HL)")
    z.ld_r_r("L", "A")
    z.push_de()
    z.ld_r_n("C", 1)
    z.ld_r_n("A", 6)
    z.call("psg_set_ch")
    z.pop_de()

    # Ch 3: Soft White-Noise Hi-Hat on odd beats!
    z.ld_r_r("A", "E")
    z.and_a(0x01)
    z.jr_z("sms_vbl_exit")
    z.ld_r_n("A", 0xE4); z.out_a(P_PSG)  # Fast white noise hi-hat
    z.ld_r_n("A", 0xF9); z.out_a(P_PSG)

    z.label("sms_vbl_exit")
    z.pop_hl()
    z.pop_de()
    z.pop_bc()
    z.pop_af()
    z.ei()
    z.reti()

    # --- SMS Read-Only Tables, Palettes, Tilemap & 4bpp Planar Tiles ---
    z.label("vdp_init_regs")
    z.db(
        0x64, 0x80,  # R0: Mode 4 + Top-2-Row Horizontal Scroll Lock!
        0x80, 0x81,  # R1: Display OFF during VRAM init, 8x8 sprites
        0xFF, 0x82,  # R2: Name Table at $3800
        0xFF, 0x83,  # R3: Unused in Mode 4
        0xFF, 0x84,  # R4: Unused in Mode 4
        0xFF, 0x85,  # R5: Sprite Attribute Table at $3F00
        0xFB, 0x86,  # R6: Sprite Patterns at $0000 (shared with tiles 0..255!)
        0x01, 0x87,  # R7: Overscan Backdrop = CRAM[17] Azure Sky Blue!
        0x00, 0x88,  # R8: Scroll X = 0
        0x00, 0x89,  # R9: Scroll Y = 0
        0xFF, 0x8A,  # R10: Line IRQ off
    )

    z.label("str_sms_hdr1")
    z.asciiz("SEGA MASTER SYSTEM Z80 3.58M")
    z.label("str_sms_hdr2")
    z.asciiz("RINGS:000  A/Z:JUMP ST:PAUSE")

    z.label("init_rings_xy")
    z.db(
        112, 114,
        128, 102,
        144, 96,
        160, 102,
        176, 114,
        220, 126,
    )

    z.label("sms_lead_tbl")
    for hz in [523.3, 659.3, 784.0, 659.3, 880.0, 784.0, 659.3, 587.3,
               523.3, 659.3, 784.0, 1046.5, 987.8, 880.0, 784.0, 659.3]:
        z.dw(_psg_period(hz))

    z.label("sms_bass_tbl")
    for hz in [130.8, 196.0, 130.8, 196.0, 146.8, 220.0, 146.8, 196.0,
               164.8, 246.9, 164.8, 246.9, 174.6, 220.0, 196.0, 246.9]:
        z.dw(_psg_period(hz))

    z.label("sms_cram_pal")
    bg_cram = [
        _sms_rgb(1, 2, 3),  # 0: Bright Azure Sky
        _sms_rgb(0, 1, 2),  # 1: Deep Navy HUD Bar
        _sms_rgb(3, 3, 3),  # 2: Pure White
        _sms_rgb(2, 3, 3),  # 3: Soft Cloud Shadow
        _sms_rgb(0, 3, 1),  # 4: Bright Emerald Grass
        _sms_rgb(0, 2, 0),  # 5: Forest Green
        _sms_rgb(0, 1, 0),  # 6: Dark Pine
        _sms_rgb(3, 2, 0),  # 7: Terracotta Checker Light
        _sms_rgb(2, 1, 0),  # 8: Sienna Checker Dark
        _sms_rgb(1, 0, 0),  # 9: Deep Soil Shadow
        _sms_rgb(0, 1, 3),  # 10: Deep Cobalt Ocean
        _sms_rgb(1, 3, 3),  # 11: Ocean Foam Crest
        _sms_rgb(3, 3, 0),  # 12: Sunburst Gold Text
        _sms_rgb(3, 2, 1),  # 13: Warm Amber
        _sms_rgb(0, 2, 2),  # 14: Distant Teal Peak
        _sms_rgb(0, 0, 0),  # 15: Black Shadow
    ]
    spr_cram = [
        _sms_rgb(0, 0, 0),  # 16: Transparent
        _sms_rgb(1, 2, 3),  # 17: Border Sky Blue (R7 = 1!)
        _sms_rgb(0, 1, 3),  # 18: Cobalt Hero Blue
        _sms_rgb(1, 2, 3),  # 19: Electric Hero Highlight
        _sms_rgb(3, 2, 1),  # 20: Hero Peach/Tan
        _sms_rgb(3, 0, 0),  # 21: Crimson Sneakers
        _sms_rgb(3, 3, 3),  # 22: White
        _sms_rgb(0, 0, 0),  # 23: Black
        _sms_rgb(3, 3, 0),  # 24: Gold Ring Bright
        _sms_rgb(3, 2, 0),  # 25: Gold Ring Amber
        _sms_rgb(2, 1, 0),  # 26: Gold Ring Bronze
        _sms_rgb(3, 0, 1),  # 27: Buzz-Bot Red
        _sms_rgb(2, 0, 0),  # 28: Buzz-Bot Crimson
        _sms_rgb(2, 3, 3),  # 29: Buzz-Bot Wing Steel
        _sms_rgb(0, 3, 1),  # 30: Emerald Accent
        _sms_rgb(3, 1, 3),  # 31: Pink Accent
    ]
    z.db(*(bg_cram + spr_cram))

    # Build 32x24 Emerald Hill Mode 4 Name Table (1536 bytes)
    z.label("sms_nametable_bg")
    nt = bytearray()
    for row in range(24):
        for col in range(32):
            tile = 64  # Azure sky
            hi = 0x00
            if row < 2:
                tile = 74  # Frozen HUD solid navy backdrop
                hi = 0x10  # High priority over sprites
            elif row == 4 and col in (3, 14, 24):
                tile = 65  # Cloud Left
            elif row == 4 and col in (4, 15, 25):
                tile = 66  # Cloud Right
            elif row == 7 and col in (8, 20):
                tile = 65
            elif row == 7 and col in (9, 21):
                tile = 66
            elif row == 13 and (col % 8) in (2, 3):
                tile = 68  # Distant Teal Mountain
            elif row == 14:
                tile = 67  # Shimmering Cobalt Ocean Horizon!
            elif row == 15:
                tile = 67
            # Palm trees rising from grass (rows 12..17 at cols 6, 17, 27)
            if row == 12 and col in (5, 16, 26):
                tile = 72
            elif row == 12 and col in (6, 17, 27):
                tile = 73
            elif 13 <= row <= 17 and col in (5, 16, 26):
                tile = 71
            # Iconic Checkered Emerald Hill Ground (rows 18..23)
            if row == 18:
                tile = 69  # Emerald grass top over checkered dirt!
            elif row >= 19:
                tile = 70  # Classic Master System checkered terracotta dirt!
            nt.append(tile & 0xFF)
            nt.append(hi)
    z.db(nt)

    z.label("sms_tiles_data")
    z.db(sms_tiles_blob)

    # Pad to 32 KB and stamp authentic "TMR SEGA" header + 16-bit checksum at $7FF0-$7FFF!
    rom = bytearray(z.finalize(32768))
    # Remove any accidental unused code? Checksum covers $0000..$7FEF!
    chk = sum(rom[0x0000:0x7FF0]) & 0xFFFF
    rom[0x7FF0:0x7FF8] = b"TMR SEGA"
    rom[0x7FF8] = 0x00
    rom[0x7FF9] = 0x00
    rom[0x7FFA] = chk & 0xFF
    rom[0x7FFB] = (chk >> 8) & 0xFF
    rom[0x7FFC] = 0x01          # Product code low
    rom[0x7FFD] = 0x00          # Product code mid
    rom[0x7FFE] = 0x00          # Version 0
    rom[0x7FFF] = 0x4C          # Export Region (4) + 32 KB Size Code (C)
    return bytes(rom)

