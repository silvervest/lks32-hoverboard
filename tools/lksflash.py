#!/usr/bin/env python3
"""SWD flash tool for the LKS32MC08x (Razor Hovertrax Brights wheel boards).

Uses pyOCD with a generic Cortex-M target and drives the LKS32 FLASH controller
registers directly over SWD (there is no LKS32 flash algorithm/pack for pyOCD).
Sequences follow the Linko SDK driver (lks32MC08x_Flash.c) and the stock-firmware
RE (re/FINDINGS.md section 10).

Safety rails:
- Motor PWM outputs are forced off (MCPWM MOE cleared) before the core is halted.
- Sectors at 0x7C00..0x7FFF (stock mode/IMU-calibration data) are refused unless
  --allow-data-sectors is given.
- The NVR region (factory trims) is never selected: CFG.REGION is always cleared.
- Every erase and write is verified by reading flash back.

Examples:
  python lksflash.py info --wait 60
  python lksflash.py read backup.bin --wait 60
  python lksflash.py write firmware.bin --wait 60
  python lksflash.py write stock_dump_32k.bin --allow-data-sectors --wait 60
"""
from __future__ import annotations

import argparse
import sys
import time

from pyocd.core.helpers import ConnectHelper

FLASH_SIZE = 0x8000
SECTOR = 512
DATA_SECTORS_START = 0x7C00

FLASH_BASE = 0x40000400
FLASH_CFG = FLASH_BASE + 0x00
FLASH_ADDR = FLASH_BASE + 0x04
FLASH_WDATA = FLASH_BASE + 0x08
FLASH_ERASE = FLASH_BASE + 0x10
FLASH_READY = FLASH_BASE + 0x18

CFG_ERS_EN = 1 << 31
CFG_PRG_EN = 1 << 27
CFG_ERS_TYPE = 1 << 15
CFG_REGION = 1 << 11
ERASE_KEY = 0x7654DCBA

MCPWM_FAIL = 0x40011C64
MCPWM_PRT = 0x40011C74
MCPWM_MOE = 1 << 6

SCB_CPUID = 0xE000ED00
SYS_AFE_REG5 = 0x40000034


def log(msg: str) -> None:
    print(msg, flush=True)


def open_session(wait_s: float, freq: int):
    """Connect, retrying until wait_s elapses (boards only power up while latched)."""
    deadline = time.monotonic() + wait_s
    attempt = 0
    while True:
        attempt += 1
        session = None
        try:
            session = ConnectHelper.session_with_chosen_probe(
                blocking=False,
                return_first=True,
                options={
                    "target_override": "cortex_m",
                    "connect_mode": "attach",
                    "frequency": freq,
                },
            )
            if session is None:
                raise RuntimeError("no debug probe found")
            session.open()
            cpuid = session.target.read32(SCB_CPUID)
            if cpuid == 0 or cpuid == 0xFFFFFFFF:
                raise RuntimeError(f"bad CPUID {cpuid:#x}")
            log(f"connected on attempt {attempt}, CPUID {cpuid:#010x}")
            return session
        except Exception as exc:  # noqa: BLE001 - probe errors come in many types
            if session is not None:
                try:
                    session.close()
                except Exception:  # noqa: BLE001
                    pass
            if time.monotonic() >= deadline:
                raise SystemExit(f"could not connect after {attempt} attempts: {exc}")
            if attempt == 1:
                log("waiting for target (power the board / bridge the power button)...")
            time.sleep(0.5)


def outputs_off(t) -> None:
    t.write32(MCPWM_PRT, 0xDEAD)
    t.write32(MCPWM_FAIL, t.read32(MCPWM_FAIL) & ~MCPWM_MOE)
    t.write32(MCPWM_PRT, 0xCAFE)


def prepare(t) -> None:
    outputs_off(t)
    t.halt()
    outputs_off(t)  # again, in case an ISR re-enabled them before the halt landed
    log("core halted, PWM outputs off")


