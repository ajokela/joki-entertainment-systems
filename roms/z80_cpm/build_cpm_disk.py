#!/usr/bin/env python3
"""
Compile and pack the JES-01 CP/M 2.2 Z80 Disk Image (256 KB, Drive A:):
  sdcard/roms/JES CP-M 2.2.z80

Disk Layout (2,048 x 128-byte sectors = 262,144 bytes):
  Sectors  0..3   : Cold Boot Loader (cpm_boot.s -> RAM $0000)
  Sectors  4..67  : Resident JES-CP/M 2.2 OS (cpm_os.c -> RAM $D400, 53 KB TPA)
  Sectors 68..83  : Directory Table (64 x 32-byte entries)
  Sectors 84..2047: File Data Area containing real Z80 .COM binaries & samples:
      BASIC.COM, FORTH.COM, LISP.COM, MON.COM, HELLO.COM,
      README.TXT, SINE.BAS, FIB.FTH, FACT.LSP
"""

from __future__ import annotations

import os
import shutil
import struct
import subprocess
import tempfile

CPM_DIR = os.path.dirname(os.path.abspath(__file__))
ROMS_DIR = os.path.dirname(CPM_DIR)
SBC_DIR = os.path.join(ROMS_DIR, "z80_sbc")
ROOT_DIR = os.path.dirname(ROMS_DIR)
SD_ROMS_DIR = os.path.join(ROOT_DIR, "sdcard", "roms")

DISK_SECS = 2048
SEC_SIZE = 128
DISK_BYTES = DISK_SECS * SEC_SIZE  # 262,144 bytes (256 KB)
DIR_START_SEC = 68
DATA_START_SEC = 84


def parse_ihx_region(ihx_path: str, base_addr: int, max_len: int) -> bytes:
    buf = bytearray([0x00] * max_len)
    used_end = 0
    with open(ihx_path, "r") as f:
        for line in f:
            line = line.strip()
            if not line or line[0] != ":":
                continue
            rec_len = int(line[1:3], 16)
            addr = int(line[3:7], 16)
            rec_type = int(line[7:9], 16)
            if rec_type == 1:
                break
            if rec_type != 0:
                continue
            for i in range(rec_len):
                b = int(line[9 + i * 2 : 11 + i * 2], 16)
                pos = addr + i
                if pos < base_addr or pos >= base_addr + max_len:
                    raise RuntimeError(
                        f"Address 0x{pos:04X} outside expected region [0x{base_addr:04X}, 0x{base_addr + max_len:04X})"
                    )
                rel = pos - base_addr
                buf[rel] = b
                if rel + 1 > used_end:
                    used_end = rel + 1
    return bytes(buf[:used_end])


def assemble_abs(asm_path: str, base_addr: int, max_len: int) -> bytes:
    with tempfile.TemporaryDirectory(prefix="jes_cpm_asm_") as tmp:
        rel = os.path.join(tmp, "out.rel")
        ihx = os.path.join(tmp, "out.ihx")
        subprocess.run(["sdasz80", "-plosgff", "-o", rel, asm_path], check=True)
        subprocess.run(["sdldz80", "-i", ihx, rel], check=True)
        return parse_ihx_region(ihx, base_addr, max_len)


def compile_c_image(
    name: str,
    crt0_s: str,
    c_src: str,
    base_addr: int,
    code_loc: int,
    data_loc: int,
    max_len: int,
    extra_cflags: list[str] | None = None,
) -> bytes:
    with tempfile.TemporaryDirectory(prefix=f"jes_cpm_{name}_") as tmp:
        crt0_rel = os.path.join(tmp, "crt0.rel")
        obj_rel = os.path.join(tmp, f"{name}.rel")
        ihx = os.path.join(tmp, f"{name}.ihx")

        subprocess.run(["sdasz80", "-plosgff", "-o", crt0_rel, crt0_s], check=True)
        cmd_c = [
            "sdcc",
            "-mz80",
            "--std-c11",
            "--opt-code-size",
            "--max-allocs-per-node",
            "8000",
        ]
        if extra_cflags:
            cmd_c.extend(extra_cflags)
        cmd_c.extend(["-c", c_src, "-o", obj_rel])
        subprocess.run(cmd_c, check=True)

        subprocess.run(
            [
                "sdcc",
                "-mz80",
                "--no-std-crt0",
                "--code-loc",
                f"0x{code_loc:04X}",
                "--data-loc",
                f"0x{data_loc:04X}",
                crt0_rel,
                obj_rel,
                "-o",
                ihx,
            ],
            check=True,
        )
        return parse_ihx_region(ihx, base_addr, max_len)


