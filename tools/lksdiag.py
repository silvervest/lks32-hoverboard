#!/usr/bin/env python3
"""Read the F1b diagnostics block (g_diag) from a running wheel board over SWD.

Attaches without halting the core, finds g_diag via the firmware ELF's symbol
table, and prints decoded ADC averages and hall-sensor state.

Examples:
  python lksdiag.py                      # one reading
  python lksdiag.py --watch 30           # refresh every 0.5 s for 30 s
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

DEFAULT_ELF = Path(__file__).resolve().parents[1] / "firmware" / "build" / "lks32_wheel_master.elf"
DIAG_MAGIC = 0x47414944
LAYOUT_V1 = "<IIIII10hh2x10iIiIIII32sI"
MV_PER_COUNT = 3600.0 / 2048.0  # +-3.6 V full scale, 12-bit signed

SLOTS = [  # order must match enum adc_slot (adc.h)
    ("IA", "phase A FET-drop amp (OPA1)"),
    ("IB", "phase B FET-drop amp (OPA3)"),
    ("IBUS", "bus shunt amp (OPA0, ~0 at valley)"),
    ("VBAT", "P0.13 battery divider"),
    ("BUTTON", "P0.0 power button"),
    ("CHARGER", "P0.5 charger detect"),
    ("TEMP", "internal temperature"),
    ("VSS", "internal ground ref"),
    ("P0.3", "spare analog"),
    ("P2.9", "spare analog"),
]


def find_symbol(elf_path: Path, name: str) -> tuple[int, int]:
    with open(elf_path, "rb") as f:
        elf = ELFFile(f)
        for sec in elf.iter_sections():
            if isinstance(sec, SymbolTableSection):
                for sym in sec.iter_symbols():
                    if sym.name == name:
                        return sym["st_value"], sym["st_size"]
    raise SystemExit(f"symbol {name} not found in {elf_path}")


def decode(raw: bytes) -> dict:
    f = struct.unpack(LAYOUT_V1, raw[: struct.calcsize(LAYOUT_V1)])
    d = {
        "magic": f[0], "version": f[1], "millis": f[2], "scans": f[3], "scan_errors": f[4],
        "raw": f[5:15], "avg_x16": f[16:26],
        "hall_state": f[26], "hall_position": f[27], "hall_edges": f[28],
        "hall_invalid": f[29], "hall_bad_steps": f[30], "hall_log_idx": f[31],
        "hall_log": f[32], "reset_src": f[33],
    }
    return d


def show(d: dict) -> None:
    print(f"t={d['millis'] / 1000:.1f}s  scans={d['scans']}  scan_errors={d['scan_errors']}  "
          f"reset_src={d['reset_src']:#x}")
    print(f"  {'slot':8} {'raw':>6} {'avg':>9} {'pin mV':>8}  source")
    for i, (name, desc) in enumerate(SLOTS):
        avg = d["avg_x16"][i] / 16.0
        print(f"  {name:8} {d['raw'][i]:6d} {avg:9.2f} {avg * MV_PER_COUNT:8.1f}  {desc}")
    n = d["hall_log_idx"]
    log = d["hall_log"]
    recent = [log[(n - k - 1) % len(log)] for k in range(min(n, len(log)))][::-1]
    print(f"  hall state={d['hall_state']} ({d['hall_state']:03b})  position={d['hall_position']}  "
          f"edges={d['hall_edges']}  invalid_samples={d['hall_invalid']}  bad_steps={d['hall_bad_steps']}")
    print(f"  hall recent: {' '.join(str(x) for x in recent) if recent else '-'}")


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--elf", type=Path, default=DEFAULT_ELF)
    ap.add_argument("--watch", type=float, default=0.0, help="keep refreshing for this many seconds")
    ap.add_argument("--interval", type=float, default=0.5)
    ap.add_argument("--freq", type=int, default=1_000_000)
    args = ap.parse_args()

    addr, size = find_symbol(args.elf, "g_diag")
    need = struct.calcsize(LAYOUT_V1)
    if size and size < need:
        raise SystemExit(f"g_diag is {size} bytes, expected >= {need}: ELF/tool mismatch")

    session = ConnectHelper.session_with_chosen_probe(
        blocking=False, return_first=True,
        options={"target_override": "cortex_m", "connect_mode": "attach", "frequency": args.freq})
    if session is None:
        raise SystemExit("no debug probe found")
    with session:
        t = session.target
        deadline = time.monotonic() + args.watch
        while True:
            d = decode(bytes(t.read_memory_block8(addr, need)))
            if d["magic"] != DIAG_MAGIC:
                raise SystemExit(f"bad magic {d['magic']:#x} at {addr:#x}: board isn't running this ELF's firmware")
            show(d)
            if time.monotonic() >= deadline:
                break
            time.sleep(args.interval)
            print()
    return 0


if __name__ == "__main__":
    sys.exit(main())
