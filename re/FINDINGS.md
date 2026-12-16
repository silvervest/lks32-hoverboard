# Razor Hovertrax (kids, 24 V) controller: stock firmware RE findings

**Target:** LKS32MC088C6T8 (Cortex-M0, 32 KB flash, 8 KB RAM, TQFP48). The MCU has **no integrated gate driver**: the 088C row of the datasheet selection table has an empty gate-driver column. MCPWM therefore drives an external driver.

**Sources:**
- Ghidra output in `re/out/board{1,2}/`.
- Flash dumps in `dumps/`.
- SVD `re/ref/LKS32MC08x.svd`.
- LKS32MC08x SDK (GCC port).
- Official Linko LKS32MC08X datasheet, Chinese, v1.83 (`re/ref/`). The pin table is in §3.1.3 / table 3-2 and the AF table is table 3-8.

**Evidence tags:**
- **[C]** Confirmed: read directly from a register write or read, a literal pool value, or flash content.
- **[I]** Inferred: reasoned from how the code uses something, or from SDK/datasheet conventions.

Function references use `FUN_xxxx @ 0xxxxx`. Unless a section says otherwise it is about **board 1 (master)**. Board 2 addresses differ; see §11.

The analysis also used small throwaway helpers (not kept in the repo) that resolved literal pools, decoded SVD register bitfields and decompressed the initial `.data` image.

---

## 0. Summary

### 0.1 Pin map (TQFP48)

Package pin numbers come from the datasheet. Port function is the configuration written by `FUN_00002000` (GPIO init) on board 1, plus the peripheral setup. Board 2 differences are marked **B2**.

| Pin | Port | Use in stock firmware | Evidence |
|---|---|---|---|
| 1 | P0.0 | **Power-button sense**, analog ADC_CH4. Above ~0.40 V means pressed. | [C] analog config in `FUN_00002000`, ADC DS9=CH4 → `0x20000038`, threshold `>>4 ≥ 0xE5` in `FUN_00001cfc`/`FUN_00001480`. Function [I]. **B2:** not configured. |
| 2 | RSTN | Reset (not on SWD header) | datasheet |
| 3/4 | AVSS/AVDD | 3.3 V supply. The SWD header is labelled 3.3; ADC uses the GAIN_REF=1 setting recommended for 3.3 V. | [I] |
| 5 | P3.2 | **Power self-hold latch output.** High keeps the board on. | [C] `GPIO3_PDO |= 4` in `FUN_00001cfc`, cleared in `FUN_00004228`. Function [I]. **B2:** configured as output, never driven. |
| 6 | P0.3 | Analog ADC_CH7. Sampled into DAT6, never read. | [C] |
| 7 | P0.4 | Not configured. **B2:** digital input with no pull, not read. | [C] |
| 8 | P0.5 | **Charger-connected sense**, analog ADC_CH9. Threshold 461 counts ≈ 0.81 V. | [C] config + `FUN_00001480`. Function [I]. **B2:** not configured. |
| 9 | P0.6 | Input, AF4 = UART1_RX. UART1 is never initialised, so unused. **Board (traced 2026-12-14):** master: through a 1 kΩ resistor to a node shared with pin 10's resistor (a single-wire, half-duplex UART port), destination not traced yet. Slave: to unpopulated pads leading to the wireless-module area. | [C] |
| 10 | P0.7 | Output, AF4 = UART1_TX. Unused. **Board:** master: 1 kΩ to the same node as pin 9. Slave: unpopulated pads to the wireless-module area. | [C] |
| 11 | P2.11 | GPIO output. **B1:** always low. **B2:** indicator LED. | [C] writes; [I] function |
| 12 | P2.12 | Same as P2.11. | [C]/[I] |
| 13 | P0.11 | GPIO output, **LED group** (toggles together with P3.10, P3.11, P2.2, P2.3) | [C] `FUN_000026b8`/`FUN_00002718`; [I] LED |
| 14 | P0.12 | Digital input, no pull. Never read. | [C] |
| 15 | P0.13 | **B1: battery-voltage divider**, ADC_CH17. **B2:** digital input with pull-up; high for >3 ticks raises a fault and stops the motor. | [C] B1 DS3=CH17 → `FUN_00005e80`; B2 `FUN_00005ffc` reads `GPIO0_PDI` bit 13 |
| 16 | P0.14 | **B1:** GPIO output, held low. **B2:** AF7 TIM0_CH1 = **buzzer**, 2 kHz at 50 % duty. | [C] B2 `FUN_00003f90`, `FUN_00003de8`; [I] buzzer |
| 17 | P0.15 | **UART0 RX** (AF4), the master/slave link | [C] |
| 18 | P1.0 | **UART0 TX** (AF4), the master/slave link | [C] |
| 19 | P1.3 | Not configured as an output, but the LED routine writes its PDO bit, so it has no effect. | [C] |
| 20/21 | P3.5 / P3.7 | OPA0 IP / IN, **DC-bus current shunt amplifier** → ADC CH0 | [C] analog config, OPA0 enabled, ADC DS2=CH0; [I] bus current |
| 22 | P2.7 | Digital input, unused | [C] |
| 23/24 | P3.0 / P3.1 | OPA1 IP / IN, **phase-current amplifier for MCPWM CH0's phase** → ADC CH1 | [C] config, DS0=CH1 → Ia; [I] |
| 25 | P2.8 | GPIO output, never written (stays low) | [C] |
| 26 | P3.9 | GPIO output. **B1:** always low. **B2:** indicator LED, driven high after init. | [C] |
| **27** | **P1.4** | **MCPWM CH0P** (AF3) | [C] |
| **28** | **P1.5** | **MCPWM CH0N** (AF3) | [C] |
| **29** | **P1.6** | **MCPWM CH1P** (AF3) | [C] |
| **30** | **P1.7** | **MCPWM CH1N** (AF3) | [C] |
| **31** | **P1.8** | **MCPWM CH2P** (AF3) | [C] |
| **32** | **P1.9** | **MCPWM CH2N** (AF3) | [C] |
| 33 | P1.10 | **I2C SCL**, AF6, open-drain → IMU | [C] |
| 34 | P1.11 | **I2C SDA**, AF6, open-drain → IMU | [C] |
| 35/36 | P3.10 / P3.11 | GPIO outputs, LED group | [C]/[I] |
| 37 | P2.9 | Analog ADC_CH12. Sampled into DAT5, never read. | [C] |
| 38 | P2.10 | Output with AF5 (SPI) selected, but SPI is never used. Purpose unknown. | [C] |
| 39/40 | P3.14 / P3.15 | OPA3 IN / IP, **phase-current amplifier for MCPWM CH1's phase** → ADC CH3 | [C] config, DS1=CH3 → Ib |
| 41 | P2.1 | Analog. **CMP1_IP0, the over-current comparator input** (compared with the DAC at 0.6 V) → MCPWM FAIL1. CMP1 is left powered down; see §2.5. | [C] |
| 42/43 | P2.2 / P2.3 | GPIO outputs, LED group | [C]/[I] |
| **44** | **P2.4** | **Hall input, bit 0** (GPIO input, no internal pull) | [C] `FUN_000032b4` reads `GPIO2_PDI[6:4]` |
| **45** | **P2.5** | **Hall input, bit 1** | [C] |
| **46** | **P2.6** | **Hall input, bit 2** | [C] |
| 47/48 | SWCLK / SWDIO | SWD | datasheet |

### 0.2 Key parameters

