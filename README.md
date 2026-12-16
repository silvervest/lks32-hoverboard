# lks32-hoverboard

Reverse engineering and open replacement firmware for the **Linko LKS32MC088**-based hoverboard motor controller boards found in the kids' **Razor Hovertrax Brights** (24 V, split master/slave boards, one per wheel).

The goal is to reuse cheap salvaged hoverboard boards as **general-purpose hub-motor controllers**: closed-loop speed control, odometry, and a simple serial command interface. This repository holds everything found about the board and the stock firmware, the tools to dump, flash and debug it over SWD, and our firmware.

> **Status (Dec 2026):** board and stock firmware fully mapped. SWD flashing works. Our firmware runs the hub motor under **closed-loop speed control** (±1 rpm at 60–120 rpm, both directions), with an interpolated rotor angle, a d-axis current loop and signed odometry (90 counts per wheel turn). **Phase F3 of 6.** Next: the host interface (a VESC-protocol subset over UART).
>
> Developed for [mowtonomous](https://github.com/silvervest/mowtonomous), a DIY autonomous lawn mower, but nothing here is mower-specific.

---

## Contents

- [The board at a glance](#the-board-at-a-glance)
- [Repository layout](#repository-layout)
- [Key findings](#key-findings)
- [Our firmware](#our-firmware)
- [Tools](#tools)
- [Getting started](#getting-started)
- [Reproducing the reverse engineering](#reproducing-the-reverse-engineering)
- [Safety](#safety)
- [What isn't in this repository](#what-isnt-in-this-repository)
- [Disclaimer](#disclaimer)

---

## The board at a glance

Board markings: `TD20073-V1.0`, `PU20220329013`. Two near-identical boards per hoverboard. The **master** has the power button and power latch. The **slave** is powered through the link cable. They run different firmware builds.

| | |
|---|---|
| ![Power stage: six Samwin MOSFETs, R004 shunt, phase pads C/B/A, SWD header P1](images/power-stage-swd-header.jpg) | ![LKS32MC088C6T8 close-up](images/mcu-lks32mc088c6t8.jpg) |
| **Power stage.** Six SW056R68E7T MOSFETs along the top edge, the **R004** bus shunt next to the bulk capacitor, phase pads **A (blue), B (green), C (yellow)** (silkscreen `B G Y` = wire colours), the three CSC4161 gate drivers below them, the MCU on the right, and the unpopulated 4-hole **SWD header P1** (`3.3 C D G`) at the left. | **The MCU**: LKS32MC088C6T8, date code 2203x. |
| ![Master half of the chassis](images/chassis-master-side.jpg) | ![Slave half of the chassis](images/chassis-slave-side.jpg) |
| **Master half.** Board with the battery, charger and power-switch wiring. | **Slave half.** This board has the buzzer fitted (only the slave firmware drives it) and a PCB antenna. |
| ![Master board, component side](images/pcb-master-front.jpg) | ![Slave board, component side](images/pcb-slave-front.jpg) |
| **Master board.** It has the 12 V buck converter (`470` inductor, 220 µF output capacitor) and the coloured power, charge and switch connectors at the bottom right. No buzzer. Silkscreen `104010269`. | **Slave board.** Buzzer, PCB trace antenna (bottom left), no buck inductor. Silkscreen `104010270`. |
| ![Master board, solder side](images/pcb-master-back.jpg) | ![Slave board, solder side](images/pcb-slave-back.jpg) |
| **Master, solder side.** Aluminium heat-spreader bar over the MOSFETs (sticker `TRB710`). Connector labels include `S+ S-` (power switch), `C+ G R2` (charger), `BT G`, and the link `12 R1 T1 G`. | **Slave, solder side.** Sticker `TRB711`. Same link connector (`12 R1 T1 G`), hall connector `TM G C B A 4.3`, light bar `12 R2 G1 B1`. |
| ![IMU close-up](images/imu.jpg) | |
| **The IMU** (master board). 16-pin 3×3 mm LGA marked `16AG` / `3010UT` / `1745`. Not identified: it uses the MPU-6500/ICM-20602 register map at I2C 0x69 with WHO_AM_I 0x2E. It isn't a genuine ICM-20602 (marked `I62`); most likely a Chinese MPU-compatible clone, like the rest of the board's parts. | |

Each half carries a 12 V sealed lead-acid block (two in series = 24 V), with an inline blade fuse and an LED light bar along the edge.

| Item | Finding |
|---|---|
| MCU | **Linko LKS32MC088C6T8**: Cortex-M0, 96 MHz (PLL from the internal 4 MHz RC, no crystal), **32 KB flash**, 8 KB RAM, TQFP48. No integrated gate driver. |
| Debug header | Unpopulated 4-pin **P1** labelled `3.3 C D G` = 3.3 V, SWCLK, SWDIO, GND. **Flash isn't read-protected.** No reset pin. |
| Gate drivers | 3× **CSC4161** half-bridge (HIN/LIN active-high with internal pull-downs; HIN = LIN = 1 turns both off; ~100 ns internal dead time; VCC 10–18 V) |
| MOSFETs | 6× Samwin **SW056R68E7T**: 68 V, ~5.8 mΩ, TO-252 |
| PWM → gates | P1.4/P1.6/P1.8 (CH0P/CH1P/CH2P) → **LIN (low side)**; P1.5/P1.7/P1.9 (CH0N/CH1N/CH2N) → **HIN (high side)**. Phases A/B/C = blue/green/yellow wires. |
| Hall sensors | P2.4 / P2.5 / P2.6 (pins 44–46), polled (no hall peripheral). 6-pin hub connector; the 6th wire appears to feed the light-up wheel LEDs. |
| Bus current | **Single 4 mΩ shunt (R004)** → internal OPA0 (pins 20/21) via 3.2 kΩ + RC filter → gain ≈ 14.9, **≈ 34 ADC counts/A**, ≈ 0 V output at 0 A |
| Phase current | Phases A and B by **low-side MOSFET Rds(on) sensing**: OPA1 (pins 23/24) and OPA3 (pins 39/40) via 1 kΩ + 51 kΩ networks to the phase node, gain ≈ 3.2. **Valid only while that low side conducts.** Temperature-dependent. Phase C is computed. |
| Battery sense | P0.13 (pin 15), divider ≈ 1:21. **Calibrated: V = (counts − 2.17) / 27.13.** |
| Power | The master's **UNI-SEMI U6119SA** HV buck (17–150 V in) makes a **13.4 V** rail (gate drivers and logic) and shares it with the slave over the link. **Power self-hold latch on P3.2**; button sense on P0.0 (analog). |
| Link connector | **`12 R1 T1 G`**: 13.4 V, UART0 RX (P0.15) via 1 kΩ, UART0 TX (P1.0) via 1 kΩ, GND |
| IMU | I²C address 0x69, MPU-6500-style register map, WHO_AM_I = 0x2E (a clone) |
| Motors | 160 mm hub motors, **15 pole pairs** (90 hall edges per wheel revolution), ~15.4 rpm/V (7 mph max at 24 V per the owner's manual) |

The full pin map, with evidence and confidence tags for every claim, is in [`re/FINDINGS.md`](re/FINDINGS.md).

---

## Repository layout

| Path | What |
|---|---|
| [`re/FINDINGS.md`](re/FINDINGS.md) | **The structured write-up:** pin map, clocks, MCPWM, ADC, hall handling, control scheme, UART link protocol, IMU, power and latch, protections, flash layout and the self-programming sequence, master vs slave differences, RAM map, hardware traces, calibrations, owner's-manual cross-check |
| [`NOTES.md`](NOTES.md) | Chronological lab notes: debug access, dumping, flashing, test log, gotchas |
| [`re/scripts/`](re/scripts/) | Ghidra headless scripts: SVD-labelled import, then export of decompiled C, listing and peripheral cross-references |
| [`dumps/`](dumps/) | Stock firmware of both boards (32 KB each), for reference ([details](#stock-firmware-dumps)) |
| [`firmware/`](firmware/) | Our firmware (C, GCC + CMake). The Linko SDK is a git submodule in `firmware/third_party/`. |
| [`tools/`](tools/) | `lksflash.py` (SWD flasher), `lksdiag.py` (live diagnostics), `lksmotor.py` (motor control) |
| [`images/`](images/) | Board and chassis photos |

---

## Key findings

**Stock control scheme** (FINDINGS §2–4):
- **PWM:** centre-aligned, 15.625 kHz (MCPWM TH = 3072), 1.2 µs dead time, P/N outputs swapped (`IO01/IO23 = 0x4040`). Outputs are gated by MCPWM `FAIL.MOE` under the `0xDEAD/0xCAFE` lock.
- **Sampling:** the ADC is triggered by MCPWM TMR2 at counter **−2976**, just after the valley when all low sides conduct. That's the only moment the Rds(on) phase-current sensing is valid. 10 conversions per period.
- **Drive:** sinusoidal **SVPWM, voltage mode**. Vq comes from the balance controller (±1023, 1023 = full linear modulation), plus a crude Id→0 PI. The current loop runs in the ADC ISR at 15.625 kHz.
- **Rotor angle:**
  - Hall code → sector `{–, 2, 6, 1, 4, 3, 5, –}`
  - Sector centres `0x1555, 0x3FFF, 0x6AAA, 0x9555, 0xBFFF, 0xEAAA` (30°, 90° … 330°)
  - **Low speed:** centre + 29°, Vd = 0
  - **High speed:** interpolated from the measured hall period, + 18° / + 40° by direction
  - Forward hall sequence **3 → 1 → 5 → 4 → 6 → 2**

**Stock link protocol** (FINDINGS §6): UART0 at 76 800 baud 8N1. 19-byte frames: `0x55` + 16 payload bytes + **CRC-16/XMODEM** (low byte first). Sent every 5.12 ms in each direction. A lone master shuts down after ~5 s without slave frames, which is why it turns itself off on the bench.

**Stock firmware bugs and gaps:**
- **The hardware over-current trip doesn't work.** CMP1 → MCPWM FAIL1 is configured, but CMP1 is left powered down (`SYS_AFE_REG5 = 0xB06F`, bit 7 clear). Confirmed by reading the register on a running board.
- **No over-temperature protection.** The temperature-sensor ADC slot is sampled but never read.
- Stock under-voltage cut-off: 461 counts = **16.9 V**. 5-minute idle auto-off.

**LKS32 gotchas:**
- **A system reset (SYSRESETREQ, and presumably the watchdog) does *not* reset peripherals or GPIO.** After a reset, the previous firmware's MCPWM was still running with AF3 on the PWM pins. Firmware must reset modules (`SYS_SFT_RST = 0xFFF` then `0`) and clear every GPIO/AF register itself, keeping the P3.2 power latch high. Don't clear `SYS_AFE_REG5` while running from the PLL.
- **The SDK's `Read_Trim()` isn't in source form** (it ships as a Keil library). The stock firmware's equivalent sequence is in FINDINGS §10.
- **Flash can be programmed over SWD with plain register writes** to the FLASH controller (sector erase key `0x7654DCBA`, then word program via ADDR/WDATA). No vendor flash algorithm is needed. **Never set CFG.REGION**: that selects the NVR holding the factory trims.

---

## Our firmware

[`firmware/`](firmware/): bare-metal C, Arm GCC 14, CMake + Ninja. It uses the Linko SDK's register headers plus its GPIO/UART/SYS drivers, with **our own startup code and linker script**: the SDK's GCC startup has broken weak aliases, and its linker script discards libgcc and assumes 64 KB of flash. The image is limited to 31 KB, leaving the two data sectors at `0x7C00+` free.

**Design rules:**
1. **Port the stock firmware's proven methods exactly** (tables, scaling, sampling timing), and only add our own safety layers on top.
2. **Never trust reset values.**
3. **Drive only on an explicit host command**, with a short keepalive timeout. Every limit is enforced in firmware.

| Phase | Scope | Status |
|---|---|---|
| F0 | Toolchain, SWD flasher | ✔ Acceptance-tested: data-sector erase/program, full stock restore (32 KB in ~9 s) |
| F1 | Bring-up: clocks, power latch, peripheral reset, UART console, ADC, halls, live diagnostics over SWD | ✔ Battery, button and hall calibrations done |
| **F2** | **First spin:** stock low-speed drive (sector centre + 29°, Vd = 0, Vq → inverse Park → SVPWM), PWM-synchronised ADC, faults for bus current, under/over-voltage, hall, overspeed and keepalive | ✔ **Smooth in both directions** |
| **F3** | **Closed loop:** stock interpolated angle estimator (low-speed sector mode below ~28 rpm, interpolated above), stock d-axis current PI (Id → 0, Vq limited to the voltage circle), speed PI with feed-forward and anti-windup, signed odometry | ✔ **Holds speed within ±1 rpm** (no load) |
| F4 | Host interface: a VESC-protocol subset over UART, so existing VESC drivers (e.g. OpenMower's `xesc_mini`) can use it | Next |
| F5 | Protections: CMP1 hardware over-current trip (fixing the stock bug), proper bus-current sampling, over-temperature, watchdog | |
| F6 | Two-board operation and integration | |

**F2 results.** Board 1 on a 24 V bench supply (0.5 A limit), motor clamped:

| Vq (of 1023) | Wheel speed | Notes |
|---|---|---|
| ±60 | 5–6 rpm | |
| ±70 | 13–14 rpm | |
| 60 → 100 → 60 ramp | ~5 → ~38 → ~15 rpm | Symmetric in both directions |
| 120 | ~55 rpm | Tripped the 50 rpm overspeed limit, as designed |

- Average bus current stayed below 0.15 A throughout.
- **+Vq = forward hall sequence = clockwise viewed facing the wheel.**
- About 53 Vq of the command is lost to dead time and friction before the wheel turns. Above that, speed is ≈ 0.83 rpm per Vq.

**F3 results.** Board 1, same bench setup (wheel spinning freely, no load):

| Test | Result |
|---|---|
| Hand spin, outputs off | Odometry +/− for clockwise/anticlockwise, ~90 counts per turn. Speed reads correctly from 4 rpm to ±340 rpm flicks and returns to 0 when stopped. Low-speed mode switches off at ~28–30 rpm and back on as the wheel slows. No bad hall readings. |
| Fixed Vq 120 | 53.7 rpm; the speed estimate matches the hall edge count |
| Vq ramp 60 → 200 → 60 | Peak ~115 rpm. Same with and without the Id loop; with it on, Id stays at 0 ± 3 counts |
| Speed steps 20 / 60 / 120 / 60 / 0 / −60 / 0 rpm (kp 2, ki 20, ff 50) | 60 and 120 rpm settle in ~0.6 s and hold within ±1 rpm; −60 overshoots to −72 first. 20 rpm wanders 19–23 (just below the low-speed switch-over). Stopping brakes to 0 in ~0.5 s with a small roll-back (~8 counts). |

**Under load** (wheel braked by hand on the forward steps, reverse unloaded; supply limit raised to 2 A):

| Step | Result |
|---|---|
| 20 rpm | Held 15–21 rpm; Vq rose from ~85 to 133 against the load |
| 60 rpm | Held 57–64 rpm at Vq 168–184, 0.3–0.4 A |
| 120 rpm | Not reached: 74–100 rpm with Vq at the 250 bench cap (`MOTOR_VQ_MAX`), 0.65–1.06 A (peak 1.09 A). Expected: the bench cap limits torque. |
| Back to 60 rpm, load released | No wind-up after 5 s at the cap; overshot to 70.5 rpm on release, settled in ~0.5 s |
| Stops | 0 in ~0.5 s, roll-back 1–3 counts |

- The bench supply read just over 1 A during the 120 rpm step. That agrees with the firmware's bus-current reading to within about 10%, so the calculated scale (≈ 34 counts/A) holds well enough for now. A precise calibration with a steady load is left for F5.
- The loaded run exposed a race in the ADC freshness check: a blocked main loop could take two 1 ms ticks inside one 64 µs PWM period and fault with `ADC`. The fix reuses the last good scan for up to 2 ms and faults only after 3 ms with no fresh conversion.

Speed gains are untuned: they need re-tuning with the wheel under the mower's weight (F6).

---

## Tools

All tools use pyOCD with a generic Cortex-M target and **attach without halting** the running firmware. `lksdiag` and `lksmotor` locate firmware variables through the ELF symbol table.

| Tool | Purpose |
|---|---|
| [`tools/lksflash.py`](tools/lksflash.py) | **SWD flasher** for the LKS32. Commands: `info`, `read`, `erase`, `write`, `verify`, `reset`. Safety rails: <ul><li>forces the PWM master-enable off before halting</li><li>refuses the `0x7C00–0x7FFF` data sectors unless `--allow-data-sectors`</li><li>never selects the NVR</li><li>verifies every erase and write</li><li>`--wait N` retries until the board is powered</li><li>`--file-offset/--length` writes part of a file</li></ul> |
| [`tools/lksdiag.py`](tools/lksdiag.py) | Decodes `g_diag`: every ADC channel (raw, 64-sample average, mV), hall state, signed position, edge, invalid and skip counters. `--watch N` for a live view. |
| [`tools/lksmotor.py`](tools/lksmotor.py) | Motor control: `status`, `watch` (read-only, outputs off: hand-spin check of angle, speed and odometry), `clear`, `drive --vq N --time S`, `ramp --start A --peak B --time S`, `speed --rpm R --time S`, `speed-steps --rpms 20,60,0`. Gains via `--kp/--ki/--ff`; `--no-id-loop` disables the current loop. Sends a keepalive every 50 ms; **always sends IDLE** on exit, Ctrl-C or error. |

---

## Getting started

**You need:**
- an ST-Link V2 (a clone is fine)
- Python 3.10+ with `pip install pyocd`
- the [Arm GNU Toolchain](https://developer.arm.com/downloads/-/arm-gnu-toolchain-downloads) (14.2 used), CMake and Ninja

```sh
git clone --recurse-submodules git@github.com:silvervest/lks32-hoverboard.git
cd lks32-hoverboard
```

**1. Wire up SWD and power the MCU safely.** Connect ST-Link SWCLK → `C`, SWDIO → `D`, GND → `G` on P1. With **no** battery or 24 V connected, feed **3.3 V into the `3.3` pad** (the ST-Link's 3.3 V pin works). The power stage stays inert because the gate drivers are in UVLO without the 13.4 V rail.

**2. Back up the stock firmware first.**
```sh
python tools/lksflash.py info
python tools/lksflash.py read my_board_stock.bin
```

**3. Build and flash.**
```sh
cmake -S firmware -B firmware/build -G Ninja -DCMAKE_BUILD_TYPE=MinSizeRel
cmake --build firmware/build            # arm-none-eabi-gcc from PATH, or set ARM_GCC_ROOT
python tools/lksflash.py write firmware/build/lks32_wheel_master.bin   # or _slave.bin on the slave board
python tools/lksdiag.py --watch 10      # ADC scans ~1000/s, hall state, etc.
```

The build makes one image per board role. **Master:** holds the power latch and checks battery voltage. **Slave:** no latch, no battery sense; it stops if its supply supervisor (P0.13) reports a low supply. The SWD tools default to the master ELF; pass `--elf firmware/build/lks32_wheel_slave.elf` for a slave.

**Restore stock at any time:**
```sh
python tools/lksflash.py write my_board_stock.bin --allow-data-sectors --force
```

**4. Spin the motor (24 V).**
- Disconnect the 3.3 V feed.
- Connect a **current-limited** bench supply (e.g. 24 V, 0.5 A) to the battery input and plug in the hall and phase wires. Clamp the motor.
- Bridge the power-button pins briefly: our firmware then holds the latch.

```sh
python tools/lksmotor.py drive --vq 60 --time 5     # slow, forward
python tools/lksmotor.py drive --vq -60 --time 5    # reverse
```

---

## Reproducing the reverse engineering

1. Dump the flash: `python tools/lksflash.py read board.bin`.
2. Get `LKS32MC08x.svd`; it's in the SDK submodule at `firmware/third_party/lks32mc08x_gcc/tools/svd/`.
3. Run Ghidra headless (tested with 12.0.3):
   ```sh
   analyzeHeadless <proj_dir> lks32 -import board.bin -processor ARM:LE:32:Cortex \
     -loader BinaryLoader -loader-baseAddr 0x0 -scriptPath re/scripts \
     -preScript LksSetup.java firmware/third_party/lks32mc08x_gcc/tools/svd/LKS32MC08x.svd \
     -postScript LksExport.java re/out/board1
   ```
   - `LksSetup` labels all 357 SVD registers and builds the vector table with named handlers.
   - `LksExport` writes `decompiled.c`, `listing.txt`, `periph_xrefs.md` and `functions.tsv`.
4. Follow along with [`re/FINDINGS.md`](re/FINDINGS.md), which cites function addresses (`FUN_xxxx @ 0x…`) throughout. For the pin and alternate-function tables, use the Linko LKS32MC08X datasheet (table 3-2 for the TQFP48 pinout, table 3-8 for the alternate functions).

---

## Safety

- **These boards switch tens of amps.** For any test that drives the motor, use a current-limited supply, clamp the motor, and keep hands clear.
- **Flash and debug from 3.3 V on the SWD header**: the power stage can't switch without the 13.4 V rail.
- **On the stock firmware, PWM keeps running while the debugger halts the core.** `lksflash.py` clears the output enable before halting, but don't halt a board that is driving a motor.
- **The stock firmware's hardware over-current trip is dead** (see above). Don't rely on it.

---

## Stock firmware dumps

[`dumps/`](dumps/) contains the stock firmware read from both boards of one Hovertrax Brights, included for reference and for verifying your own dumps:

| File | Board | SHA-256 |
|---|---|---|
| `lks32_board1_flash_32k.bin` | Master | `B41293E0A0EB6B442208372B03E80D27C26934A230DE3E7E89C6B04077D207F8` |
| `lks32_board2_flash_32k.bin` | Slave | `BEBAB507D54C3E2543BD206D29794DB32C63BBC76C6C2D95E21B0285CBE55A75` |

The `0x7C00`/`0x7E00` data sectors hold that unit's mode flag and IMU calibration. The dumps are the work of their original authors and are **not** covered by this repository's MIT licence.

## What isn't in this repository

Excluded by [`.gitignore`](.gitignore):

| Excluded | How to get it |
|---|---|
| Ghidra output for the stock firmware | Regenerate with `re/scripts/` |
| The Linko LKS32MC08X datasheet | Linko Semiconductor's website |
| The Linko SDK | Referenced as a submodule ([AndyMBD/lks32mc08x_gcc](https://github.com/AndyMBD/lks32mc08x_gcc), pinned at `63773a0`), not vendored. It has no stated licence. |

---

## Disclaimer

Independent project. It's not affiliated with or endorsed by Razor USA, Linko Semiconductor, or any other vendor mentioned, and trademarks belong to their owners. The reverse engineering was done on hardware we own, for interoperability and repair. Modifying motor controllers can damage hardware or cause injury, so you do this at your own risk.

## License

The original work in this repository (firmware, tools, scripts and documentation) is released under the [MIT License](LICENSE).

**Not covered by it:**
- the stock firmware dumps in `dumps/` (copyright of their original authors)
- the Linko SDK submodule (no stated licence)
- any vendor documentation referenced
