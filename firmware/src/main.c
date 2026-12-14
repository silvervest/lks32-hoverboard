/* lks32-wheel firmware, phase F3: bring-up, diagnostics, the motor drive with
 * interpolated hall angle and Id loop, speed control and odometry.
 *
 * - Holds the power latch, blinks LED group 1 at 2 Hz.
 * - Every 1 ms: copies the latest PWM-synchronised ADC scan, samples the halls and
 *   runs the motor supervisor (motor.c).
 * - Diagnostics live in g_diag (RAM), read over SWD by tools/lksdiag.py without
 *   halting the core; the motor is commanded through g_mcmd (tools/lksmotor.py).
 * - UART0 (link connector, 115200 8N1): banner + a short status line every 500 ms.
 * - Motor outputs are enabled only on an explicit host command.
 */
#include "adc.h"
#include "board.h"
#include "motor.h"

#include "lks32mc08x.h"

#ifndef FW_VERSION
#define FW_VERSION "dev"
#endif

#define DIAG_MAGIC 0x47414944u /* "DIAG" */
#define DIAG_AVG_SHIFT 6       /* 64-sample averages */
#define HALL_LOG_LEN 32

struct diag {
    uint32_t magic;
    uint32_t version;              /* layout version for lksdiag.py */
    uint32_t millis;
    uint32_t scans;                /* completed ADC scans */
    uint32_t scan_errors;
    int16_t raw[ADC_NUM_SLOTS];    /* latest 12-bit signed counts */
    int16_t pad0;
    int32_t avg_x16[ADC_NUM_SLOTS];/* 64-sample average, in counts * 16 */
    uint32_t hall_state;           /* 0..7, P2.6 P2.5 P2.4 */
    int32_t hall_position;         /* signed count of valid edges (+ = sector +1) */
    uint32_t hall_edges;           /* all state changes */
    uint32_t hall_invalid;         /* samples reading 0 or 7 */
    uint32_t hall_bad_steps;       /* changes that skip a sector */
    uint32_t hall_log_idx;         /* next write index into hall_log */
    uint8_t hall_log[HALL_LOG_LEN];/* recent states (on change) */
    uint32_t reset_src;
};

volatile struct diag g_diag;

/* Hall code -> sector 1..6; 0 = invalid. */
static const uint8_t hall_sector[8] = {0, 2, 6, 1, 4, 3, 5, 0};

static int32_t avg_acc[ADC_NUM_SLOTS];
static uint32_t avg_n;

/* The ADC converts once per PWM period (64 us). If the main loop is held up
 * (e.g. the blocking console print) two ticks can land within one period and
 * the second sees no new conversion. Reuse the last good scan for up to
 * ADC_STALE_MAX ticks; only then report the ADC as stopped. */
#define ADC_STALE_MAX 2u

static int16_t last_scan[ADC_NUM_SLOTS];
static uint32_t stale_ticks = ADC_STALE_MAX + 1u; /* no good scan yet */

static void diag_sample(void)
{
    int16_t s[ADC_NUM_SLOTS];

    if (adc_scan(s) != 0) {
        g_diag.scan_errors++;
        if (stale_ticks < ADC_STALE_MAX) {
            stale_ticks++;
            motor_tick_1ms(last_scan);
        } else {
            stale_ticks = ADC_STALE_MAX + 1u;
            motor_tick_1ms(0);
        }
    } else {
        stale_ticks = 0;
        for (int i = 0; i < ADC_NUM_SLOTS; i++) {
            last_scan[i] = s[i];
        }
        motor_tick_1ms(s);
        g_diag.scans++;
        for (int i = 0; i < ADC_NUM_SLOTS; i++) {
            g_diag.raw[i] = s[i];
            avg_acc[i] += s[i];
        }
        if (++avg_n == (1u << DIAG_AVG_SHIFT)) {
            for (int i = 0; i < ADC_NUM_SLOTS; i++) {
                g_diag.avg_x16[i] = (avg_acc[i] * 16) >> DIAG_AVG_SHIFT;
                avg_acc[i] = 0;
            }
            avg_n = 0;
        }
    }

    uint32_t h = board_hall();
    if (h == 0 || h == 7) {
        g_diag.hall_invalid++;
    }
    if (h != g_diag.hall_state) {
        uint32_t prev = g_diag.hall_state;
        g_diag.hall_state = h;
        g_diag.hall_edges++;
        g_diag.hall_log[g_diag.hall_log_idx % HALL_LOG_LEN] = (uint8_t)h;
        g_diag.hall_log_idx++;

        int sp = hall_sector[prev & 7u];
        int sn = hall_sector[h & 7u];
        if (sp && sn) {
            int d = sn - sp;
            if (d == 1 || d == -5) {
                g_diag.hall_position++;
            } else if (d == -1 || d == 5) {
                g_diag.hall_position--;
            } else {
                g_diag.hall_bad_steps++;
            }
        }
    }
}

int main(void)
{
    board_init();
    motor_init(); /* PWM running (it triggers the ADC), outputs OFF; drives only on a host command */
    adc_init();

    g_diag.version = 1;
    g_diag.reset_src = SYS_RST_SRC;
    g_diag.hall_state = board_hall();
    g_diag.magic = DIAG_MAGIC;

    uart_puts("\nlks32-wheel F3 " FW_VERSION "\n");

    uint32_t last_ms = board_millis();
    uint32_t next_blink = 0;
    uint32_t next_status = 0;
    int led = 0;

    for (;;) {
        uint32_t now = board_millis();

        if (now != last_ms) {
            last_ms = now;
            g_diag.millis = now;
            diag_sample();
        }

        if ((int32_t)(now - next_blink) >= 0) {
            next_blink = now + 250u;
            led = !led;
            board_leds(led);
        }

        if ((int32_t)(now - next_status) >= 0) {
            next_status = now + 500u;
            uart_puts("t=");
            uart_put_u32(now);
            uart_puts(" vbat=");
            uart_put_u32((uint32_t)(g_diag.avg_x16[ADC_VBAT] >> 4));
            uart_puts(" hall=");
            uart_put_u32(g_diag.hall_state);
            uart_puts(" pos=");
            uart_put_u32((uint32_t)g_diag.hall_position);
            uart_puts("\n");
        }

        int c = uart_getc();
        if (c >= 0) {
            uart_puts("rx '");
            uart_putc((char)c);
            uart_puts("'\n");
        }
    }
}