| Item | Value | Evidence |
|---|---|---|
| System clock | **96 MHz** from PLL × internal 4 MHz RC. No crystal. | [C] `SYS_CLK_CFG |= 0x1FF`, `SYS_AFE_REG5 = 0xB06F` (PLL on), `FUN_000016a8` |
| PWM | **15.625 kHz, centre-aligned**. MCLK/1, `MCPWM_TH = 3072`, counter runs −3072…+3072. | [C] `FUN_00002848` |
| Dead time | **0x73 = 115 counts = 1.20 µs** on all 6 edges | [C] DTH00..DTH21 |
| PWM→phase | CH0 = phase "A" (current from OPA1), CH1 = "B" (OPA3), CH2 = "C" (computed). Mapping to yellow/green/blue is not known. | [C] SVPWM write order; [I] wire colours |
| P/N swap | `IO01 = IO23 = 0x4040`: CHx_PN_SW=1, polarity normal. Outputs default low when MOE=0. | [C] |
| Output enable | `MCPWM_FAIL.MOE` (bit 6), toggled under `MCPWM_PRT` 0xDEAD/0xCAFE. On: `FUN_00001868`. Off: `FUN_00001840`. | [C] |
| HW fault input | FAIL1 = CMP1 (P2.1 vs DAC 0x333 ≈ 0.60 V), active high. CMP1 analog block is **not powered**. | [C] |
| ADC | 12-bit, ±3.6 V full scale (REF 1.2 V, gain 1/3). 10 conversions per trigger. Triggered by MCPWM TMR2 at counter −2976, once per PWM period. | [C] `FUN_000022c4` |
| ADC list | DAT0=CH1 (Ia), DAT1=CH3 (Ib), DAT2=CH0 (bus I), DAT3=CH17 (Vbat), DAT4=CH9 (charger), DAT5=CH12, DAT6=CH7, DAT7=CH18 (temp), DAT8=CH19 (VSS), DAT9=CH4 (button) | [C] |
| Control ISR | `ADC0_IRQHandler` at **15.625 kHz** (end of sequence); `MCPWM_IRQHandler` (T1, counter=0) also at 15.625 kHz | [C] |
| Balance loop | Main loop, **every 5.12 ms (195 Hz)** | [C] |
| UART0 link | **76 800 baud 8N1**, interrupt-driven, no DMA. TX P1.0, RX P0.15. | [C] `FUN_00003f4c`: DIV=0x4E1 → 96 MHz/1250 |
| Packet | **19 bytes**: `0x55`, 16 payload bytes, **CRC-16/XMODEM** (poly 0x1021, init 0) over bytes 0..16, little-endian in bytes 17..18. Sent every 5.12 ms in each direction. | [C] `FUN_00004228`, `FUN_00004010`, `FUN_000016e0` |
| IMU | I2C 7-bit address **0x69**, ~400 kHz, DMA ch3. MPU-6500-style register map. **WHO_AM_I (0x75) must read 0x2E.** | [C] `FUN_00001c2c`, `FUN_00002310` |
| Flash data | `0x7E00`: IMU calibration, magic `0x5AA5` at `0x7E3C`. `0x7C00`: user mode, magic `0xA55A` at `0x7C3C`. Both written by the firmware. | [C] |

### 0.3 Control scheme

**Commutation is sinusoidal (SVPWM), driven by hall-interpolated angle.** It is voltage-mode, with a crude Id→0 current loop. There is no speed loop and no q-axis current loop. [C]/[I]

- **Hall polling.** Halls are polled in the ADC ISR at 15.625 kHz. No GPIO interrupt and no HALL peripheral are used.
- **Rotor angle.** The 3-bit hall code goes through a table to a 60° sector. A 16-bit angle accumulator advances each ISR by a step computed with the DSP divider from the measured hall period. It is clamped inside the current sector window.
- **Phase offset.** The angle actually applied is the accumulator plus a fixed offset: +18° or +40° depending on direction, or +29° in the low-speed or startup path.
- **Current measurement.** Two phase currents come from low-side shunts (OPA1 and OPA3), sampled when the low sides are on. Then Clarke, then Park, but **only Id** is computed.
- **Id controller.** Error = 0 − Id. Kp = 1/4. The integrator steps by ±1 per sample (sign-only). Output is clamped to ±16384 and gives Vd = out/8.
- **Vq.** Vq is the "throttle": it slews ±3 per ISR toward the balance controller's output (±1023). It is limited so that |(Vd, Vq)| ≤ 1023.
- **Modulation.** Inverse Park (DSP sin/cos), then a standard SVPWM. 1023 ≈ full linear modulation. Each phase gets symmetric thresholds THx0 = −t, THx1 = +t, with t = 1536 ± …
- **Balance controller.** Each board runs its own on its own IMU: Madgwick-style quaternion AHRS → pitch/roll → float PD-type controller. Each board balances its own wheel. The UART link exchanges status, angles and a cross-limited drive term.

### 0.4 Top hardware questions (full list in §13)
1. Which of P1.4/P1.5 (and so on) drives the high-side and which the low-side gate? With PN_SW=1 I infer **CHxN pins (P1.5/7/9) = high side** and **CHxP pins (P1.4/6/8) = low side**. This needs a continuity or scope check.
2. Which motor wire (Y/G/B) each MCPWM channel drives, and which phase the OPA1/OPA3 shunts sit in.
3. Shunt resistor values and the external OPA input resistors, to get the current scale. Also the battery divider ratio on P0.13.
4. The 4-pin link: confirm TX = P1.0, RX = P0.15, plus V+ and GND.
5. Whether the hardware over-current trip (CMP1 → FAIL1) is really dead. I believe `SYS_AFE_REG5` bit 7 = 0 means CMP1 is powered down.

---

## 1. Clocks [C]

`FUN_000016a8 @ 0x16a8` (SystemInit, called from the reset vector via `FUN_00003e18`) does the following:

| Write | Value | Meaning |
|---|---|---|
| `SYS_PROTECT` (0x400000B0) | 0x7A83 | Unlock |
| `SYS_AFE_REG5` | **0xB06F** | Powered: PLL (b15), TMP sensor (b13), DAC (b12), CMP0 (b6), OPA3 (b5), OPA1 (b3), OPA0 (b2), ADC (b0), b1. **Powered down:** CMP1 (b7), OPA2 (b4). XTAL off (b14=0). RCH stays on (b10=0). |
| `SYS_CLK_CFG` | `|= 0x1FF` | CLK_SEL=1 (PLL), CLK_DIV=0xFF (all 8/8 cycles), giving **96 MHz** |
| `SYS_CLK_DIV2` | 0 | UART clock = MCLK |
| `SYS_CLK_FEN` | 0x1FF | All peripheral clocks on |
| `SYS_AFE_REG1` | 9 | GAIN_REF=1 (1.2 V ADC reference), CMP_FT=1 (fast comparator) |

There is no PLL-lock wait in `FUN_000016a8`. The datasheet says the PLL settles in 6 µs. The SDK waits with `SoftDelay(100)` first, and custom firmware should do the same.

Later, `FUN_00002e5c` sets `SYS_AFE_REG0 = 0` (all OPA feedback ratios 200k:10.2k, i.e. "PGA_GAIN_20") and `SYS_AFE_REG1 = 8` (GAIN_REF=1, fast mode off).

`FUN_00001fb8` (hardware init) also sets `FLASH_CFG |= 0x80000` (prefetch on). Its order:
1. MCPWM
2. GPIO
3. ADC
4. DAC (`FUN_00001718`: DAC trims from NVR 0x340/0x330 via `Read_Trim`, `SYS_AFE_DAC = 0x333`)
5. AFE
6. CMP
7. UART0
8. DSP_SC = 2
9. I2C
10. NVIC

**NVIC** (`FUN_00002278`, `FUN_00001c2c`):

| IRQ | Number | Priority | Enabled |
|---|---|---|---|
| MCPWM | 13 | 1 | yes |
| ADC0 | 11 | 1 | yes |
| UART0 | 8 | 3 | yes |
| I2C0 | 6 | 3 | only during a transfer |

All other handlers are infinite loops. There is no SysTick, and no watchdog is configured.

**Derived timing:**
- PWM period = 64 µs.
- Main-loop "tick" flag `0x20000009` every 40 PWM periods = **2.56 ms**.
- Fast flag `0x20000008` every 16 periods = 1.024 ms.

---

## 2. Motor PWM (MCPWM, base 0x40011C00)

### 2.1 Init: `FUN_00002848 @ 0x2848` [C]

| Register | Value | Decoded |
|---|---|---|
| PRT | 0xDEAD … 0xCAFE | Unlock, then relock |
| TCLK | 0x500C | CLK_DIV=0 (96 MHz); CLK_EN; BASE_CNT_EN; IO_FLT_CLKDIV=0; CMP_FLT_CLKDIV=5 |
| TH | **0x0C00 = 3072** | Centre-aligned: counter −TH…+TH. f = 96 MHz/(2·3072) = **15 625 Hz** |
| TMR2 | 0xF460 = **−2976** | ADC trigger 2 (96 counts = 1 µs after the period start, near the counter valley) |
| IO01, IO23 | **0x4040** | CH0..CH3: PN_SW=1 (P and N outputs swapped), PP=NP=0 (non-inverted), SCTRL=0, WM=0 (complementary) |
| FAIL | 0x0022 | FAIL1_SEL=1 (from CMP1), FAIL1_POL=0 (active high), FAIL1_EN=1, FAIL0 off, MOE=0, all default levels 0, HALT_PRT=0 (PWM keeps running when halted by the debugger!) |
| SDCFG | 0x10 | Shadow registers load at the T0 event (period start) |
| DTH00..DTH21 | **0x73 = 115** | 1.198 µs dead time on every edge |
| EIF | 0xFFFF | Clear error flags (EIE is never written, so the fault IRQ is disabled) |
| IE | 0x0002 | T1 interrupt (counter = 0), once per period |
| UPDATE | 0xFFFF then 0 | Force-load shadows |

