#!/usr/bin/env python3
"""Drive the F2 motor firmware (port of the stock low-speed drive) over SWD.

Attaches with pyOCD without halting the core. The firmware enforces every limit
itself (|Vq| <= 120 of 1023, ~50 rpm overspeed trip, 300 ms keepalive timeout,
bus-current / voltage / hall faults). This tool always sends IDLE when it ends,
on Ctrl-C, or on error.

Vq is the stock torque command: -1023..+1023, 1023 = full linear modulation;
the sign sets the direction.

Examples:
  python lksmotor.py status
  python lksmotor.py clear
  python lksmotor.py drive --vq 60 --time 5
  python lksmotor.py drive --vq -60 --time 5
"""
from __future__ import annotations

import argparse
import struct
import sys
import time
from pathlib import Path

from elftools.elf.elffile import ELFFile
from elftools.elf.sections import SymbolTableSection
from pyocd.core.helpers import ConnectHelper

DEFAULT_ELF = Path(__file__).resolve().parents[1] / "firmware" / "build" / "lks32_wheel.elf"

CMD_MAGIC = 0x4D434D44
CMD_FMT = "<IIIIiI"                  # struct motor_cmd
STAT_FMT = "<IIIiIIII4h4hII64I"      # struct motor_status
MODE_IDLE, MODE_DRIVE = 0, 1
FAULTS = {0: "TIMEOUT", 1: "OVERCURRENT", 2: "UNDERVOLT", 3: "OVERVOLT", 4: "HALL",
          5: "OVERSPEED", 6: "BAD_CMD", 8: "ADC"}
IBUS_COUNTS_PER_A = 34.0   # computed from the traced gain; to be confirmed on the bench
EDGES_PER_REV = 90


def fault_str(f: int) -> str:
    return "|".join(n for b, n in FAULTS.items() if f & (1 << b)) or "none"


def find_symbol(elf_path: Path, name: str) -> tuple[int, int]:
    with open(elf_path, "rb") as f:
        elf = ELFFile(f)
        for sec in elf.iter_sections():
            if isinstance(sec, SymbolTableSection):
                for sym in sec.iter_symbols():
                    if sym.name == name:
                        return sym["st_value"], sym["st_size"]
    raise SystemExit(f"symbol {name} not found in {elf_path}")


class Motor:
    def __init__(self, target, elf: Path):
        self.t = target
        self.cmd_addr, cmd_size = find_symbol(elf, "g_mcmd")
        self.stat_addr, stat_size = find_symbol(elf, "g_mstat")
        if cmd_size != struct.calcsize(CMD_FMT) or stat_size != struct.calcsize(STAT_FMT):
            raise SystemExit(f"layout mismatch: g_mcmd {cmd_size} vs {struct.calcsize(CMD_FMT)}, "
                             f"g_mstat {stat_size} vs {struct.calcsize(STAT_FMT)}")
        cur = struct.unpack(CMD_FMT, bytes(self.t.read_memory_block8(self.cmd_addr, cmd_size)))
        self.seq, self.ka = cur[1], cur[2]

    def status(self) -> dict:
        raw = bytes(self.t.read_memory_block8(self.stat_addr, struct.calcsize(STAT_FMT)))
        f = struct.unpack(STAT_FMT, raw)
        return {"mode": f[0], "faults": f[1], "seq_seen": f[2], "vq": f[3], "angle": f[4],
                "hall": f[5], "edges": f[6], "edges_per_s": f[7],
                "ia_off": f[8], "ib_off": f[9], "ibus_off": f[10],
                "ia": f[12], "ib": f[13], "ibus": f[14], "ibus_peak": f[15],
                "isr": f[16], "log_idx": f[17]}

    def send(self, mode: int, vq: int = 0, clear: bool = False) -> None:
        self.seq = (self.seq + 1) & 0xFFFFFFFF
        body = struct.pack(CMD_FMT, CMD_MAGIC, 0, self.ka, mode, vq, 1 if clear else 0)
        self.t.write_memory_block8(self.cmd_addr + 8, list(body[8:]))  # params first
        self.t.write32(self.cmd_addr + 0, CMD_MAGIC)
        self.t.write32(self.cmd_addr + 4, self.seq)                    # seq last

    def keepalive(self) -> None:
        self.ka = (self.ka + 1) & 0xFFFFFFFF
        self.t.write32(self.cmd_addr + 8, self.ka)


