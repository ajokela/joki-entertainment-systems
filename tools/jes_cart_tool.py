#!/usr/bin/env python3
"""
JES USB-C Cartridge Reader Dock — macOS / Linux / Windows Host CLI Utility
Works with zero third-party packages on macOS/Linux (POSIX termios) or pyserial if installed.

Examples:
  python3 tools/jes_cart_tool.py info
  python3 tools/jes_cart_tool.py dump-rom -o my_game.nes
  python3 tools/jes_cart_tool.py dump-sav -o my_game.sav
  python3 tools/jes_cart_tool.py write-sav -i my_game.sav
"""

import argparse
import glob
import os
import select
import struct
import sys
import time

MAGIC = b"JECD"
CMD_IDENTIFY   = 0x01
CMD_POWER      = 0x02
CMD_PROBE_CART = 0x03
CMD_READ_PRG   = 0x04
CMD_READ_CHR   = 0x05
CMD_READ_SRAM  = 0x06
CMD_WRITE_SRAM = 0x07

DOCK_NAMES = {1: "NES 72-Pin Dock", 2: "SMS 50-Pin Dock"}
NES_MAPPERS = {0: "NROM", 1: "MMC1", 2: "UxROM", 3: "CNROM", 4: "MMC3", 7: "AxROM"}


def crc16_ccitt(data: bytes) -> int:
    crc = 0xFFFF
    for b in data:
        crc ^= b << 8
        for _ in range(8):
            crc = ((crc << 1) ^ 0x1021) & 0xFFFF if (crc & 0x8000) else (crc << 1) & 0xFFFF
    return crc


