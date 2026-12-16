#!/usr/bin/env python3
"""Drive the wheel firmware (F3) over SWD.

Attaches with pyOCD without halting the core. The firmware enforces every limit
itself (|Vq| <= 250 of 1023, |speed| <= 150 rpm, ~160 rpm overspeed trip, 300 ms
keepalive timeout, bus-current / voltage / hall faults). This tool always sends
IDLE when a drive command ends, on Ctrl-C, or on error.

Vq is the torque command: -1023..+1023, 1023 = full linear modulation; the sign
sets the direction (+ = forward = hall sequence 3-1-5-4-6-2).

Examples:
  python lksmotor.py status
  python lksmotor.py watch --time 20             # outputs off; turn the wheel by hand
  python lksmotor.py clear
  python lksmotor.py drive --vq 60 --time 5
  python lksmotor.py ramp --start 60 --peak 200 --time 20
  python lksmotor.py speed --rpm 60 --time 10
  python lksmotor.py speed --rpm 60 --time 10 --kp 2.0 --ki 20 --ff 50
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

CMD_MAGIC = 0x4D434D44
CMD_FMT = "<IIIIiIiiiiI"                         # struct motor_cmd
STAT_FMT = "<IIIiIIII4h4hIiiihhHHBBBBII64I"      # struct motor_status
MODE_IDLE, MODE_DRIVE, MODE_SPEED = 0, 1, 2
MODE_NAMES = {MODE_IDLE: "idle", MODE_DRIVE: "drive", MODE_SPEED: "speed"}
FLAG_NO_ID_LOOP = 1
FAULTS = {0: "TIMEOUT", 1: "OVERCURRENT", 2: "UNDERVOLT", 3: "OVERVOLT", 4: "HALL",
          5: "OVERSPEED", 6: "BAD_CMD", 8: "ADC"}
IBUS_COUNTS_PER_A = 34.0   # computed from the traced gain; to be confirmed on the bench
EDGES_PER_REV = 90
WHEEL_DIAMETER_M = 0.203  # hub motor + printed tyre, sized to the mower's stock 8" wheels

DEFAULT_KP, DEFAULT_KI, DEFAULT_FF = 2.0, 20, 50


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


STAT_KEYS = ["mode", "faults", "seq_seen", "vq", "angle", "hall", "edges", "edges_per_s",
             "ia_off", "ib_off", "ibus_off", "_pad", "ia", "ib", "ibus", "ibus_peak", "isr",
             "rpm_x10", "odom", "vq_cmd", "vd", "id", "per", "step",
             "low", "dir", "nsame", "full", "bad_steps", "log_idx"]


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
        return dict(zip(STAT_KEYS, f))

    def send(self, mode: int, vq: int = 0, rpm_x10: int = 0, kp_x10: int = 0, ki: int = 0,
             ff: int = 0, flags: int = 0, clear: bool = False) -> None:
        self.seq = (self.seq + 1) & 0xFFFFFFFF
        body = struct.pack(CMD_FMT, CMD_MAGIC, 0, self.ka, mode, vq, 1 if clear else 0,
                           rpm_x10, kp_x10, ki, ff, flags)
        self.t.write_memory_block8(self.cmd_addr + 8, list(body[8:]))  # params first
        self.t.write32(self.cmd_addr + 0, CMD_MAGIC)
        self.t.write32(self.cmd_addr + 4, self.seq)                    # seq last

    def keepalive(self) -> None:
        self.ka = (self.ka + 1) & 0xFFFFFFFF
        self.t.write32(self.cmd_addr + 8, self.ka)


def line(s: dict) -> str:
    rpm = s["rpm_x10"] / 10.0
    mps = rpm / 60.0 * 3.14159 * WHEEL_DIAMETER_M
    flags = ("LOW" if s["low"] else "hi ") + (" fwd" if s["dir"] else " rev")
    return (f"{MODE_NAMES.get(s['mode'], '?'):5} vq={s['vq']:4d}/{s['vq_cmd']:4d}  "
            f"rpm={rpm:6.1f} ({mps:4.2f} m/s, {s['edges_per_s']:3d} e/s)  odom={s['odom']:6d}  "
            f"{flags} per={s['per']:5d} vd={s['vd']:5d} id={s['id']:5d}  "
            f"Ibus={s['ibus'] / IBUS_COUNTS_PER_A:5.2f}A (pk {s['ibus_peak'] / IBUS_COUNTS_PER_A:4.2f})  "
            f"hall={s['hall']} bad={s['bad_steps']}  faults={fault_str(s['faults'])}")


def run_loop(m: Motor, duration: float, update=None, period: float = 0.5, drive: bool = True) -> None:
    """Keep alive (if driving), print every `period`, stop on a fault.
    update(t) may send a new command; it returns True if it sent one."""
    t0 = time.monotonic()
    next_print = 0.0
    while True:
        t = time.monotonic() - t0
        if t >= duration:
            return
        sent = update(t) if update else False
        if drive and not sent:
            m.keepalive()
        s = m.status()
        if drive and s["faults"]:
            print("FAULT: " + line(s))
            return
        if t >= next_print:
            print(f"t={t:5.1f}  " + line(s))
            next_print = t + period
        time.sleep(0.05)


def pi_args(args) -> dict:
    return {"kp_x10": int(round(args.kp * 10)), "ki": args.ki, "ff": args.ff,
            "flags": FLAG_NO_ID_LOOP if args.no_id_loop else 0}


def cmd_status(m: Motor, args) -> None:
    s = m.status()
    print(line(s))
    print(f"offsets: Ia={s['ia_off']} Ib={s['ib_off']} Ibus={s['ibus_off']} counts   "
          f"isr_count={s['isr']}  step={s['step']} nsame={s['nsame']} full={s['full']}")


def cmd_watch(m: Motor, args) -> None:
    print("outputs stay off; turn the wheel by hand")
    run_loop(m, args.time, period=0.25, drive=False)


def cmd_clear(m: Motor, args) -> None:
    m.send(MODE_IDLE, clear=True)
    time.sleep(0.05)
    print(line(m.status()))


def cmd_drive(m: Motor, args) -> None:
    m.send(MODE_DRIVE, vq=args.vq, flags=FLAG_NO_ID_LOOP if args.no_id_loop else 0)
    run_loop(m, args.time)


def cmd_ramp(m: Motor, args) -> None:
    """Triangle profile: --start -> --peak over half of --time, back to --start, then stop."""
    half = args.time / 2.0
    flags = FLAG_NO_ID_LOOP if args.no_id_loop else 0
    state = {"vq": args.start}
    m.send(MODE_DRIVE, vq=args.start, flags=flags)

    def update(t: float) -> bool:
        frac = t / half if t < half else (args.time - t) / half
        vq = int(round(args.start + (args.peak - args.start) * frac))
        if vq != state["vq"]:
            state["vq"] = vq
            m.send(MODE_DRIVE, vq=vq, flags=flags)  # a new command also counts as a keepalive
            return True
        return False

    run_loop(m, args.time, update)


def cmd_speed(m: Motor, args) -> None:
    m.send(MODE_SPEED, rpm_x10=int(round(args.rpm * 10)), **pi_args(args))
    run_loop(m, args.time)


def cmd_speed_steps(m: Motor, args) -> None:
    """Hold each of --rpms for --step seconds in turn, then stop."""
    rpms = [float(x) for x in args.rpms.split(",")]
    state = {"i": -1}
    pa = pi_args(args)

    def update(t: float) -> bool:
        i = min(int(t / args.step), len(rpms) - 1)
        if i != state["i"]:
            state["i"] = i
            print(f"--- target {rpms[i]:.1f} rpm")
            m.send(MODE_SPEED, rpm_x10=int(round(rpms[i] * 10)), **pa)
            return True
        return False

    run_loop(m, args.step * len(rpms), update, period=0.25)


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--elf", type=Path, default=DEFAULT_ELF)
    ap.add_argument("--freq", type=int, default=1_000_000)
    sub = ap.add_subparsers(dest="cmd", required=True)
    sub.add_parser("status")
    p = sub.add_parser("watch", help="read-only: print the angle estimator while idle")
    p.add_argument("--time", type=float, default=20.0)
    sub.add_parser("clear", help="clear latched faults")

    def drive_opts(p):
        p.add_argument("--time", type=float, default=5.0)
        p.add_argument("--no-id-loop", action="store_true", help="keep Vd = 0 at speed")

    p = sub.add_parser("drive", help="drive at a fixed Vq (sign = direction)")
    p.add_argument("--vq", type=int, required=True)
    drive_opts(p)
    p = sub.add_parser("ramp", help="triangle Vq profile start -> peak -> start, then stop")
    p.add_argument("--start", type=int, required=True)
    p.add_argument("--peak", type=int, required=True)
    drive_opts(p)

    def pi_opts(p):
        p.add_argument("--kp", type=float, default=DEFAULT_KP, help="Vq per rpm")
        p.add_argument("--ki", type=int, default=DEFAULT_KI, help="Vq per rpm per second")
        p.add_argument("--ff", type=int, default=DEFAULT_FF, help="static feed-forward, Vq")

    p = sub.add_parser("speed", help="closed-loop speed (rpm, sign = direction)")
    p.add_argument("--rpm", type=float, required=True)
    drive_opts(p)
    pi_opts(p)
    p = sub.add_parser("speed-steps", help="closed-loop speed steps, e.g. --rpms 20,60,120,60,0")
    p.add_argument("--rpms", required=True)
    p.add_argument("--step", type=float, default=4.0, help="seconds per step")
    p.add_argument("--no-id-loop", action="store_true")
    pi_opts(p)
    args = ap.parse_args()

    session = ConnectHelper.session_with_chosen_probe(
        blocking=False, return_first=True,
        options={"target_override": "cortex_m", "connect_mode": "attach", "frequency": args.freq})
    if session is None:
        raise SystemExit("no debug probe found")
    driving = args.cmd in ("drive", "ramp", "speed", "speed-steps")
    with session:
        m = Motor(session.target, args.elf)
        try:
            {"status": cmd_status, "watch": cmd_watch, "clear": cmd_clear, "drive": cmd_drive,
             "ramp": cmd_ramp, "speed": cmd_speed, "speed-steps": cmd_speed_steps}[args.cmd](m, args)
        except KeyboardInterrupt:
            print("interrupted")
        finally:
            if driving:
                try:
                    m.send(MODE_IDLE)
                    time.sleep(0.05)
                    print("stopped: " + line(m.status()))
                except Exception as exc:  # noqa: BLE001
                    print(f"WARNING: stop failed ({exc}); firmware keepalive timeout will stop it")
    return 0


if __name__ == "__main__":
    sys.exit(main())
