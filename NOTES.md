# Razor Hovertrax Brights (kids, 24 V) controller boards — notes

Owner's manual: https://assets.razor.com/m/26b646ce32d20e86/original/Hovertrax-Brights-Manual.pdf. Cross-checked against the firmware in `re/FINDINGS.md` §14.

Working notes (chronological lab log) for reverse-engineering these boards and replacing their firmware. The structured write-up is [`re/FINDINGS.md`](re/FINDINGS.md); the project overview is in the [README](README.md).

## Hardware
- Split design: one board per wheel, master/slave linked by a 4-pin cable (blue connector) silkscreened `12 R1 T1 G`: the master's 13.4 V rail, UART0 RX/TX via 1 kΩ, ground (FINDINGS 6.3).
- Board marking: `TD20073-V1.0`, `PU20220329013`, `104010269`.
- **MCU:** Linko **LKS32MC088C6T8** (Cortex-M0; CPUID `0x410CC200` = Cortex-M0 r0p0).
- **Flash: 32 KB.** Reads mirror every 32 KB, e.g. 0x8000 = 0x0000.
- Phase outputs A/B/C (silkscreen Y/G/B): yellow, green, blue wires. 6× Samwin MOSFETs (SW056R68E7T?). Hall sensors on the 5-wire connector.
- Battery: 24 V 2.3 Ah sealed lead-acid.
- **SWD header P1** (unpopulated, 4 pins, labelled on the underside): `3.3`, `C` (SWCLK), `D` (SWDIO), `G` (GND). No reset pin.

## Power-up behaviour
- 24 V on the input alone doesn't power the MCU; there's a power-button latch.
- Bridging the power-button pins powers the MCU (~14 mA at 24 V). The stock firmware switches itself off about 4 s after release, probably because the other board and its sensors are missing. Holding the bridge keeps it on.

## Debug access (2026-12-13)
- ST-Link V2 (clone, VID 0483 PID 3748) + pyOCD 0.47.0 with the generic `cortex_m` target, `connect_mode=attach`, 1 MHz. Works while the MCU is powered.
- **Flash is not read-protected.** Full dump taken without halting.
  - `dumps/lks32_board1_flash_32k.bin`, SHA256 `B41293E0A0EB6B442208372B03E80D27C26934A230DE3E7E89C6B04077D207F8`
  - Vector table: initial SP `0x200007E8`, reset handler `0x00000149`.
  - Code occupies `0x0000–~0x6640` (~25.6 KB). A small data block at `0x7C00` (31 bytes, starting `01 00 00 00`) is probably config or calibration.
- **Board 2 (slave, powered via the 4-pin link from the master, ~31 mA total for both boards)** also dumped. The first attempts failed on SWD wiring.
  - `dumps/lks32_board2_flash_32k.bin`, SHA256 `BEBAB507D54C3E2543BD206D29794DB32C63BBC76C6C2D95E21B0285CBE55A75`
- **The two boards run different firmware builds** (master vs slave), not one image with a role flag:
  - ~20k of 32k bytes differ.
  - Initial SP: board 1 `0x200007E8`, board 2 `0x200007C8`. Reset and early vectors are the same (`0x149`, `0x157`, `0x159`), so they're built from a shared codebase.
  - Code end: board 1 ~`0x664B`, board 2 ~`0x65B2`.
  - Only board 1 has the `0x7C00` block (`01 00 00 00`). Both have data near the end of flash (up to ~`0x7E3F`), probably calibration or ID.
- **Flash programming works (2026-12-13)** with `tools/lksflash.py` (direct FLASH-controller register sequence over SWD):
  - Erased and reprogrammed sector 0x7C00.
  - Full 32 KB stock restore and verify in ~9 s.
  - Then flashed our bring-up firmware (F1a → F1b → F2).
- **F2 first spin (2026-12-13), board 1, 24 V bench supply (0.5 A limit), motor clamped:**
  - Ported stock low-speed drive: hall → sector centre + 29°, Vd = 0, Vq through inverse Park + SVPWM, 1.2 µs dead time.
  - Vq = ±60 (of 1023) spins **smoothly in both directions** at ~5–6 rpm, average bus current < 0.1 A.
  - **+Vq = stock forward hall sequence 3→1→5→4→6→2 = clockwise viewed facing the wheel.**
  - The first attempt with an invented align/sweep method was wrong. Port the stock methods instead.
- **Board 1 is currently running the custom F2 firmware.** Restore stock with `lksflash.py write dumps/lks32_board1_flash_32k.bin --allow-data-sectors --force`.
- Confirmed on a running board: `SYS_AFE_REG5 = 0xB06F`, so the over-current comparator CMP1 is powered down in the stock firmware.

## Gotchas
- **A system reset doesn't reset peripherals or GPIO.** After a SYSRESETREQ (pyOCD reset), the previous firmware's MCPWM config (running, AF3 on P1.4–P1.9) and stray GPIO outputs survived. Watchdog resets presumably behave the same. Firmware must reset modules (`SYS_SFT_RST = 0xFFF` then `0`) and clear all GPIO/AF registers itself, keeping the P3.2 power latch high. Don't clear `SYS_AFE_REG5` while running from the PLL.
- **Running the board from 3.3 V on the SWD header** (no 24 V, link unplugged) is a safe way to flash and debug. The gate drivers sit in UVLO, so the power stage can't switch. Draws ~10–30 mA.
- pyOCD commander `-c` strings eat backslashes. Use forward slashes in Windows paths, e.g. `savemem 0x0 0x8000 C:/path/to/dump.bin`.
- `read32 <addr> <len>`: len is in bytes and must be a multiple of 4.