class RawSerialPort:
    """Zero-dependency raw serial transport for macOS/Linux (falls back to pyserial on Windows)."""

    def __init__(self, path: str, timeout: float = 3.0):
        self.path = path
        self.timeout = timeout
        self._ser = None
        self._fd = None
        try:
            import serial  # type: ignore
            self._ser = serial.Serial(path, 115200, timeout=timeout)
        except ImportError:
            import termios
            self._fd = os.open(path, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
            attrs = termios.tcgetattr(self._fd)
            attrs[0] = 0  # iflag
            attrs[1] = 0  # oflag
            attrs[2] = termios.CS8 | termios.CREAD | termios.CLOCAL
            attrs[3] = 0  # lflag (raw)
            attrs[4] = termios.B115200
            attrs[5] = termios.B115200
            termios.tcsetattr(self._fd, termios.TCSANOW, attrs)
            termios.tcflush(self._fd, termios.TCIOFLUSH)

    def write(self, data: bytes):
        if self._ser is not None:
            self._ser.write(data)
            self._ser.flush()
        else:
            mv = memoryview(data)
            while mv:
                _, w, _ = select.select([], [self._fd], [], self.timeout)
                if not w:
                    raise TimeoutError("Serial write timeout")
                n = os.write(self._fd, mv)
                mv = mv[n:]

    def read_exact(self, n: int) -> bytes:
        if self._ser is not None:
            buf = self._ser.read(n)
            if len(buf) != n:
                raise TimeoutError(f"Expected {n} bytes, got {len(buf)}")
            return buf
        out = bytearray()
        deadline = time.monotonic() + self.timeout
        while len(out) < n:
            rem = deadline - time.monotonic()
            if rem <= 0:
                raise TimeoutError(f"Serial read timeout (got {len(out)}/{n})")
            r, _, _ = select.select([self._fd], [], [], rem)
            if r:
                chunk = os.read(self._fd, n - len(out))
                if chunk:
                    out.extend(chunk)
        return bytes(out)

    def close(self):
        if self._ser is not None:
            self._ser.close()
        elif self._fd is not None:
            os.close(self._fd)


class JESDockClient:
    def __init__(self, port: RawSerialPort):
        self.port = port
        self.seq = 0

    def xfer(self, cmd: int, payload: bytes = b"") -> bytes:
        self.seq = (self.seq + 1) & 0xFF
        body = struct.pack("<BBH", cmd, self.seq, len(payload)) + payload
        crc = crc16_ccitt(body)
        self.port.write(MAGIC + body + struct.pack("<H", crc))

        hdr = self.port.read_exact(8)
        if hdr[:4] != MAGIC:
            raise RuntimeError(f"Bad response magic: {hdr[:4]!r}")
        status, rseq, plen = struct.unpack("<BBH", hdr[4:8])
        rpayload = self.port.read_exact(plen)
        (rcrc,) = struct.unpack("<H", self.port.read_exact(2))
        if crc16_ccitt(hdr[4:8] + rpayload) != rcrc:
            raise RuntimeError("CRC mismatch on dock response")
        if rseq != self.seq:
            raise RuntimeError(f"Sequence mismatch ({rseq} != {self.seq})")
        if status == 0xFF:
            code = rpayload[0] if rpayload else 0xFF
            raise RuntimeError(f"Dock returned error code 0x{code:02X}")
        if status != (0x80 | cmd):
            raise RuntimeError(f"Unexpected status 0x{status:02X}")
        return rpayload

    def identify(self) -> dict:
        pl = self.xfer(CMD_IDENTIFY)
        dtype, hw_rev, proto_ver, flags = struct.unpack("<BBHB", pl[:5])
        name = pl[8:32].split(b"\x00", 1)[0].decode("ascii", errors="replace")
        return {"dock_type": dtype, "hw_rev": hw_rev, "proto_ver": proto_ver, "flags": flags, "name": name}

    def set_power(self, on: bool):
        return self.xfer(CMD_POWER, bytes([1 if on else 0]))

    def probe(self) -> dict:
        pl = self.xfer(CMD_PROBE_CART)
        dtype, mapper, flags, region, prg_sz, chr_sz, sram_sz, crc32 = struct.unpack("<BBBBIIII", pl[:20])
        hdr16 = pl[20:36]
        return {
            "dock_type": dtype, "mapper_id": mapper, "flags": flags, "sms_region": region,
            "prg_size": prg_sz, "chr_size": chr_sz, "sram_size": sram_sz,
            "crc32": crc32, "header16": hdr16,
        }

    def read_region(self, cmd: int, mapper: int, total_len: int) -> bytes:
        out = bytearray()
        off = 0
        while off < total_len:
            chunk = min(2048, total_len - off)
            req = struct.pack("<IHBB", off, chunk, mapper, 0)
            out.extend(self.xfer(cmd, req))
            off += chunk
        return bytes(out)

    def write_sram(self, mapper: int, data: bytes):
        off = 0
        while off < len(data):
            chunk = data[off:off + 1024]
            req = struct.pack("<IHBB", off, len(chunk), mapper, 0) + chunk
            self.xfer(CMD_WRITE_SRAM, req)
            off += len(chunk)


def autodetect_port() -> str:
    candidates = sorted(glob.glob("/dev/cu.usbmodem*") + glob.glob("/dev/ttyACM*"))
    if not candidates:
        raise SystemExit("No JES Cart Dock serial port found. Plug in your NES/SMS Dock or pass --port.")
    return candidates[0]


def main():
    ap = argparse.ArgumentParser(description="JES USB-C Cartridge Reader Dock Host Utility")
    ap.add_argument("--port", help="Serial device (auto-detected if omitted)")
    sub = ap.add_subparsers(dest="cmd", required=True)
    sub.add_parser("info", help="Identify dock and probe inserted cartridge")
    p_dump = sub.add_parser("dump-rom", help="Dump cartridge ROM to .nes or .sms file")
    p_dump.add_argument("-o", "--output", required=True)
    p_dsav = sub.add_parser("dump-sav", help="Backup cartridge battery SRAM to .sav file")
    p_dsav.add_argument("-o", "--output", required=True)
    p_wsav = sub.add_parser("write-sav", help="Restore .sav file back to cartridge battery SRAM")
    p_wsav.add_argument("-i", "--input", required=True)
    args = ap.parse_args()

    port_path = args.port or autodetect_port()
    port = RawSerialPort(port_path)
    dock = JESDockClient(port)
    try:
        ident = dock.identify()
        print(f"Connected: {ident['name']} (Rev 0.{ident['hw_rev']}, proto v{ident['proto_ver']>>8}.{ident['proto_ver']&0xFF})")
        dock.set_power(True)
        info = dock.probe()
        if info["dock_type"] == 1:
            mname = NES_MAPPERS.get(info["mapper_id"], f"Mapper {info['mapper_id']}")
            mir = "4-Screen" if (info["flags"] & 4) else ("Vertical" if (info["flags"] & 8) else "Horizontal")
            print(f"NES Cart : {mname} (ID {info['mapper_id']}), PRG={info['prg_size']//1024} KB, "
                  f"CHR={info['chr_size']//1024} KB ({'RAM' if info['flags']&2 else 'ROM'}), "
                  f"Mirror={mir}, SRAM={info['sram_size']//1024} KB, CRC32=0x{info['crc32']:08X}")
        else:
            mname = "Codemasters" if info["mapper_id"] == 1 else "Sega Mapper"
            tmr = "TMR SEGA OK" if (info["flags"] & 0x10) else "No TMR header"
            print(f"SMS Cart : {mname}, ROM={info['prg_size']//1024} KB, {tmr}, "
                  f"SRAM={info['sram_size']//1024} KB, CRC32=0x{info['crc32']:08X}")

        if args.cmd == "dump-rom":
            t0 = time.monotonic()
            prg = dock.read_region(CMD_READ_PRG, info["mapper_id"], info["prg_size"])
            if info["dock_type"] == 1:
                chr_data = dock.read_region(CMD_READ_CHR, info["mapper_id"], info["chr_size"]) if info["chr_size"] else b""
                rom_bytes = info["header16"] + prg + chr_data
            else:
                rom_bytes = prg
            with open(args.output, "wb") as f:
                f.write(rom_bytes)
            print(f"Wrote {len(rom_bytes)} bytes -> {args.output} in {time.monotonic()-t0:.2f}s")
        elif args.cmd == "dump-sav":
            if info["sram_size"] == 0:
                raise SystemExit("Cartridge has no battery-backed SRAM.")
            sav = dock.read_region(CMD_READ_SRAM, info["mapper_id"], info["sram_size"])
            with open(args.output, "wb") as f:
                f.write(sav)
            print(f"Backed up {len(sav)} bytes SRAM -> {args.output}")
        elif args.cmd == "write-sav":
            data = open(args.input, "rb").read()
            if info["sram_size"] == 0 or len(data) > info["sram_size"]:
                raise SystemExit(f"SRAM size mismatch: file={len(data)}, cart={info['sram_size']}")
            dock.write_sram(info["mapper_id"], data)
            verify = dock.read_region(CMD_READ_SRAM, info["mapper_id"], len(data))
            if verify != data:
                raise SystemExit("ERROR: SRAM readback verification failed!")
            print(f"Restored and verified {len(data)} bytes SRAM from {args.input}")
    finally:
        try:
            dock.set_power(False)
        except Exception:
            pass
        port.close()


if __name__ == "__main__":
    main()
