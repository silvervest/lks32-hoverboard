/* VESC UART protocol subset for OpenMower. See vesc.h. */
#include "vesc.h"

#include "angle.h"
#include "board.h"
#include "motor.h"

#define COMM_FW_VERSION 0
#define COMM_GET_VALUES 4
#define COMM_SET_DUTY   5
#define COMM_SET_CURRENT 6
#define COMM_SET_HANDBRAKE 10

#define SOF_SMALL 0x02
#define SOF_LARGE 0x03
#define EOF_BYTE  0x03

#define RX_PAYLOAD_MAX 64u   /* the commands we accept are a few bytes */
#define VALUES_LEN     54u   /* through the fault code */

/* Fault codes reported to the host. OpenMower only checks for nonzero. 1, 2 and 4
 * are VESC's over-voltage, under-voltage and over-current codes; the rest are ours. */
#define FC_NONE        0
#define FC_OVERVOLT    1
#define FC_UNDERVOLT   2
#define FC_OVERCURRENT 4
#define FC_TIMEOUT     100
#define FC_HALL        101
#define FC_OVERSPEED   102
#define FC_BAD_CMD     103
#define FC_ADC         104
#define FC_SUPPLY      105

volatile struct vesc_stats g_vesc;

enum rx_state { RX_SOF = 0, RX_LEN_H, RX_LEN_L, RX_PAYLOAD, RX_CRC_H, RX_CRC_L, RX_EOF };

static uint8_t s_state;
static uint16_t s_len, s_pos, s_crc_rx;
static uint8_t s_payload[RX_PAYLOAD_MAX];

static uint8_t s_zero_active;     /* host is asking for zero speed */
static uint32_t s_zero_since;     /* ms when that started */

static uint16_t crc16(const uint8_t *p, uint32_t n)
{
    uint16_t crc = 0;
    while (n--) {
        crc ^= (uint16_t)(*p++) << 8;
        for (int i = 0; i < 8; i++) {
            crc = (crc & 0x8000u) ? (uint16_t)((crc << 1) ^ 0x1021u) : (uint16_t)(crc << 1);
        }
    }
    return crc;
}

static void put16(uint8_t *p, int32_t v)
{
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)v;
}

static void put32(uint8_t *p, int32_t v)
{
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}

