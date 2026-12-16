#!/usr/bin/env python3
"""Talk to the wheel firmware over its UART with the VESC protocol subset that
OpenMower's xesc_mini driver uses (F4).

This is the same traffic OpenMower sends: COMM_FW_VERSION once, then every 20 ms
COMM_SET_DUTY and COMM_GET_VALUES. Duty is the wheel's target speed in m/s
(duty 0.3 = 0.3 m/s); the firmware runs its speed loop on it.

Wire a 3.3 V USB-UART adapter to the board's 4-pin link connector:
adapter RX <- board T1, adapter TX -> board R1, GND <- G. Leave the `12` pin
unconnected: it carries ~13 V.

Every drive command ends by sending duty 0 for half a second, also on Ctrl-C or
error. Faults clear after 0.5 s of continuous zero-speed commands.

Examples:
  python lksvesc.py --port COM8 fw
  python lksvesc.py --port COM8 values --time 5
  python lksvesc.py --port COM8 duty --mps 0.3 --time 5
  python lksvesc.py --port COM8 steps --mps 0.1,0.3,0.5,0,-0.3,0 --step 3
"""
import argparse
import struct
import sys
import time

import serial

COMM_FW_VERSION = 0
COMM_GET_VALUES = 4
COMM_SET_DUTY = 5

POLE_PAIRS = 15
WHEEL_DIAMETER_M = 0.203  # must match MOTOR_WHEEL_DIAMETER_MM in the firmware
EDGES_PER_M = 90 / (3.14159 * WHEEL_DIAMETER_M)

FAULTS = {0: "none", 1: "OVERVOLT", 2: "UNDERVOLT", 4: "OVERCURRENT", 100: "TIMEOUT",
          101: "HALL", 102: "OVERSPEED", 103: "BAD_CMD", 104: "ADC", 105: "SUPPLY"}


def crc16(data: bytes) -> int:
    crc = 0
    for b in data:
        crc ^= b << 8
        for _ in range(8):
            crc = ((crc << 1) ^ 0x1021) if crc & 0x8000 else (crc << 1)
            crc &= 0xFFFF
    return crc


def frame(payload: bytes) -> bytes:
    return bytes([2, len(payload)]) + payload + struct.pack(">H", crc16(payload)) + b"\x03"


class Link:
    def __init__(self, port: str):
        self.ser = serial.Serial(port, 115200, timeout=0)
        self.buf = bytearray()
        self.bad = 0

    def send(self, payload: bytes):
        self.ser.write(frame(payload))

    def packets(self):
        """Yield every complete, valid payload received so far."""
        self.buf += self.ser.read(4096)
        while True:
            i = self.buf.find(2)
            if i < 0:
                self.buf.clear()
                return
            del self.buf[:i]
            if len(self.buf) < 2:
                return
            n = self.buf[1]
            if len(self.buf) < n + 5:
                return
            payload = bytes(self.buf[2:2 + n])
            crc = struct.unpack(">H", self.buf[2 + n:4 + n])[0]
            if self.buf[4 + n] != 3 or crc != crc16(payload):
                self.bad += 1
                del self.buf[:1]
                continue
            del self.buf[:n + 5]
            yield payload

    def request(self, cmd: int, timeout=0.2):
        self.send(bytes([cmd]))
        t0 = time.monotonic()
        while time.monotonic() - t0 < timeout:
            for p in self.packets():
                if p[0] == cmd:
                    return p
            time.sleep(0.002)
        return None

    def duty(self, mps: float):
        self.send(struct.pack(">Bi", COMM_SET_DUTY, int(round(mps * 100000))))