### 2.2 Duty and phase assignment [C] / [I]

`FUN_000030e8 @ 0x30e8` is SVPWM:
- Inputs: Vα (`0x20000058`) and Vβ (`0x2000005a`), with Vα scaled ×0xDDB3/32768 = √3.
- It computes the sector code from the signs of three X/Y/Z values and jumps through `__ARM_common_switch8` (`FUN_00004554`).
- It computes three thresholds around 0x600 (=1536 = 50 %), clamps them at ≥0, and writes:
  - `TH00 = −ta, TH01 = +ta`
  - `TH10 = −tb, TH11 = +tb`
  - `TH20 = −tc, TH21 = +tc`

So **CH0 = phase A, CH1 = B, CH2 = C** in the controller's frame. Phase A current is ADC DAT0 (OPA1) and phase B is DAT1 (OPA3) (§5). The "active" window of each channel is centred on counter = 0, with duty ≈ t/3072.

`0x20000048` ("current sample valid") is set only if ta < 0xAB0 (2736) and tb < 2736. That leaves ≥336 counts (3.5 µs) of the complementary state around the −2976 sample point. **[I]** This means the low sides of A and B are on at the sample point: classic low-side shunt sampling. So the internal "P" waveform (active around counter 0) is the high-side command.

Because PN_SW=1 routes the P waveform to the **CHxN pin**, I infer:
- **P1.5/P1.7/P1.9 (CHxN pins) → high-side gate inputs**
- **P1.4/P1.6/P1.8 (CHxP pins) → low-side gate inputs**

This depends on the gate driver's input polarity; **verify on hardware** (§13).

When MOE=0 (and on a FAIL event) all six pins go to their default level 0. For a non-inverting driver that means all FETs off. [C]

### 2.3 Enable and disable [C]
- `FUN_00001868 @ 0x1868` (enable):
  1. PRT=0xDEAD
  2. IO01=IO23=0x4040
  3. FAIL |= 0x40 (MOE=1)
  4. PRT=0xCAFE
- `FUN_00001840 @ 0x1840` (disable):
  1. PRT=0xDEAD
  2. FAIL &= ~0x40
  3. PRT=0xCAFE

  It is called from about 8 places, including every fault.
- Startup offset measurement in `FUN_00001cfc`:
  1. Set TH00..TH21 = 0 (zero-width active window).
  2. Enable MOE.
  3. Wait 3 periods, then average 16 ADC samples of Ia and Ib to get the current offsets `0x20000050`/`0x20000052`.
  4. Disable MOE.

  This only happens if the wheel is stopped (hall period counter ≥ 0x1E4). If |offset| > 200, error code 1 or 2 goes into `0x200000dc`.

### 2.4 MCPWM ISR: `MCPWM_IRQHandler @ 0x2778` [C]
Runs at 15.625 kHz (T1). It does the following:
- Decrements the UART RX/TX inter-byte timeouts (`0x200000eb`, `0x200000ec`).
- Generates the 1.024 ms flag (`0x20000008`) and the 2.56 ms tick (`0x20000009`).
- Before init completes (`0x20000004 == 0`), calls `FUN_00004228` (link TX) every 5.12 ms.
- **Polls `EIF.FAIL1_IF`**: if set, clears it, sets `0x2000000a = 1` (over-current fault) and calls `FUN_00001840`.
- Clears IF T0/T1.

### 2.4a Power stage hardware [C] (from the board)

![Power stage](../images/power-stage-swd-header.jpg)