def format_cpm_name(filename: str) -> bytes:
    parts = filename.upper().split(".", 1)
    name = parts[0][:8].ljust(8, " ")
    ext = (parts[1] if len(parts) > 1 else "")[:3].ljust(3, " ")
    return (name + ext).encode("ascii")


def build_cpm_disk(sd_roms_dir: str = SD_ROMS_DIR) -> str | None:
    if not shutil.which("sdcc") or not shutil.which("sdasz80") or not shutil.which("sdldz80"):
        print("  [SKIP] sdcc/sdasz80/sdldz80 not found — skipping JES CP/M 2.2 disk.")
        return None

    # 1. Cold Boot Sector ($0000, max 512 B)
    boot_bin = assemble_abs(os.path.join(CPM_DIR, "cpm_boot.s"), 0x0000, 512)

    # 2. Resident CP/M 2.2 OS ($D400..$EFFF code, $F000 data, max 8192 B image)
    os_bin = compile_c_image(
        name="cpm_os",
        crt0_s=os.path.join(CPM_DIR, "crt0_cpm_os.s"),
        c_src=os.path.join(CPM_DIR, "cpm_os.c"),
        base_addr=0xD400,
        code_loc=0xD580,
        data_loc=0xF000,
        max_len=8192,
    )

    # 3. Five Real Z80 CP/M .COM Transient Binaries (Origin $0100!)
    crt0_com = os.path.join(CPM_DIR, "crt0_cpm_com.s")
    hello_com = assemble_abs(os.path.join(CPM_DIR, "cpm_hello.s"), 0x0100, 1024)
    basic_com = compile_c_image(
        name="basic_com",
        crt0_s=crt0_com,
        c_src=os.path.join(SBC_DIR, "jes_tiny_basic.c"),
        base_addr=0x0100,
        code_loc=0x01C0,
        data_loc=0x3000,
        max_len=0x2F00,
        extra_cflags=["-DCPM_COM"],
    )
    forth_com = compile_c_image(
        name="forth_com",
        crt0_s=crt0_com,
        c_src=os.path.join(CPM_DIR, "cpm_forth.c"),
        base_addr=0x0100,
        code_loc=0x01C0,
        data_loc=0x3000,
        max_len=0x2F00,
    )
    lisp_com = compile_c_image(
        name="lisp_com",
        crt0_s=crt0_com,
        c_src=os.path.join(CPM_DIR, "cpm_lisp.c"),
        base_addr=0x0100,
        code_loc=0x01C0,
        data_loc=0x3000,
        max_len=0x2F00,
    )
    mon_com = compile_c_image(
        name="mon_com",
        crt0_s=crt0_com,
        c_src=os.path.join(SBC_DIR, "jes_z80_monitor.c"),
        base_addr=0x0100,
        code_loc=0x01C0,
        data_loc=0x2400,
        max_len=0x2300,
        extra_cflags=["-DCPM_COM"],
    )

    # 4. Sample Source & Documentation Files on Drive A:
    readme_txt = (
        "JES-01 CP/M 2.2 WORKBENCH DISK (DRIVE A:)\r\n"
        "========================================\r\n"
        "Running natively on Z84C00 @ 4.00 MHz\r\n"
        "with 53 KB TPA ($0100-$D3FF) & BDOS $0005.\r\n\r\n"
        "Installed Z80 .COM Languages & Tools:\r\n"
        "  BASIC.COM - JES Tiny BASIC\r\n"
        "              Try: LOAD SINE.BAS -> RUN\r\n"
        "  FORTH.COM - JES Z80 Forth\r\n"
        "              Try: DEMO or : SQ DUP * ;\r\n"
        "  LISP.COM  - JES Tiny LISP (with GC)\r\n"
        "              Try: (DEMO) or (+ 10 20)\r\n"
        "  MON.COM   - Z80 Machine-Code Monitor\r\n"
        "  HELLO.COM - Pure Z80 BDOS C=9 Demo\r\n\r\n"
        "Press F9 for Amber/Green/Navy phosphor.\r\n"
        "Press F12 to reboot to 65C02 Boot BIOS.\r\n"
    ).encode("ascii") + b"\x1A"

    sine_bas = (
        "10 PRINT \"JES-01 Z80 ASCII WAVE\"\r\n"
        "20 FOR I = 0 TO 24\r\n"
        "30 LET X = I - 12\r\n"
        "40 LET Y = 20 - (X * X) / 8\r\n"
        "50 PRINT TAB(Y); \"*\"\r\n"
        "60 NEXT I\r\n"
        "70 PRINT \"DONE!\"\r\n"
        "80 END\r\n"
    ).encode("ascii") + b"\x1A"

    fib_fth = (
        "( JES Z80 FORTH SAMPLE WORDS )\r\n"
        ": SQUARE DUP * ;\r\n"
        ": STARS 0 DO 42 EMIT LOOP ;\r\n"
        ": FIB 0 1 ROT 0 DO OVER . SWAP OVER + LOOP DROP DROP ;\r\n"
        "12 SQUARE . CR\r\n"
        "10 FIB CR\r\n"
    ).encode("ascii") + b"\x1A"

    fact_lsp = (
        "(DEFINE FACT (LAMBDA (N) (IF (= N 0) 1 (* N (FACT (- N 1))))))\r\n"
        "(FACT 6)\r\n"
        "(DEFINE FIB (LAMBDA (N) (IF (< N 2) N (+ (FIB (- N 1)) (FIB (- N 2))))))\r\n"
        "(FIB 8)\r\n"
    ).encode("ascii") + b"\x1A"

    files = [
        ("BASIC.COM", basic_com),
        ("FORTH.COM", forth_com),
        ("LISP.COM", lisp_com),
        ("MON.COM", mon_com),
        ("HELLO.COM", hello_com),
        ("README.TXT", readme_txt),
        ("SINE.BAS", sine_bas),
        ("FIB.FTH", fib_fth),
        ("FACT.LSP", fact_lsp),
    ]

    # 5. Pack 256 KB Virtual Disk Image
    disk = bytearray([0xE5] * DISK_BYTES)
    disk[0 : len(boot_bin)] = boot_bin
    disk[4 * SEC_SIZE : 4 * SEC_SIZE + len(os_bin)] = os_bin

    next_sec = DATA_START_SEC
    for idx, (fname, data) in enumerate(files):
        num_secs = max(1, (len(data) + SEC_SIZE - 1) // SEC_SIZE)
        if next_sec + num_secs > DISK_SECS:
            raise RuntimeError(f"CP/M disk overflow adding {fname}")

        # Write file data sectors
        off = next_sec * SEC_SIZE
        disk[off : off + num_secs * SEC_SIZE] = b"\x1A" * (num_secs * SEC_SIZE)
        disk[off : off + len(data)] = data

        # Write 32-byte directory entry
        entry = bytearray(32)
        entry[0] = 0x00
        entry[1:12] = format_cpm_name(fname)
        struct.pack_into("<HHH", entry, 12, next_sec, num_secs, min(65535, len(data)))
        dir_off = DIR_START_SEC * SEC_SIZE + idx * 32
        disk[dir_off : dir_off + 32] = entry

        next_sec += num_secs

    out_path = os.path.join(sd_roms_dir, "JES CP-M 2.2.z80")
    os.makedirs(os.path.dirname(out_path), exist_ok=True)
    with open(out_path, "wb") as f:
        f.write(disk)

    print(
        f"Built Z80 CP/M 2.2 Disk (Boot {len(boot_bin)}B, OS {len(os_bin)}B, "
        f"BASIC {len(basic_com)}B, FORTH {len(forth_com)}B, LISP {len(lisp_com)}B, "
        f"MON {len(mon_com)}B, HELLO {len(hello_com)}B -> {len(disk)//1024} KB): {out_path}"
    )
    return out_path


if __name__ == "__main__":
    build_cpm_disk()