def decode_values(p: bytes) -> dict:
    g16 = lambda o: struct.unpack(">h", p[o:o + 2])[0]
    g32 = lambda o: struct.unpack(">i", p[o:o + 4])[0]
    erpm = g32(23)
    rpm = erpm / POLE_PAIRS
    return {
        "amps": g32(9) / 100.0,
        "duty": g16(21) / 1000.0,
        "rpm": rpm,
        "mps": rpm / 60.0 * 3.14159 * WHEEL_DIAMETER_M,
        "volts": g16(27) / 10.0,
        "tacho": g32(45),
        "tacho_abs": g32(49) & 0xFFFFFFFF,
        "fault": p[53],
    }


def fmt(v: dict) -> str:
    return (f"rpm={v['rpm']:6.1f} ({v['mps']:5.2f} m/s)  duty={v['duty']:6.3f}  "
            f"I={v['amps']:5.2f}A  V={v['volts']:4.1f}  tacho={v['tacho']:7d} abs={v['tacho_abs']:7d}  "
            f"fault={FAULTS.get(v['fault'], v['fault'])}")


def cmd_fw(link, _args):
    p = link.request(COMM_FW_VERSION)
    if p is None:
        sys.exit("no reply to COMM_FW_VERSION")
    name = p[3:].split(b"\0")[0].decode(errors="replace")
    print(f"fw {p[1]}.{p[2]} '{name}'")


def cmd_values(link, args):
    t0 = time.monotonic()
    while time.monotonic() - t0 < args.time:
        p = link.request(COMM_GET_VALUES)
        print(f"t={time.monotonic() - t0:5.1f}  " + (fmt(decode_values(p)) if p else "no reply"))
        time.sleep(0.25)


def run_profile(link, profile, period=0.02, print_every=0.25):
    """profile: list of (mps, seconds). Sends duty + values every 20 ms like OpenMower."""
    t_start = time.monotonic()
    last_print = -1.0
    replies = sent = 0
    try:
        for mps, secs in profile:
            print(f"--- {mps:+.2f} m/s")
            t_end = time.monotonic() + secs
            while time.monotonic() < t_end:
                link.duty(mps)
                link.send(bytes([COMM_GET_VALUES]))
                sent += 1
                time.sleep(period)
                for p in link.packets():
                    if p[0] == COMM_GET_VALUES:
                        replies += 1
                        now = time.monotonic() - t_start
                        if now - last_print >= print_every:
                            last_print = now
                            print(f"t={now:5.1f}  " + fmt(decode_values(p)))
    finally:
        t_end = time.monotonic() + 0.6
        while time.monotonic() < t_end:
            link.duty(0.0)
            time.sleep(period)
        print(f"stopped. values replies {replies}/{sent}, bad frames {link.bad}")


def cmd_duty(link, args):
    run_profile(link, [(args.mps, args.time)])


def cmd_steps(link, args):
    run_profile(link, [(float(x), args.step) for x in args.mps.split(",")])


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--port", required=True, help="serial port, e.g. COM8 or /dev/ttyACM0")
    sub = ap.add_subparsers(dest="cmd", required=True)
    sub.add_parser("fw", help="ask for the firmware version")
    p = sub.add_parser("values", help="poll COMM_GET_VALUES (motor stays off)")
    p.add_argument("--time", type=float, default=5.0)
    p = sub.add_parser("duty", help="drive at a fixed speed (m/s, sign = direction)")
    p.add_argument("--mps", type=float, required=True)
    p.add_argument("--time", type=float, default=5.0)
    p = sub.add_parser("steps", help="speed steps, e.g. --mps 0.1,0.3,0")
    p.add_argument("--mps", required=True)
    p.add_argument("--step", type=float, default=3.0, help="seconds per step")
    args = ap.parse_args()

    if args.cmd in ("duty", "steps"):
        speeds = [args.mps] if args.cmd == "duty" else [float(x) for x in args.mps.split(",")]
        if any(abs(s) > 1.2 for s in speeds):
            sys.exit("refusing speeds above 1.2 m/s")

    link = Link(args.port)
    {"fw": cmd_fw, "values": cmd_values, "duty": cmd_duty, "steps": cmd_steps}[args.cmd](link, args)


if __name__ == "__main__":
    main()