def wait_ready(t, timeout_s: float = 0.5) -> None:
    deadline = time.monotonic() + timeout_s
    while time.monotonic() < deadline:
        if t.read32(FLASH_READY) & 1:
            return
        time.sleep(0.001)
    log("warning: FLASH_READY bit0 never set; relying on read-back verify")


def cfg_clear(t, mask: int) -> None:
    t.write32(FLASH_CFG, t.read32(FLASH_CFG) & ~mask)


def erase_sector(t, addr: int) -> None:
    cfg_clear(t, CFG_ERS_EN | CFG_PRG_EN | CFG_ERS_TYPE | CFG_REGION)
    t.write32(FLASH_ADDR, addr)
    t.write32(FLASH_CFG, t.read32(FLASH_CFG) | CFG_ERS_EN)
    t.write32(FLASH_ERASE, ERASE_KEY)
    time.sleep(0.01)
    wait_ready(t)
    cfg_clear(t, CFG_ERS_EN)
    blank = t.read_memory_block8(addr, SECTOR)
    if any(b != 0xFF for b in blank):
        raise SystemExit(f"erase verify failed at sector {addr:#06x}")


def program(t, addr: int, data: bytes) -> None:
    cfg_clear(t, CFG_ERS_EN | CFG_PRG_EN | CFG_ERS_TYPE | CFG_REGION)
    t.write32(FLASH_ADDR, addr)
    t.write32(FLASH_CFG, t.read32(FLASH_CFG) | CFG_PRG_EN)
    for off in range(0, len(data), 4):
        word = int.from_bytes(data[off:off + 4], "little")
        if word == 0xFFFFFFFF:
            continue  # already erased
        t.write32(FLASH_ADDR, addr + off)
        t.write32(FLASH_WDATA, word)
    wait_ready(t)
    cfg_clear(t, CFG_PRG_EN | CFG_REGION)


def check_range(addr: int, size: int, allow_data: bool) -> list[int]:
    if addr % SECTOR:
        raise SystemExit(f"address {addr:#x} must be {SECTOR}-byte aligned")
    if size <= 0 or addr + size > FLASH_SIZE:
        raise SystemExit(f"range {addr:#x}+{size:#x} outside flash (0..{FLASH_SIZE:#x})")
    sectors = list(range(addr, addr + size, SECTOR))
    touched = [s for s in sectors if s >= DATA_SECTORS_START]
    if touched and not allow_data:
        raise SystemExit(
            "refusing to touch data sectors "
            + ", ".join(f"{s:#06x}" for s in touched)
            + " (stock mode/IMU calibration); pass --allow-data-sectors to override"
        )
    return sectors


def cmd_info(session, args) -> None:
    t = session.target
    log(f"FLASH_CFG    {t.read32(FLASH_CFG):#010x}")
    log(f"FLASH_READY  {t.read32(FLASH_READY):#010x}")
    log(f"SYS_AFE_REG5 {t.read32(SYS_AFE_REG5):#010x}")
    log(f"MCPWM_FAIL   {t.read32(MCPWM_FAIL):#010x}")
    vec = t.read_memory_block32(0, 4)
    log("vectors      " + " ".join(f"{v:#010x}" for v in vec))


def cmd_read(session, args) -> None:
    data = bytes(session.target.read_memory_block8(args.start, args.size))
    with open(args.file, "wb") as f:
        f.write(data)
    log(f"read {len(data)} bytes from {args.start:#x} -> {args.file}")


def cmd_erase(session, args) -> None:
    sectors = check_range(args.start, args.size, args.allow_data_sectors)
    t = session.target
    prepare(t)
    for s in sectors:
        erase_sector(t, s)
    log(f"erased {len(sectors)} sector(s) {sectors[0]:#06x}..{sectors[-1] + SECTOR - 1:#06x}")


