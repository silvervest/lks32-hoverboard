/* Razor Hovertrax Brights wheel board (LKS32MC088C6T8) pin map. */
#ifndef BOARD_H
#define BOARD_H

#include <stdint.h>

/* System clock: PLL from internal 4 MHz RC. */
#define BOARD_MCLK_HZ 96000000u

/* Board role, chosen at build time (CMake builds one image per role).
 *   Master: power latch on P3.2, battery divider on P0.13.
 *   Slave:  powered from the master over the link's 12 V pin; no latch (P3.2 not
 *           connected); P0.13 is a digital supply-good input from a supervisor on
 *           the slave's own 5 V rail (high = supply low), no battery sense. */
#ifndef BOARD_ROLE_SLAVE
#define BOARD_ROLE_SLAVE 0
#endif

/* Power self-hold latch (master board): P3.2 high keeps the board powered. */
#define LATCH_PORT GPIO3
#define LATCH_PIN  GPIO_Pin_2

/* Slave supply supervisor output (P0.13): reads high when the supply is low. */
#define SUPPLY_FAULT_PIN GPIO_Pin_13

/* MCPWM outputs on P1.4..P1.9 (AF3) into 3x CSC4161 half-bridge drivers.
 * Inputs are active-high with internal pull-downs, and HIN=LIN=1 gives both off.
 * Verified by continuity:
 *   P1.4 CH0P -> A LIN (low)    P1.5 CH0N -> A HIN (high)
 *   P1.6 CH1P -> B LIN (low)    P1.7 CH1N -> B HIN (high)
 *   P1.8 CH2P -> C LIN (low)    P1.9 CH2N -> C HIN (high)
 * Phase wires (silkscreen, to confirm): A = blue, B = green, C = yellow. */
#define PWM_PORT GPIO1
#define PWM_PINS (GPIO_Pin_4 | GPIO_Pin_5 | GPIO_Pin_6 | GPIO_Pin_7 | GPIO_Pin_8 | GPIO_Pin_9)

/* Battery sense (P0.13, ADC CH17), calibrated on board 1 at 20/24/28 V:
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
void board_leds(int on);
uint32_t board_hall(void);
uint32_t board_millis(void);
/* Slave only: 1 while the supply supervisor reports a low supply (P0.13 high). */
int board_supply_fault(void);

/* UART0, interrupt driven, never blocks. */
int uart_getc(void);                          /* -1 if nothing received */
int uart_write(const uint8_t *p, uint32_t n); /* all or nothing: 0 ok, -1 no room */
uint32_t uart_rx_overruns(void);              /* bytes lost to a full RX buffer */

#endif