static int32_t get32(const uint8_t *p)
{
    return (int32_t)(((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
                     ((uint32_t)p[2] << 8) | p[3]);
}

static void send_payload(const uint8_t *payload, uint32_t n) /* n < 256 */
{
    uint8_t f[5 + 64];
    uint16_t crc = crc16(payload, n);
    f[0] = SOF_SMALL;
    f[1] = (uint8_t)n;
    for (uint32_t i = 0; i < n; i++) {
        f[2 + i] = payload[i];
    }
    f[2 + n] = (uint8_t)(crc >> 8);
    f[3 + n] = (uint8_t)crc;
    f[4 + n] = EOF_BYTE;
    if (uart_write(f, n + 5u) != 0) {
        g_vesc.tx_dropped++;
    }
}

static uint8_t fault_code(uint32_t faults)
{
    if (!faults) return FC_NONE;
    if (faults & MF_OVERCURRENT) return FC_OVERCURRENT;
    if (faults & MF_UNDERVOLT) return FC_UNDERVOLT;
    if (faults & MF_OVERVOLT) return FC_OVERVOLT;
    if (faults & MF_SUPPLY) return FC_SUPPLY;
    if (faults & MF_HALL) return FC_HALL;
    if (faults & MF_OVERSPEED) return FC_OVERSPEED;
    if (faults & MF_ADC) return FC_ADC;
    if (faults & MF_BAD_CMD) return FC_BAD_CMD;
    return FC_TIMEOUT;
}

static void reply_fw_version(void)
{
    static const uint8_t p[] = {COMM_FW_VERSION, 5, 3,
                                'l', 'k', 's', '3', '2', '-', 'w', 'h', 'e', 'e', 'l', 0};
    send_payload(p, sizeof p);
}

static void reply_values(void)
{
    uint8_t p[VALUES_LEN] = {0};
    int running = g_mstat.mode != MOTOR_IDLE;

    /* bus current, the only current we measure: ~34 counts/A */
    int32_t amps_x100 = running ? ((int32_t)g_mstat.ibus * 100) / 34 : 0;
    int32_t vbat = motor_vbat_counts();
    int32_t volts_x10 = vbat ? VBAT_MV_FROM_COUNTS(vbat) / 100 : 0;

    p[0] = COMM_GET_VALUES;
    put16(&p[1], 0);                                        /* MOSFET temp x10: no sensor yet */
    put16(&p[3], 0);                                        /* motor temp x10 */
    put32(&p[5], amps_x100);                                /* motor current x100 */
    put32(&p[9], amps_x100);                                /* input current x100 */
    put32(&p[13], 0);                                       /* Id x100 */
    put32(&p[17], 0);                                       /* Iq x100 */
    put16(&p[21], (g_mstat.vq_applied * 1000) / 1023);      /* duty x1000 */
    put32(&p[23], (g_mstat.rpm_x10 * MOTOR_POLE_PAIRS) / 10); /* electrical rpm */
    put16(&p[27], volts_x10);                               /* input voltage x10 */
    /* 29..44: amp-hours and watt-hours, not tracked */
    put32(&p[45], g_ang.odom);                              /* tachometer: hall edges, signed */
    put32(&p[49], (int32_t)g_ang.odom_abs);                 /* tachometer, absolute */
    p[53] = fault_code(g_mstat.faults);
    send_payload(p, sizeof p);
}

/* Speed from the duty value: duty 1.0 (100000) = 1 m/s.
 * rpm = v * 60 / (pi * d)  ->  0.1 rpm = duty_e5 * 600 / (pi * d_mm * 100) */
static int32_t rpm_x10_from_duty(int32_t duty_e5)
{
    if (duty_e5 > 100000) duty_e5 = 100000;
    if (duty_e5 < -100000) duty_e5 = -100000;
    /* k = 600 * 1e5 / (pi * d_mm * 100) = 941 for the 203 mm wheel (compile time) */
    const int64_t den = 314159LL * MOTOR_WHEEL_DIAMETER_MM; /* pi * 1e5 * d_mm */
    const int32_t k = (int32_t)((600LL * 100000LL * 1000LL + den / 2) / den);
    return (duty_e5 * k) / 100000; /* |duty_e5 * k| <= 1.2e8 */
}

/* Track how long the host has been asking for no motion (zero speed or release).
 * Returns 1 when latched faults may be cleared: after VESC_CLEAR_HOLD_MS of that. */
static int zero_request(int is_zero)
{
    uint32_t now = board_millis();
    if (!is_zero) {
        s_zero_active = 0;
        return 0;
    }
    if (!s_zero_active) {
        s_zero_active = 1;
        s_zero_since = now;
    }
    return g_mstat.faults && (now - s_zero_since >= VESC_CLEAR_HOLD_MS);
}

/* SET_DUTY: the wheel's target speed in m/s. Zero = stop, then dynamic brake. */
static void on_set_duty(int32_t duty_e5)
{
    g_vesc.duty_cmds++;
    g_vesc.last_duty_e5 = duty_e5;

    int32_t rpm = rpm_x10_from_duty(duty_e5);
    motor_request_speed(rpm, zero_request(rpm == 0));
}

/* SET_CURRENT: only 0 is supported, meaning release the motor (freewheel), as on a
 * VESC. Other values are ignored (no current control) and aren't a keepalive. */
static void on_set_current(int32_t milliamps)
{
    if (milliamps != 0) {
        return;
    }
    g_vesc.duty_cmds++;
    motor_request_release(zero_request(1));
}

/* SET_HANDBRAKE: hold the wheel where it is (active position hold). The value, a
 * brake current on a VESC, is ignored: the hold strength is fixed in motor.h. */
static void on_set_handbrake(void)
{
    g_vesc.duty_cmds++;
    motor_request_hold(zero_request(1));
}

static void handle(const uint8_t *p, uint32_t n)
{
    switch (p[0]) {
    case COMM_FW_VERSION:
        reply_fw_version();
        break;
    case COMM_GET_VALUES:
        reply_values();
        break;
    case COMM_SET_DUTY:
        if (n >= 5) {
            on_set_duty(get32(&p[1]));
        }
        break;
    case COMM_SET_CURRENT:
        if (n >= 5) {
            on_set_current(get32(&p[1]));
        }
        break;
    case COMM_SET_HANDBRAKE:
        if (n >= 5) {
            on_set_handbrake();
        }
        break;
    default:
        break;
    }
}

void vesc_poll(void)
{
    int c;
    while ((c = uart_getc()) >= 0) {
        uint8_t b = (uint8_t)c;
        switch (s_state) {
        case RX_SOF:
            if (b == SOF_SMALL) {
                s_len = 0;
                s_state = RX_LEN_L;
            } else if (b == SOF_LARGE) {
                s_state = RX_LEN_H;
            }
            break;
        case RX_LEN_H:
            s_len = (uint16_t)(b << 8);
            s_state = RX_LEN_L;
            break;
        case RX_LEN_L:
            s_len |= b;
            if (s_len == 0 || s_len > RX_PAYLOAD_MAX) {
                g_vesc.framing_errors++;
                s_state = RX_SOF;
            } else {
                s_pos = 0;
                s_state = RX_PAYLOAD;
            }
            break;
        case RX_PAYLOAD:
            s_payload[s_pos++] = b;
            if (s_pos == s_len) {
                s_state = RX_CRC_H;
            }
            break;
        case RX_CRC_H:
            s_crc_rx = (uint16_t)(b << 8);
            s_state = RX_CRC_L;
            break;
        case RX_CRC_L:
            s_crc_rx |= b;
            s_state = RX_EOF;
            break;
        case RX_EOF:
            s_state = RX_SOF;
            if (b != EOF_BYTE) {
                g_vesc.framing_errors++;
            } else if (crc16(s_payload, s_len) != s_crc_rx) {
                g_vesc.crc_errors++;
            } else {
                g_vesc.frames_ok++;
                handle(s_payload, s_len);
            }
            break;
        default:
            s_state = RX_SOF;
            break;
        }
    }
}