def cmd_write(session, args) -> None:
    with open(args.file, "rb") as f:
        data = f.read()
    if args.file_offset is not None:
        data = data[args.file_offset:]
    if args.length is not None:
        data = data[:args.length]
    if not data:
        raise SystemExit("nothing to write (check --file-offset/--length)")
    data += b"\xff" * (-len(data) % SECTOR)
    sectors = check_range(args.addr, len(data), args.allow_data_sectors)
    t = session.target
    prepare(t)
    start = time.monotonic()
    for i, s in enumerate(sectors):
        chunk = data[s - args.addr:s - args.addr + SECTOR]
        if not args.force and bytes(t.read_memory_block8(s, SECTOR)) == chunk:
            continue
        erase_sector(t, s)
        program(t, s, chunk)
        if (i + 1) % 8 == 0 or i == len(sectors) - 1:
            log(f"  {s + SECTOR - args.addr}/{len(data)} bytes")
    readback = bytes(t.read_memory_block8(args.addr, len(data)))
    if readback != data:
        bad = next(i for i in range(len(data)) if readback[i] != data[i])
        raise SystemExit(f"VERIFY FAILED at {args.addr + bad:#06x}")
    log(f"wrote and verified {len(data)} bytes at {args.addr:#x} in {time.monotonic() - start:.1f}s")
    if args.reset:
        t.reset()
        log("reset issued; target running")
    else:
        log("target left halted (use 'reset' to run)")


def cmd_verify(session, args) -> None:
    with open(args.file, "rb") as f:
        data = f.read()
    readback = bytes(session.target.read_memory_block8(args.addr, len(data)))
    diffs = [i for i in range(len(data)) if readback[i] != data[i]]
    if diffs:
        raise SystemExit(f"{len(diffs)} differing bytes, first at {args.addr + diffs[0]:#06x}")
    log(f"verify OK: {len(data)} bytes match at {args.addr:#x}")


def cmd_reset(session, args) -> None:
    session.target.reset()
    log("reset issued; target running")


def main() -> None:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--wait", type=float, default=10.0, help="seconds to keep retrying the connection")
    ap.add_argument("--freq", type=int, default=1_000_000, help="SWD clock in Hz")
    sub = ap.add_subparsers(dest="cmd", required=True)

    sub.add_parser("info", help="show CPUID, flash/AFE/PWM state and vectors")

    p = sub.add_parser("read", help="dump flash to a file")
    p.add_argument("file")
    p.add_argument("--start", type=lambda s: int(s, 0), default=0)
    p.add_argument("--size", type=lambda s: int(s, 0), default=FLASH_SIZE)

    p = sub.add_parser("erase", help="erase a sector-aligned range")
    p.add_argument("--start", type=lambda s: int(s, 0), required=True)
    p.add_argument("--size", type=lambda s: int(s, 0), default=SECTOR)
    p.add_argument("--allow-data-sectors", action="store_true")

    p = sub.add_parser("write", help="erase+program+verify a binary image")
    p.add_argument("file")
    p.add_argument("--addr", type=lambda s: int(s, 0), default=0)
    p.add_argument("--allow-data-sectors", action="store_true")
    p.add_argument("--no-reset", dest="reset", action="store_false", help="leave the core halted")
    p.add_argument("--force", action="store_true", help="erase+program even sectors that already match")
    p.add_argument("--file-offset", type=lambda s: int(s, 0), help="take data from this offset in the file")
    p.add_argument("--length", type=lambda s: int(s, 0), help="take only this many bytes from the file")

    p = sub.add_parser("verify", help="compare flash with a file")
    p.add_argument("file")
    p.add_argument("--addr", type=lambda s: int(s, 0), default=0)

    sub.add_parser("reset", help="system reset and run")

    args = ap.parse_args()
    session = open_session(args.wait, args.freq)
    try:
        {
            "info": cmd_info,
            "read": cmd_read,
            "erase": cmd_erase,
            "write": cmd_write,
            "verify": cmd_verify,
            "reset": cmd_reset,
        }[args.cmd](session, args)
    finally:
        session.close()


if __name__ == "__main__":
    sys.exit(main())