def line(s: dict) -> str:
    rpm = s["edges_per_s"] * 60.0 / EDGES_PER_REV
    return (f"mode={'drive' if s['mode'] == MODE_DRIVE else 'idle':5} vq={s['vq']:5d}  "
            f"angle={s['angle'] * 360 / 65536:5.1f}  hall={s['hall']}  edges={s['edges']:5d} "
            f"({s['edges_per_s']}/s = {rpm:4.1f} rpm)  Ibus={s['ibus'] / IBUS_COUNTS_PER_A:5.2f}A "
            f"(peak {s['ibus_peak'] / IBUS_COUNTS_PER_A:4.2f}A)  raw Ia/Ib={s['ia']}/{s['ib']}  "
            f"faults={fault_str(s['faults'])}")


def cmd_status(m: Motor, args) -> None:
    s = m.status()
    print(line(s))
    print(f"offsets: Ia={s['ia_off']} Ib={s['ib_off']} Ibus={s['ibus_off']} counts   isr_count={s['isr']}")


def cmd_clear(m: Motor, args) -> None:
    m.send(MODE_IDLE, clear=True)
    time.sleep(0.05)
    print(line(m.status()))


def cmd_drive(m: Motor, args) -> None:
    m.send(MODE_DRIVE, vq=args.vq)
    end = time.monotonic() + args.time
    next_print = 0.0
    while time.monotonic() < end:
        m.keepalive()
        s = m.status()
        if s["faults"]:
            print("FAULT: " + line(s))
            return
        if time.monotonic() >= next_print:
            print(line(s))
            next_print = time.monotonic() + 0.5
        time.sleep(0.05)


def cmd_ramp(m: Motor, args) -> None:
    """Triangle profile: --start -> --peak over half of --time, back to --start, then stop."""
    half = args.time / 2.0
    t0 = time.monotonic()
    m.send(MODE_DRIVE, vq=args.start)
    last_vq = args.start
    next_print = 0.0
    while True:
        t = time.monotonic() - t0
        if t >= args.time:
            break
        frac = t / half if t < half else (args.time - t) / half
        vq = int(round(args.start + (args.peak - args.start) * frac))
        if vq != last_vq:
            m.send(MODE_DRIVE, vq=vq)  # a new command also counts as a keepalive
            last_vq = vq
        else:
            m.keepalive()
        s = m.status()
        if s["faults"]:
            print("FAULT: " + line(s))
            return
        if time.monotonic() >= next_print:
            print(f"t={t:4.1f}s  target vq={vq:5d}  " + line(s))
            next_print = time.monotonic() + 0.5
        time.sleep(0.05)


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--elf", type=Path, default=DEFAULT_ELF)
    ap.add_argument("--freq", type=int, default=1_000_000)
    sub = ap.add_subparsers(dest="cmd", required=True)
    sub.add_parser("status")
    sub.add_parser("clear", help="clear latched faults")
    p = sub.add_parser("drive", help="drive at a fixed Vq (sign = direction)")
    p.add_argument("--vq", type=int, required=True)
    p.add_argument("--time", type=float, default=5.0)
    p = sub.add_parser("ramp", help="triangle Vq profile start -> peak -> start, then stop")
    p.add_argument("--start", type=int, required=True)
    p.add_argument("--peak", type=int, required=True)
    p.add_argument("--time", type=float, default=10.0)
    args = ap.parse_args()

    session = ConnectHelper.session_with_chosen_probe(
        blocking=False, return_first=True,
        options={"target_override": "cortex_m", "connect_mode": "attach", "frequency": args.freq})
    if session is None:
        raise SystemExit("no debug probe found")
    with session:
        m = Motor(session.target, args.elf)
        try:
            {"status": cmd_status, "clear": cmd_clear, "drive": cmd_drive,
             "ramp": cmd_ramp}[args.cmd](m, args)
        except KeyboardInterrupt:
            print("interrupted")
        finally:
            if args.cmd in ("drive", "ramp"):
                try:
                    m.send(MODE_IDLE)
                    time.sleep(0.05)
                    print("stopped: " + line(m.status()))
                except Exception as exc:  # noqa: BLE001
                    print(f"WARNING: stop failed ({exc}); firmware keepalive timeout will stop it")
    return 0


if __name__ == "__main__":
    sys.exit(main())
