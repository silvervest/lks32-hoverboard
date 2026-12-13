/* Razor Hovertrax Brights wheel board (LKS32MC088C6T8) pin map.
 * Source: re/FINDINGS.md section 0.1 (stock firmware RE). */
#ifndef BOARD_H
#define BOARD_H

#include <stdint.h>

/* System clock: PLL from internal 4 MHz RC. */
#define BOARD_MCLK_HZ 96000000u

/* Power self-hold latch (master board): P3.2 high keeps the board powered. */
#define LATCH_PORT GPIO3
#define LATCH_PIN  GPIO_Pin_2

/* MCPWM outputs on P1.4..P1.9 (AF3) into 3x CSC4161 half-bridge drivers.
 * Inputs are active-high with internal pull-downs, and HIN=LIN=1 gives both off.
 * Verified by continuity (FINDINGS 2.4a):
 *   P1.4 CH0P -> A LIN (low)    P1.5 CH0N -> A HIN (high)
 *   P1.6 CH1P -> B LIN (low)    P1.7 CH1N -> B HIN (high)
 *   P1.8 CH2P -> C LIN (low)    P1.9 CH2N -> C HIN (high)
 * Phase wires (silkscreen, to confirm): A = blue, B = green, C = yellow. */
#define PWM_PORT GPIO1
#define PWM_PINS (GPIO_Pin_4 | GPIO_Pin_5 | GPIO_Pin_6 | GPIO_Pin_7 | GPIO_Pin_8 | GPIO_Pin_9)

/* Battery sense (P0.13, ADC CH17), calibrated on board 1 (FINDINGS 5):
 * volts = (counts - 2.17) / 27.13. In millivolts with integer math: */
#define VBAT_MV_FROM_COUNTS(c) ((((int32_t)(c) * 100 - 217) * 1000) / 2713)

/* Hall sensors P2.4 (bit0), P2.5 (bit1), P2.6 (bit2). */
#define HALL_PORT  GPIO2
#define HALL_PINS  (GPIO_Pin_4 | GPIO_Pin_5 | GPIO_Pin_6)
#define HALL_SHIFT 4u

/* UART0 on the 4-pin link connector: TX P1.0, RX P0.15 (AF4). */
#define UART_TX_PORT GPIO1
#define UART_TX_PIN  GPIO_Pin_0
#define UART_TX_SRC  0u
#define UART_RX_PORT GPIO0
#define UART_RX_PIN  GPIO_Pin_15
#define UART_RX_SRC  15u
#define UART_BAUD    115200u

/* LED group 1 (both boards; probably the foot light bars). */
#define LED_P0_PINS (GPIO_Pin_11)
#define LED_P2_PINS (GPIO_Pin_2 | GPIO_Pin_3)
#define LED_P3_PINS (GPIO_Pin_10 | GPIO_Pin_11)

void board_init(void);
void board_outputs_off(void);
void board_latch_hold(void);
void board_leds(int on);
uint32_t board_hall(void);
uint32_t board_millis(void);

void uart_putc(char c);
void uart_puts(const char *s);
void uart_put_u32(uint32_t v);
void uart_put_hex32(uint32_t v);
int uart_getc(void); /* -1 if nothing received */

#endif