*Top edge: the six MOSFETs, then the R004 bus shunt beside the bulk capacitor. The phase pads are labelled C/B/A, with the wire-colour silkscreen `Y G B` above them. The CSC4161 drivers sit below the pads, the MCU is on the right, and SWD header P1 is at the left.*
- **MOSFETs:** 6× **Samwin SW056R68E7T**, mounted as mirrored pairs (high + low side per phase). N-channel, TO-252, **68 V**, ~5.8 mΩ at VGS = 10 V, ~100 A, Qg ≈ 102 nC ([datasheet](https://static.chipdip.ru/lib/474/DOC043474361.pdf)). Ample for 7S (29.4 V max) and 10–15 A phase current.
- **Gate drivers:** 3× **CSC4161** (Wuxi Jingyuan / hxkchips) half-bridge drivers, one per phase, SOP-8 ([datasheet](https://www.hxkchips.com/static/upload/file/20220309/1646832760150284.pdf)).
  - **Pinout:** 1 VCC, **2 HIN**, **3 LIN**, 4 GND, 5 LO, 6 VS, 7 HO, 8 VB.
  - **Supply:** VCC 10–18 V (13.4 V rail). UVLO 8.4 V rising / 7.7 V falling. Bootstrap high side, VS up to 200 V.
  - **Inputs:** **active-high**, 3.3/5 V compatible (VIH 2.5 V), with an internal pull-down (~85 µA at 5 V). Low or floating = MOSFET off.
  - **Interlock:** HIN = LIN = high → HO = LO = low (no shoot-through). Built-in dead time ~100 ns. Output drive 1.0 A source / 1.5 A sink.
- **Gate mapping:**
  - **All six confirmed by continuity (2026-12-13)** [C]:

    | MCU pin | Port | MCPWM | Driver | Driver pin | Drives |
    |---|---|---|---|---|---|
    | 27 | P1.4 | CH0P | A | 3 (LIN) | Phase A low side |
    | 28 | P1.5 | CH0N | A | 2 (HIN) | Phase A high side |
    | 29 | P1.6 | CH1P | B | 3 (LIN) | Phase B low side |
    | 30 | P1.7 | CH1N | B | 2 (HIN) | Phase B high side |
    | 31 | P1.8 | CH2P | C | 3 (LIN) | Phase C low side |
    | 32 | P1.9 | CH2N | C | 2 (HIN) | Phase C high side |

  - **CHxP = low side, CHxN = high side.** With the stock `IO01/IO23 = 0x4040` (PN_SW = 1), the internal "P" waveform (active around counter 0) goes to the CHxN pin, i.e. the high side. That's consistent with low-side shunt sampling near the counter valley (§2.2).
- **Phase wires:** **A = blue, B = green, C = yellow** [C, confirmed on the board].
- **Shunt:** a **single R004 = 4 mΩ** [C]. So it must be the **DC-bus shunt** (OPA0, pins 20/21 → ADC CH0).
  - **Phase-current amps sense the low-side MOSFET drop (Rds(on) sensing)** [C, traced]:
    - OPA1: pin 23 (P3.0, IP) → 1 kΩ + cap + 51 kΩ → **phase A node**; pin 24 (P3.1, IN) → same network → **GND**.
    - OPA3: pin 40 (P3.15, IP) → **phase B node**; pin 39 (P3.14, IN) → **GND**, same networks.
    - No network on phase C; I_C = −(I_A + I_B).
  - **Phase scale** [I, computed]:
    - Gain = 200k/(10.2k + 52k) ≈ **3.2**. The 51 kΩ resistors limit pin current when the phase node is at battery voltage (≈0.5 mA at 29 V).
    - × Rds(on) ≈ 5.8 mΩ (25 °C) gives ≈ 18.6 mV/A ≈ **10.6 counts/A**. That rises **~1.5–1.8× when hot**, so it's coarse.
    - **Valid only while that phase's low side conducts**, which is why the stock firmware samples at the counter valley and gates on duty (§2.2).
    - Motoring current makes the phase node negative, hence the stock firmware's sign inversion.
  - **Use:** the bus shunt for limiting and protection; the phase amps only for the optional Id correction.
  - **Bus-current amp traced** [C]:
    - Shunt FET side → **3.2 kΩ** → pin 20 (P3.5, OPA0 IP).
    - Shunt ground side → **3.2 kΩ** → pin 21 (P3.7, OPA0 IN).
    - Filter caps on both legs (differential RC).
    - Positive output for motoring current.
  - **Scale** [I, computed]:
    - Gain = 200k/(10.2k + 3.2k) ≈ **14.9**
    - So 4 mΩ × 14.9 ≈ **59.7 mV/A ≈ 34 ADC counts/A** (1.758 mV/count at the stock ADC gain).
    - Zero-current output ≈ 1.9 V, so headroom is roughly +20 A.
  - **Stock limits in amps:** bus limit offset + 482 counts ≈ **14 A**; derated floor offset + 100 ≈ **2.9 A**. The idle threshold of 66 counts ≈ 1.9 A.
  - **Confirm the scale on the bench in F2** (bench supply current vs CH0 counts).
- **Pin 15 (P0.13, battery sense):** a small capacitor to ground, plus a trace to a resistor divider in the regulator/charger section [C]. The resistors are tiny, unmarked and don't measure reliably in-circuit. **Calibrate the scale against a multimeter at two supply voltages in F1.**
  - **Board 2 (slave) is different (traced 2026-12-14) [C]:** there is **no battery divider**. Pin 15 → 10 kΩ → a few capacitors → **pin 2** of a 3-pin **SOT-523** marked `662K` or `682K` (part not identified).
    - SOT-523 pin 1 → GND. Pin 3 → the 5 V output (pin 1) of a **78S05 linear regulator in SOT-89** (marked `78S05M`). The 78S05's input (pin 3) comes from the `12` pin of the master/slave link header. So the slave has its own 5 V rail, made from the master's 12-ish V feed.
    - Pinout GND / out / VDD is the standard 3-pin **voltage supervisor** pinout (809/810 family) [I]. The slave firmware faults when P0.13 reads high, which fits an **active-high "supply low" output (810-style) watching the slave's 5 V rail** [I]. In practice: the slave stops driving if its 12 V feed from the master sags. Not confirmed; see the meter check in §12.
    - **The slave cannot measure battery voltage.**
  - **Board 2 pin 5 (P3.2) is not connected** [C, traced 2026-12-14]. The slave has no self-latch; it is on whenever the master feeds the link's `12` pin.
- **Pin 41 (P2.1, OC comparator):** a small capacitor to ground [C]. The source (presumably an RC from the bus shunt) isn't traced yet.

### 2.5 Over-current comparator [C], with a probable firmware bug [I]
`FUN_00001444` sets:
- `SYS_AFE_REG3 |= 0x20`: CMP1_SELN = DAC; CMP1_SELP left at 0 = **IP0 = P2.1**.
- `CMP_TCLK = 8`: filter clock enabled, /1.
- `CMP_CFG = 0x20`: CMP1_IN_EN.

DAC: 3.0 V range (DAC_GAIN=0), code 0x333 = 819, so **0.60 V**. So the intended hardware trip is **P2.1 > 0.6 V → FAIL1 → MOE cleared by hardware**.

However, `SYS_AFE_REG5 = 0xB06F` leaves **CMP1PDN (bit 7) = 0, meaning CMP1 powered down**, while CMP0 (unused) is powered. It is the only write to AFE_REG5. Unless the hardware ignores that bit, **the hardware over-current trip is probably inactive**. Custom firmware should set AFE_REG5 bit 7. Confirm by reading `0x40000034` on a running board.

---

## 3. Hall sensors

### 3.1 Pins [C]
P2.4 (bit 0), P2.5 (bit 1), P2.6 (bit 2), pins 44/45/46. They are configured as GPIO inputs **without internal pull-ups**. The datasheet says these pins have software-switchable 10k pull-ups, but `PUE` is not set. So pull-ups are presumably external on the board [I].

They are read as `(GPIO2_PDI >> 4) & 7` in `FUN_000032b4 @ 0x35fe`, **polled every ADC ISR (64 µs)**. The HALL peripheral and GPIO/EXTI interrupts are not used.

### 3.2 Hall code → sector [C]
The table at RAM `0x2000006e` comes from the compressed `.data` image; both boards are identical:

| Hall code (P2.6 P2.5 P2.4) | 0 | 1 | 2 | 3 | 4 | 5 | 6 | 7 |
|---|---|---|---|---|---|---|---|---|
| Sector | invalid | 2 | 6 | 1 | 4 | 3 | 5 | invalid |
| Sector span (before offset) | – | 60–120° | 300–360° | 0–60° | 180–240° | 120–180° | 240–300° | – |

Forward electrical sequence of hall codes: **3 → 1 → 5 → 4 → 6 → 2**.

**Direction** (`0x2000007c`): Δsector = new − old. Δ = +1 or −5 gives direction 1; Δ = −1 or +5 gives direction 0.

**Hall fault:** code 0 or 7 for 20 consecutive ISRs (1.28 ms) while running sets `0x2000008c = 1` and calls `FUN_00001840` [C].

### 3.3 Angle interpolation [C] / [I]
- `0x20000096` counts ISRs since the last edge, saturating at 0xAFC (2812 ≈ 180 ms means stopped).
- On each edge, the period is stored in a 6-entry ring. `0x2000007a` = sum of the last 6 intervals = one electrical period in 64 µs units (minimum 0x1F).
- Step = DSP divide of ~65536 by that period (`FUN_00001464`, DSP DID/DIS/QUO) → `0x2000009e`.
- The accumulator `0x2000009c` (u16, 65536 = 360°) advances or retreats by the step and is clamped to the sector window.
- Flash tables at **0x63EC** (direction 1) and **0x6434** (direction 0) give, per sector, six u16 angles: centre, entry edge, min, max, exit edge, and so on. For example, sector 1 = {30°, 0°, 332°, 28°, 60°, 88°}.
- The angle used for modulation is `0x2000008e = accumulator + 0x0CCC (18°)` for direction 0 or `+0x1C71 (40°)` for direction 1. In the low-speed/startup path it is `table centre + 0x149E (29°)`.
- The low-speed flag `0x20000076` toggles with hysteresis on `0x20000096` (0x119 / 0x271). While it is set, the Id loop is bypassed and Vd = 0.

---

## 4. Commutation and control

### 4.1 15.625 kHz ISR: `ADC0_IRQHandler @ 0x1220` [C]
1. Copy DAT0..DAT9 into variables and 4-deep ring buffers. Clear ADC IF.
2. Ia = `0x20000050` − DAT0>>4 → `0x2000004a`. Ib = `0x20000052` − DAT1>>4 → `0x2000004c`. The sign is inverted.
3. `FUN_000032b4`: hall read and angle (§3).
4. If running (`0x20000004`):
   - Slew Vq (`0x2000005c`) toward the target `0x20000060` by ±3 per ISR (only while |target| > |Vq|; otherwise it jumps).
   - If low-speed flag == 0 and `0x2000017a` (motor enabled) and |raw Ia|,|raw Ib| < 2000 and sample-valid: run Clarke (`FUN_00002c30`), Park-d (`FUN_00002ce8`), and the Id PI (`FUN_00002e6c`).
   - Otherwise reset the PI (`FUN_000022a8`).
   - Then inverse Park (`FUN_00002c6c`, DSP sin/cos via `FUN_00004c88`) and SVPWM (`FUN_000030e8`).

### 4.2 Math [C]
- **Clarke:** Iα = Ia. Iβ = (Ia + 2·Ib)·0x49E7>>15, i.e. (Ia+2Ib)/√3.
- **Park-d:** Id = (Iα·cos + Iβ·sin)>>15. Iq is never computed.
- **Id PI** (`FUN_00002e6c`):
  - e = −Id
  - P = e>>2
  - I += sign(e)
  - u = P + I, clamped to ±0x4000 (I is clamped too)
  - Vd = u>>3
  - Vq is then clamped to ±√(0xFF801 − Vd²), where √0xFF801 = 1023. The square root comes from the DSP (`FUN_00003e08`).
- **Inverse Park:** Vα = (Vd·cos − Vq·sin)>>15 → `0x20000058`. Vβ = (Vd·sin + Vq·cos)>>15 → `0x2000005a`. sin/cos come from DSP_THETA/DSP_SIN/DSP_COS.
- The **duty command is Vq ∈ [−1023, 1023]**, which is the balance controller output `0x20000060`.

### 4.3 Bus-current limiter: `FUN_00002f74` (main loop, every 4th ADC ISR ≈ 3.9 kHz) [C]
- Filtered Ibus (`0x200000d8`) = avg(CH0) − offset (`0x200000d6`, measured at startup).
- If avg(CH0) > `0x200000d4` (limit) **or** Vbat < 529 counts, set `0x200000db` and shrink |Vq| by 1..5 per call, proportional to the excess.
- The limit starts at offset + 0x1E2 (482 counts). `FUN_00003cac` derates it (§9).

### 4.4 Balance (5.12 ms) [C] / [I]
Main loop `FUN_00005bdc`:
- **Even ticks:**
  1. `FUN_00005cdc`: IMU burst read.
  2. `FUN_000054b0`: quaternion AHRS. Gyro scale 0x3A8BA058 = 1.0642e-3 rad/s/LSB (±2000 dps), fast inverse square root 0x5F3759DF, then asin/atan2. Pitch and roll go to `0x2000016c`/`0x2000016e` in centidegrees.
  3. `FUN_00004cb8`: float controller. Output is clamped to ±1023 (0x447FC000) and written as `0x20000060 = −0x2000019a`.
  4. `FUN_00005b08`: protections.
- **Odd ticks:**
  1. `FUN_00005e80`: battery.
  2. Every 50: `FUN_00002474` (LEDs, 128 ms).
  3. Every 2nd: `FUN_00001480` (button and charger) and `FUN_00003cac` (derating).
  4. `FUN_00004228`: link TX.
- A mode flag `0x200001a6`, persisted at 0x7C00, scales the gain or speed by 0.6 (0x3F19999A) when set [I] ("beginner mode").

---

## 5. ADC [C]

`FUN_000022c4 @ 0x22c4`:
- CFG=0: left-aligned, 16-bit signed result; the code uses `>>4`.
- TRIG=4: MCPWM TMR2 trigger, single segment.
- CHNT0=10 conversions.
- GAIN0=GAIN1=0 (gain 1/3 with GAIN_REF=1, so **±3.6 V full scale, 1.758 mV per 12-bit count**).
- IE = segment-1-finished.

| DATn | Channel | Pin | RAM | Use |
|---|---|---|---|---|
| 0 | CH1 = OPA1 out | P3.0/P3.1 | `0x2000000c` → Ia | Phase-A current, low-side shunt [I] |
| 1 | CH3 = OPA3 out | P3.15/P3.14 | `0x2000000e` → Ib | Phase-B current |
| 2 | CH0 = OPA0 out | P3.5/P3.7 | ring `0x20000010` | DC bus current (offset-corrected, `0x200000d8`) |
| 3 | CH17 | P0.13 | ring `0x20000018` | **Battery voltage** (`0x200000ae`); B2: unused |
| 4 | CH9 | P0.5 | ring `0x20000030` | **Charger detect** (≥461 counts for 50 × 10.24 ms) |
| 5 | CH12 | P2.9 | ring `0x20000020` | Not used |
| 6 | CH7 | P0.3 | – | Not read |
| 7 | CH18 (temperature sensor) | internal | – | Not read (no over-temperature check) |
| 8 | CH19 (VSS) | internal | – | Not read |
| 9 | CH4 | P0.0 | ring `0x20000038` | **Power button** |

The OPAs use internal gain 200k/(10.2k + R0_external). R0 is not known, so the amp scale is not known. The output common mode is ~1.9 V, and the offset is subtracted in software.

**Battery thresholds** (12-bit counts of the 4-sample average; `FUN_00005e80`, `FUN_00002f74`):

| Counts | Pin voltage | Meaning | Est. battery voltage* |
|---|---|---|---|
| 461 (0x1CD) | 0.81 V | **Under-voltage cut-off**: 4 consecutive 5.12 ms ticks set `0x200000aa` and call `FUN_00001840` | ~17.9 V |
| 529 (0x211) | 0.93 V | Current-limit fold-back flag `0x200000dd` | ~20.6 V |
| 582 | 1.02 V | Battery level 0 below this. Low-battery warning after 15 s. | ~22.6 V |
| 623 / 650 | 1.10 / 1.14 V | Level 1 / 2 / 3 boundaries (699 − 117/76/49) | ~24.2 / 25.3 V |
| 741 (0x2E5) | 1.30 V | While charging: "full" (level 3) | ~28.8 V |

\*Original estimate assumed a ~1:22 divider. **Calibrated 2026-12-13** on board 1 (F1b firmware, same ADC setup as stock, no trims; bench supply at the battery input, 10×64-sample averages):

| Supply | VBAT counts |
|---|---|
| 19.97 V | 544.01 |
| 23.97 V | 652.30 |
| 27.96 V | 760.77 |

- **Fit: V = (counts − 2.17) / 27.13** (36.86 mV/count, residuals ≤ 0.15 counts). Divider ≈ 1:21.
- **Stock thresholds in real volts:** UV cut-off 461 → **16.9 V**; fold-back 529 → 19.4 V; level bars 582 / 623 / 650 → 21.4 / 22.9 / 23.9 V; charge-full 741 → 27.2 V.
- **7S equivalents:** 29.4 V ≈ 800, 25.9 V ≈ 705, 22.4 V (3.2 V/cell) ≈ 610, 21.0 V ≈ 572 counts.
- ADC zero offset (VSS channel, no trims) ≈ 18 counts. The bus-current amp output idles at ≈ 18 counts (≈ 0 V), so it measures motoring current only.

Button threshold: 229 counts ≈ 0.40 V on P0.0. **Measured on board 1 at ~24 V (F1b):** released ≈ 3.6 counts (6 mV), bridged ≈ 399 counts (700 mV), with brief contact bounce. Whether the pressed level scales with battery voltage is untested.

---

## 6. UART0 master/slave link [C]

### 6.1 Hardware
- Pins: TX **P1.0 (pin 18)**, RX **P0.15 (pin 17)**.
- `FUN_00003f4c`:
  - CTRL=0: 8 data bits, 1 stop bit, no parity, LSB first.
  - DIVH:DIVL = 0x04E1, giving **76 800 baud**.
  - IE=6: RX-done and TX-buffer-empty interrupts.
  - INV=0.
- No DMA. TX uses a 30-byte ring buffer (`FUN_00003f68`), drained by the TX-empty interrupt.
- RX framing (`UART0_IRQHandler @ 0x3e20`):
  - Waits for `0x55`, then collects up to 19 bytes.
  - An inter-byte timeout of 16 MCPWM ticks (~1 ms) resets the frame.
  - On 19 bytes the frame is copied and parsed, in the ISR before init and via main-loop flag `0x200000ea` afterwards.

### 6.2 Frame (both directions, 19 bytes, every 5.12 ms)

| Byte | Content |
|---|---|
| 0 | 0x55 |
| 1–2 | int16 LE field A |
| 3–4 | int16 LE field B |
| 5–6 | int16 LE field C |
| 7 | flag byte 1 |
| 8 | flag byte 2 |
| 9 | flag byte 3 |
| 10 | flag byte 4 or a raw byte |
| 11–16 | 0 |
| 17–18 | CRC-16/XMODEM (poly 0x1021, init 0x0000, no reflection, no xor-out) over bytes 0..16, **low byte first**. Check value "123456789" → 0x31C3. Implementation in `FUN_000016e0`. |

**Master → slave** (`FUN_00004228`):

| Field | Source |
|---|---|
| A | `0x20000172`: drive term ±1023 [I] |
| B | `0x2000016c`: pitch in centidegrees [I] |
| C | `0x20000174`: speed term ×100 [I] |
| b7 bits 0..7 | motor-enabled `17a`, ready `1b3`, direction `7c`, low-current `ac`, cal-done `17e`, `180`, free-spin fault `10c`, tilt fault `182` |
| b8 bits | 0: startup error code ≠ 0 `dc`; 1: OC `0a`; 2: IMU fail `12c`; 3: hall fault `8c`; 4: UV `aa`; 5: `178`; 7: `e6` |
| b9 bits | 0: **shutdown request** `f9`; 1: calibration mode `05`; 2: slave-enable `07`; 3: low-battery `ab`; 4: fold-back `dd`; 6:5: battery level 0..3 `1b0` |
| b10 | bit 0: charging `1af`; bits 2:1: mode `1a6 & 3` |

**Slave → master** (board 2 `FUN_0000441c`): same layout.
- A, B and C come from board 2 RAM `0x20000156` / `0x20000150` / `0x20000158`.
- b9: bit 0 = slave fault or shutdown request, bits 1/2 = `0x20000188`/`0x20000189`, bit 4 = one-shot event.
- b10: slave byte `0x200000b4`.

**Master's parse** (`FUN_00004010`):
- A is negated → `0x20000170`.
- B ×0.01 (double) and negated → float `0x200000f4`.
- C is negated → `0x20000176`.
- Flag bits are unpacked into individual bytes.
- b9 bit 0 set in 5 consecutive frames → `0x200000f9` (shutdown).
- Each valid frame clears the link-timeout counter `0x20000102`.

The negations suggest the boards are mounted mirror-image [I]. The master limits its own drive term against the slave's: if both have the same sign it takes the smaller magnitude, otherwise 0 (`FUN_00004cb8`) [I].

### 6.3 Link wiring: **confirmed by continuity (2026-12-13)**
The connector is silkscreened **`12 R1 T1 G`**:

| Link pin | Connection | Tag |
|---|---|---|
| `R1` | 1 kΩ series resistor → MCU pin 17 (P0.15, UART0 RX) | [C] |
| `T1` | 1 kΩ series resistor → MCU pin 18 (P1.0, UART0 TX) | [C] |
| `G` | Ground | [C] |
| `12` | **~13.4 V rail from a regulator on the master** that seems tied to the charger input. Both boards have an **unpopulated** buck footprint (big input cap, SOT-23, inductor pad) on this net, so the master's other regulator supplies it. Presumably feeds both boards' gate drivers and 3.3 V regulators. The master's regulator is a **UNI-SEMI U6119SA**: an HV buck with an integrated switch, **VIN 17–150 V** (SA switch rated 100 V), with OVP/UVP/OCP/OTP. A 7S pack (21–29.4 V) is well within range. [Datasheet](https://atta.szlcsc.com/upload/public/pdf/source/20190626/C400124_0A930ADB6196B532D3A0CA05B9C5043B.pdf). | [C] voltage (measured), part (marking); [I] loads |

The cable must cross TX/RX between boards.

---

## 7. I2C IMU [C]

| Item | Value |
|---|---|
| Pins | P1.10 SCL, P1.11 SDA (AF6, open-drain) |
| Clock | `SYS_CLK_DIV0 = 13` → 96 MHz/(14·17) ≈ **403 kHz** |
| Master mode | `I2C0_CFG = 0xDA`: IE, TC_IE, STOP_IE, master |
| Address | **`I2C0_ADDR = 0x69`** (7-bit; MPU-style AD0=1) |
| Transfers | DMA channel 3 (`FUN_00001744`: write register pointer, then burst read of up to 16 bytes; `FUN_00001b8c`: write). Completion via `I2C0_IRQHandler`. |

**Init** (`FUN_00002310`):
- Read `0x75` (WHO_AM_I) up to 8 times; it must equal **0x2E**.
- Then write and verify, from the flash table at 0x647C:
  - `0x6B=0x01` (clock = PLL gyro X)
  - `0x19=0x00`
  - `0x1A=0x00`
  - `0x1B=0x1C` (gyro ±2000 dps)
  - `0x1C=0x10` (accel ±8 g → 4096 LSB/g)
  - `0x1D=0x03` (ACCEL_CONFIG2: exists on MPU-6500/ICM-206xx, not on the MPU-6050)
- Earlier, `FUN_00001cfc` writes `0x6B=0x80` (reset) and then `0x01`.

**Runtime** (`FUN_00005cdc`):
- Read `0x1B` and expect `0x1C` (a health check). Otherwise re-init up to 10 times, then raise fault `0x2000012c`.
- Burst read 14 bytes from `0x3B`: AX, AY, AZ, TEMP, GX, GY, GZ, big-endian.
- Subtract the calibration offsets.

**Identification [I]:** the register map is MPU-6500-compatible, but WHO_AM_I = 0x2E matches no InvenSense part I know (MPU-6050=0x68, 6500=0x70, ICM-20602=0x12). It is probably a Chinese clone.

![IMU](../images/imu.jpg)

The chip is a 16-pin 3×3 mm LGA. Markings [C]:
- **Master** (photo): `16AG` / `3010UT` / `1745`. The last line is probably a date code (2017 week 45).
- **Slave**: worn, roughly `16AG` / `36FCU1` / `1818`. Same top line; the other two look like lot and date.

`16AG` is presumably the part code (the first character could also be `I`). Not identified. Searches so far (2026-12-14), English and Chinese, including LCSC and Chinese distributors:
- Nothing ties `16AG` or WHO_AM_I 0x2E to a part.
- Genuine ICM-20602 is sold as top mark `I62` / `162` (LGA-16), so this is not a genuine ICM-20602.
- Silan SC7I22 (a common Chinese 6-axis part) is LGA-14 2.5×3 mm marked `7I22`, so it isn't that either.
- Most likely a Chinese MPU-compatible part or clone [I]. Every other part on the board is a Chinese part (Linko MCU, Samwin MOSFETs, CSC4161 drivers, U6119SA buck, 78S05), so a genuine TDK part would be out of place. The InvenSense-style three-line marking (part / lot / YYWW) is easily copied.

**Not an LSM6DS33** (same 16-pin 3×3 package, suggested elsewhere): that part answers at 0x6A/0x6B, keeps WHO_AM_I in register 0x0F (value 0x69), and has no registers at 0x6B, 0x1B, 0x75 or MPU-style data at 0x3B, so it would fail the stock init. The chip must use the MPU-6500 register map; the real MPU-6500 is a 24-pin package, so this is most likely an MPU-compatible clone with its own ID [I]. **Best match: an ICM-20602 clone** (or ICM-20608) [I]: both are 16-pin 3×3 mm LGA with the MPU-6500-style map, AD0-selectable 0x68/0x69 and ACCEL_CONFIG2 at 0x1D. The genuine parts read WHO_AM_I 0x12 (ICM-20602) and 0xAF (ICM-20608), not 0x2E. Not verified against a datasheet pinout. Not needed for the mower: the wheel firmware doesn't use the IMU.

---

## 8. Power latch, button, LEDs, buzzer, charger

### 8.1 Power-on [C] / [I]
`FUN_00001cfc` runs once at boot:
1. Drives P0.14, P2.11, P2.12 and P3.9 low.
2. Loops 200 × 2.56 ms (512 ms). If the button reads pressed (P0.0 ≥ 0.40 V) for >3 consecutive ticks, it sets **P3.2 = 1 (self-hold)**.
3. Resets and initialises the IMU, loads calibration (`FUN_00002a64`, `FUN_00002b10`), and measures the current offsets.
4. If the button is still held, it waits up to 0x500 ticks (3.3 s), or 0x1400 ticks (13 s) if valid IMU calibration already exists. Holding through that sets `0x20000005 = 1`: **IMU calibration mode**. In this mode the main loop runs `FUN_000028bc` (average 200 samples; save to 0x7E00 if level).

### 8.2 Shutdown paths
All of these end in `0x200000f9 = 1`, then PWM off, then after 38 TX cycles (~195 ms) **P3.2 cleared** in `FUN_00004228`.

| Trigger | Timing |
|---|---|
| **Link timeout**: no valid frame from the slave | 1000 × 5.12 ms = **~5.1 s**. Explains the ~4 s auto-off on a lone master; the button bridge keeps power on only while held. [C] |
| Long press of the button | >60 × 10.24 ms ≈ 0.6 s on the second press stage (`FUN_00001480`) [I] |
| Charger unplugged after being detected | `FUN_00001480` |
| Tilt fault | §9 |
| Free-spin fault | §9 |
| Slave reports fault or shutdown | b9 bit 0 for 5 frames |
| **Idle auto-off**: hall period > 0x78C (wheel ~stopped) and bus current < 66 counts | 58593 × 5.12 ms = **300 s** (`FUN_00004cb8`) [C] |

**Keeping it alive in custom firmware:** set P3.2 high early, within the time the button is still held.

### 8.3 Button gestures (`FUN_00001480`) [I]
Two short presses within ~0.5 s toggle `0x200001a6` (mode) and persist it to flash 0x7C00 (`FUN_00002be8`).

### 8.4 Charger
P0.5 (CH9) ≥ 461 counts for 0.5 s sets "charging" (`0x200001af`). This disables the motor (`FUN_00001840`) and changes the battery-level thresholds.

### 8.5 LEDs [C] for the pins, [I] for their meaning
- **Group 1**, on both boards: P0.11, P2.2, P2.3, P3.10, P3.11 (and P1.3, which is not an output). All switch together: `FUN_00002718` sets them, `FUN_000026b8` clears them. They blink at 128 ms granularity according to state (`FUN_00002474`). Probably the foot light bars.
- **Group 2**, board 2 only: P2.11, P2.12, P3.9 in combinations (`FUN_00002190`), probably a battery or status indicator. On board 1 these pins are only ever driven low.

### 8.6 Buzzer (board 2 only) [C] / [I]
The buzzer is physically fitted only on the slave board ([photo](../images/chassis-slave-side.jpg)), which matches the firmware.
- UTIMER0: CFG=0x300 (clock /8 = 12 MHz), TH=6000, so **2.0 kHz**.
- Output on P0.14 (AF7 TIM0_CH1). CMP1 = 3000 gives 50 % duty (sound); CMP1 = 0 is silent.
- Patterns are set in `FUN_00003de8`, `FUN_00001ab8` and `FUN_0000441c`.

### 8.7 Foot-pad or occupancy sensor
**None found.** No GPIO input or ADC channel is used as a rider-present signal. The candidates P0.12, P0.3, P2.9 and B2 P0.4 are configured but never read. Enabling is based on tilt angle and status flags [I].

---

## 9. Protections

| Protection | Logic | Function | Tag |
|---|---|---|---|
| HW over-current | CMP1 (P2.1 > 0.6 V) → FAIL1 → MOE off. Flag `0x2000000a` from the ISR poll. **CMP1 not powered, so likely inactive.** | `FUN_00001444`, `FUN_00002848`, `MCPWM_IRQHandler` | [C] config; [I] inactive |
| Bus-current limit | Vq fold-back when Ibus > limit | `FUN_00002f74` | [C] |
| I²t-style derating | Three counters rise while Ibus ≥ 67 counts (step 10.24 ms, max 2500). Past 2000 the limit falls linearly from offset+482 to offset+100. | `FUN_00003cac` | [C] |
| Under-voltage | Vbat < 461 counts (×4 ticks) → `0x200000aa`, PWM off. Fold-back below 529. | `FUN_00005e80`, `FUN_00002f74` | [C] |
| Over-temperature | **None.** The temperature-sensor ADC slot is not read. | – | [C] |
| Hall fault | Code 0 or 7 for 1.28 ms | `FUN_000032b4` | [C] |
| Free-spin / lifted | Hall period < 107 (fast) and 0 < Ibus < 66 for 100 × 5.12 ms → `0x2000010c` | `FUN_00005b08` | [C]; [I] meaning |
| Tilt | Roll outside ±80.00° or pitch outside ±85.00° (`0x2134`) for 200 × 5.12 ms → `0x20000182`, shutdown | `FUN_00005b08` | [C] |
| IMU | WHO_AM_I or health-check failure → `0x2000012c` | `FUN_00002310`, `FUN_00005cdc` | [C] |
| Startup offsets | |Ibus offset| > 199 → code 8; |Ia|,|Ib| offset > 200 → codes 1/2 | `FUN_00001cfc` | [C] |
| Stall | No explicit stall timer. Only the current limit and derating. | | [I] |

---

## 10. Flash data and the self-programming sequence

### 10.1 Blocks (512-byte sectors) [C]

| Address | Content | Magic (word 15, @+0x3C) | Writer / reader |
|---|---|---|---|
| **0x7C00** (board 1 only) | word0 = user mode (`0x200001a6`, bits 1:0). Board 1 holds **1**. | `0x0000A55A` | `FUN_00002be8` writes; `FUN_00002b10` reads (defaults to 1 if the magic is wrong) |
| **0x7E00** (both boards) | int32 × 6: gyro X, Y, Z offset; accel X, Y, Z offset (Z stored as avg+4096, i.e. 1 g removed) | `0x00005AA5` | `FUN_00002b58` writes; `FUN_00002a64` reads |

Values:
- Board 1 `0x7E00` = {3, 7, −14, −1157, 242, 94}.
- Board 2 `0x7E00` = {−6, −50, 0, 48, −58, −464}.

The rest of each sector is erased (0xFF).

### 10.2 FLASH controller sequences used by the firmware [C] (base 0x40000400)

Registers:

| Offset | Register |
|---|---|
| +0 | CFG |
| +4 | ADDR |
| +8 | WDATA |
| +C | RDATA |
| +10 | ERASE |
| +14 | PROTECT |
| +18 | READY |

CFG bits:

| Bit | Field |
|---|---|
| 31 | ERS_EN |
| 27 | PRG_EN |
| 23 | ADR_INC |
| 19 | PREF |
| 15 | ERS_TYPE (0 = sector, 1 = full) |
| 11 | REGION (0 = main, 1 = NVR) |
| 6:0 | TBS |

**Sector erase** (`FUN_00001898 @ 0x1898`, 512-byte sector):
```
FLASH_CFG  &= 0x77FF77FF;          // clear ERS_EN, PRG_EN, ERS_TYPE, REGION
FLASH_ADDR  = sector_addr;
FLASH_CFG  |= 0x88000000;          // ERS_EN | PRG_EN   (0x11 << 27)
FLASH_ERASE = 0x7654DCBA;          // trigger
FLASH_CFG  &= 0x77FF77FF;
```
**Word program** (`FUN_000018d4 @ 0x18d4`, called 16 times for 64 bytes):
```
FLASH_CFG  &= 0x77FF77FF;
FLASH_CFG  |= 0x08000000;          // PRG_EN
FLASH_ADDR  = addr & ~3;
FLASH_WDATA = word;                // write triggers programming
FLASH_CFG  &= 0x77FF77FF;
```
No `SYS_PROTECT` unlock is needed. The firmware never polls `FLASH_READY` and runs these from flash, so the bus must stall during the operation [I]. Interrupts stay enabled.

The SDK's `ProgramPage` is equivalent: set PRG_EN once, loop ADDR/WDATA per word, then verify via ADDR/RDATA. Its `EraseSector` sets only ERS_EN (|0x80000000).

**NVR/trim read** (`FUN_000030ac`, used for the DAC trim at NVR 0x330/0x340):
1. Set or clear REGION per `SYS 0x400000A8`.
2. `ADDR=0x59000000`, `ADDR=addr`.
3. Read `RDATA`.
4. `ADDR=0x95000000`.
5. Clear REGION.

**For an SWD flash routine** [I]:
1. Halt the core first.
2. Do the register writes above through the AHB-AP.
3. After each erase or program, poll `FLASH_READY` (0x40000418) or add a ≥ few-ms margin per sector erase.
4. Full-chip erase: probably ERS_TYPE=1 (CFG bit 15) with the same trigger.
5. **Never set REGION (bit 11) during erase.** NVR holds the factory ADC/DAC/clock trims (`Read_Trim` 0x310–0x39C).

There is no firmware read-protect handling; `FLASH_PROTECT` is never written.

---

## 11. Board 1 vs board 2

| Board 1 (master) half | Board 2 (slave) half |
|---|---|
| ![Master half](../images/chassis-master-side.jpg) | ![Slave half](../images/chassis-slave-side.jpg) |
| ![Master board front](../images/pcb-master-front.jpg) | ![Slave board front](../images/pcb-slave-front.jpg) |
| ![Master board back](../images/pcb-master-back.jpg) | ![Slave board back](../images/pcb-slave-back.jpg) |

**Telling them apart from the photos** [C unless marked]:

| | Master | Slave |
|---|---|---|
| Silkscreen part number | `104010269` | `104010270` |
| Heat-spreader sticker | `TRB710` | `TRB711` |
| 12 V buck (`470` inductor, 220 µF) | Fitted | Not fitted; a 78S05 makes 5 V from the link's `12` pin (§2.4a) |
| Buzzer | No | Yes |
| PCB trace antenna | No | Yes |
| Coloured power/charge/switch connectors | Yes (blue, red, black) | Only the blue one |
| Back-side connector labels | `BT G`, `C+ G R2` (charger [I]), `S+ S-` (power switch [I]), `12 R1 T1 G` (link), `TM G C B A 4.3` (halls [I]), `12 R2 G1 B1` (light bar [I]), `P1 D1`, `P1 D2 D3 D4`, `5* MO G` | Same link, hall and light-bar labels; no `S+ S-` |

`S+ S-` on the master is the place to start the latch trace (§12 item 7): it should lead to the button and the P3.2 power-hold circuit.

The builds share a codebase; the init routines for MCPWM, UART, ADC, clock, CMP and I2C are byte-identical apart from addresses. Differences:

| Topic | Board 1 (master) | Board 2 (slave) |
|---|---|---|
| Power | P3.2 latch logic, power button on P0.0, all shutdown paths | No latch handling (P3.2 never driven; pin 5 not connected on the board). Powered from the link's `12` pin through its own 78S05 5 V regulator. |
| Button / charger / battery | P0.0, P0.5, P0.13 analog; battery-level state machine (`FUN_00005e80`) | Not configured. P0.13 is a **digital input with pull-up**; high for >3 ticks → fault `0x200000aa`, PWM off (`FUN_00005ffc`). On the board it goes through 10 kΩ to a SOT-523 (`662K`/`682K`) powered from the slave's own 78S05 5 V rail, not to a battery divider (§2.4a). Probably a supply supervisor [I]. |
| Buzzer | P0.14 output held low | **UTIMER0 2 kHz PWM on P0.14** (TIM0_CH1) |
| Status LEDs | Group 1 only | Group 1 + P2.11/P2.12/P3.9 indicator (`FUN_00002190`); P3.9 driven high after init |
| Calibration mode | Entered by long button hold | Commanded by the master (b9 bit 1 for 5 frames) |
| Balance enable | Local | Gated by master flag `0x20000007` (b9 bit 2) |
| Flash | 0x7C00 mode + 0x7E00 IMU calibration | 0x7E00 IMU calibration only |
| Link timeout | Shutdown via latch | Sets `0x200000dd`, PWM off, buzzer pulse |
| `.data` decompressor | LZ-style with back-references (`0x11ca`) | Zero-RLE only (`0x11ca`) |

Both boards run their own IMU, AHRS, balance and FOC-lite loops for their own wheel.

---

## 12. Useful RAM map (board 1) [C] for the addresses, [I] for the names

| Address | Variable | Address | Variable |
|---|---|---|---|
| 0x20000004 | init done / running | 0x2000005c | Vq (applied) |
| 0x20000005 | calibration mode | 0x2000005e | Vd |
| 0x20000009 | 2.56 ms tick flag | 0x20000060 | Vq target (balance output) |
| 0x2000000a | HW OC fault | 0x20000062 | Id |
| 0x2000004a/4c | Ia / Ib | 0x2000007a | hall period (6 edges) |
| 0x20000050/52 | Ia / Ib offsets | 0x2000007c | direction |
| 0x20000058/5a | Vα / Vβ | 0x2000008c | hall fault |
| 0x2000008e | electrical angle | 0x2000009c/9e | angle accumulator / step |
| 0x200000aa | UV fault | 0x200000ae | Vbat (filtered counts) |
| 0x200000d4 | bus-current limit | 0x200000d8 | Ibus |
| 0x200000f9 | shutdown request | 0x2000016c/6e | pitch / roll ×100 |
| 0x2000017a | motor enabled | 0x200001a6 | mode (persisted) |
| 0x200001af | charging | 0x200001b0 | battery level 0..3 |

---

## 13. Open questions: concrete hardware tests

1. **Gate-drive polarity.** Power off. Ohm out pins 27–32 (P1.4–P1.9) to the gate-driver inputs and identify the high-side and low-side FET for each.
   - Expected [I]: P1.5/P1.7/P1.9 = high side, P1.4/P1.6/P1.8 = low side.
   - Then, powered with the motor disconnected and the stock firmware running, scope P1.4 vs P1.5 at standstill and after enabling. Check for 15.625 kHz complementary signals with ~1.2 µs dead time.
2. **Phase mapping.** Continuity or scope from the CH0, CH1 and CH2 half-bridges to the yellow, green and blue motor wires.
3. **Which phases carry the current shunts.** Trace OPA1 (pins 23/24) and OPA3 (pins 39/40) to their shunts. Measure the shunt resistance and the series resistors into the OPA pins, so gain = 200k/(10.2k+R0). Also trace OPA0 (pins 20/21) and confirm it is the DC-bus shunt.
4. **Battery divider.**
   - Measure P0.13 (pin 15) voltage against battery voltage on board 1, or measure the divider resistors. Target: confirm the ~1:22 estimate and the 17.9 V UV cut-off.
   - On board 2, measure what drives P0.13 in normal operation. Traced 2026-12-14: a SOT-523 (`662K`/`682K`) on the slave's 5 V rail (§2.4a). Still to do: with the pair powered and running, meter MCU pin 15 to GND. ~0 V supports the supply-supervisor reading. Then, on a bench supply, lower the voltage slowly and note whether pin 15 goes high before the slave resets.
5. **Over-current comparator.**
   - Trace P2.1 (pin 41): RC from a shunt? Is P2.2 (pin 42) also connected?
   - With the board running, read `SYS_AFE_REG5` (0x40000034) over SWD, read-only. Bit 7 = 0 confirms CMP1 is powered down.
6. **Link cable.** Continuity from each 4-pin connector pin to master pin 18 (TX), pin 17 (RX), GND, and the battery or switched rail. Confirm TX/RX cross between boards. Scope one line: expect 76 800-baud 19-byte frames starting 0x55 every 5.12 ms.
7. **Power latch.**
   - Scope P3.2 (pin 5) during a button press: it should go high within ~0.5 s and drop ~5 s after release on a lone master.
   - Confirm it drives the power-switch transistor.
8. **Button network.** Measure P0.0 (pin 1) voltage with the button released and pressed. Expect >0.40 V when pressed.
9. **Charger detect.** Measure P0.5 (pin 8) with and without the charger plugged in. Expect a crossing of ~0.81 V.
10. **LEDs and buzzer.**
    - Probe P0.11, P2.2, P2.3, P3.10, P3.11 (board 1) and P2.11, P2.12, P3.9 (board 2) to the LEDs.
    - Confirm the board 2 piezo on P0.14 (pin 16).
11. **IMU part.** Read the chip marking. Confirm AD0 is high (address 0x69). Check against WHO_AM_I = 0x2E.
12. **Hall pull-ups.** With the hall connector unplugged and the board on, measure P2.4–P2.6 (pins 44–46). Logic high means external pull-ups. Also note hall supply voltage (5 V or 3.3 V).
13. **Unused pins.** Trace P0.12 (14), P0.3 (6), P2.9 (37), P2.7 (22), P2.8 (25), P2.10 (38), and B2 P0.4 (7). Look for foot-pad sensors, temperature NTCs, or test points.
14. **MCU supply.** Measure AVDD (pin 4). Expected 3.3 V, which fixes the ADC/GAIN_REF assumptions.

---

## 14. Cross-check against the owner's manual

Product: **Razor Hovertrax Brights**, from the [owner's manual](https://assets.razor.com/m/26b646ce32d20e86/original/Hovertrax-Brights-Manual.pdf).

| Manual says | Firmware finding | Match |
|---|---|---|
| 24 V, 2.3 Ah sealed lead-acid. Charge 7 h (initial 12 h). Run time up to 30 min. Charge/operate −10…50 °C. | Battery thresholds in §5 are consistent with 24 V SLA | ✔ consistent |
| **Max speed 7 mph (11.2 km/h)**; recommended ~5 mph (8 km/h). Can briefly exceed normal speed to re-balance. | Voltage-mode Vq up to ±1023 (full modulation); no explicit speed cap found | ✔. Top speed ≈ 3.1 m/s at 24 V gives a motor Kv estimate once the wheel diameter is measured |
| **Training mode** is the factory default (slower). **Double-press power before all indicator lights come on** to switch to normal mode. Mode persists across power-off. | `0x200001a6` mode flag, toggled by a double press in `FUN_00001480`, persisted at flash `0x7C00`. Scale 0.6 when set. Board 1 stores mode **1** | ✔. So **mode 1 = training (60 %)**, i.e. this unit is in the factory default |
| Mode indicator: **training = green only; normal = orange + green** | Board 2 indicator group P2.11/P2.12/P3.9 (§8.5) | ✔ likely. These three pins = the red/orange/green battery/mode LEDs. Which pin is which colour still needs probing |
| Battery indicator: green+orange+red = OK. Red+orange = charge soon. Red flashing + beeping = empty, then auto-shutoff. | Battery level 0..3 (`0x200001b0`) sent to the slave; buzzer on board 2; UV cut-off | ✔ |
| **Calibration:** platforms level, power on and **hold ~15–20 s until it beeps and lights flash**, then power off. | Hold through 3.3 s / 13 s windows → calibration mode, average 200 IMU samples, save to `0x7E00` | ✔ |
| **Auto-off after 5 minutes** left on (with a beep) | Idle auto-off 300 s (`FUN_00004cb8`) | ✔ exact |
| Self-levels the platforms at power-on, slowly | Balance loop drives to the calibrated level | ✔ |
| **All lights flashing = leveling error** | Not specifically traced (probably the tilt or IMU fault path in the LED state machine `FUN_00002474`) | ? |
| **Excessive angle shutoff** | Tilt fault: roll ±80° / pitch ±85° for ~1 s | ✔ |
| Charger light red while charging, green when charged; product must be OFF to charge | Charger detect on P0.5; charging disables the motor | ✔ |
| Foot sensors: **none mentioned**; activation by levelling a platform with your foot | No foot-pad sensor found (§8.7) | ✔ |

### 14.1 Derived motor numbers (wheel Ø 160 mm, measured)

| Quantity | Value | Basis |
|---|---|---|
| Wheel circumference | **0.503 m** | π × 0.160 |
| Top speed at 24 V | 3.1 m/s ≈ **370 wheel rpm** | Manual: 7 mph max, so ~15.4 rpm/V under load. No-load Kv is somewhat higher (estimate ~16–18 rpm/V). |
| Top speed on 7S | ~3.4 m/s at 25.9 V nominal, ~3.8 m/s at 29.4 V full | Kv estimate, so rough |
| Mowing at 0.35 m/s | **~42 wheel rpm**, ~10–11 % of top speed | |
| Hall edges per wheel rev | **90 (15 pole pairs), measured**: 452 edges over 5 hand-turned revolutions, F1b firmware, 2026-12-13 | Sequence 5→4→6→2→3→1 counted forward (matches the stock table); 0 invalid states, 0 skipped sectors |
| Odometry | **~179 ticks/m** (160 mm wheel) | 90 / 0.503 |
| Hall edge rate at mowing speed | ~63 edges/s (~16 ms apart) | Plenty for hall-interpolated sinusoidal drive and a speed loop |

Pole pairs measured as **15** (see above). Noticeable cogging (detent torque) when turning by hand, as normal for a direct-drive hub motor.
