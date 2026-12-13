/* Motor drive, phase F2: port of the stock low-speed drive. See motor.h. */
#include "motor.h"

#include "adc.h"
#include "board.h"
#include "lks32mc08x.h"
#include "lks32mc08x_gpio.h"

/* ---- PWM timing (stock, FINDINGS 2.1) ---- */
#define PWM_TH        3072   /* centre-aligned, counter -TH..+TH -> 15.625 kHz at 96 MHz */
#define PWM_HALF      1536   /* t for 50 % duty */
#define PWM_T_MAX     2736   /* stock "sample valid" limit (low sides on at the ADC trigger) */
#define ADC_TRIG_CNT  0xF460u /* TMR2 = -2976: 1 us after the valley (stock) */
#define DEADTIME      115    /* 1.2 us (stock) */

#define MCPWM_MOE     (1u << 6)
#define MCPWM_IF_T1   (1u << 1)

/* ---- stock tables (FINDINGS 3) ---- */
/* hall code (P2.6 P2.5 P2.4) -> sector 1..6, 0 = invalid (RAM table at 0x2000006e) */
static const uint8_t hall_to_sector[8] = {0, 2, 6, 1, 4, 3, 5, 0};
/* sector centre angles, column 0 of the flash tables at 0x63EC / 0x6434 (identical) */
static const uint16_t sector_centre[7] = {0, 0x1555, 0x3FFF, 0x6AAA, 0x9555, 0xBFFF, 0xEAAA};
#define LOWSPEED_OFFSET 0x149E  /* +29 deg, stock low-speed/startup path */

volatile struct motor_cmd g_mcmd;
volatile struct motor_status g_mstat;

static const int16_t sin_tab[256] = {
         0,    804,   1608,   2410,   3212,   4011,   4808,   5602,
      6393,   7179,   7962,   8739,   9512,  10278,  11039,  11793,
     12539,  13279,  14010,  14732,  15446,  16151,  16846,  17530,
     18204,  18868,  19519,  20159,  20787,  21403,  22005,  22594,
     23170,  23731,  24279,  24811,  25329,  25832,  26319,  26790,
     27245,  27683,  28105,  28510,  28898,  29268,  29621,  29956,
     30273,  30571,  30852,  31113,  31356,  31580,  31785,  31971,
     32137,  32285,  32412,  32521,  32609,  32678,  32728,  32757,
     32767,  32757,  32728,  32678,  32609,  32521,  32412,  32285,
     32137,  31971,  31785,  31580,  31356,  31113,  30852,  30571,
     30273,  29956,  29621,  29268,  28898,  28510,  28105,  27683,
     27245,  26790,  26319,  25832,  25329,  24811,  24279,  23731,
     23170,  22594,  22005,  21403,  20787,  20159,  19519,  18868,
     18204,  17530,  16846,  16151,  15446,  14732,  14010,  13279,
     12539,  11793,  11039,  10278,   9512,   8739,   7962,   7179,
      6393,   5602,   4808,   4011,   3212,   2410,   1608,    804,
         0,   -804,  -1608,  -2410,  -3212,  -4011,  -4808,  -5602,
     -6393,  -7179,  -7962,  -8739,  -9512, -10278, -11039, -11793,
    -12539, -13279, -14010, -14732, -15446, -16151, -16846, -17530,
    -18204, -18868, -19519, -20159, -20787, -21403, -22005, -22594,
    -23170, -23731, -24279, -24811, -25329, -25832, -26319, -26790,
    -27245, -27683, -28105, -28510, -28898, -29268, -29621, -29956,
    -30273, -30571, -30852, -31113, -31356, -31580, -31785, -31971,
    -32137, -32285, -32412, -32521, -32609, -32678, -32728, -32757,
    -32767, -32757, -32728, -32678, -32609, -32521, -32412, -32285,
    -32137, -31971, -31785, -31580, -31356, -31113, -30852, -30571,
    -30273, -29956, -29621, -29268, -28898, -28510, -28105, -27683,
    -27245, -26790, -26319, -25832, -25329, -24811, -24279, -23731,
    -23170, -22594, -22005, -21403, -20787, -20159, -19519, -18868,
    -18204, -17530, -16846, -16151, -15446, -14732, -14010, -13279,
    -12539, -11793, -11039, -10278,  -9512,  -8739,  -7962,  -7179,
     -6393,  -5602,  -4808,  -4011,  -3212,  -2410,  -1608,   -804,
};

static inline int32_t sin_q15(uint32_t a16) { return sin_tab[(a16 >> 8) & 0xFFu]; }
static inline int32_t cos_q15(uint32_t a16) { return sin_tab[((a16 + 16384u) >> 8) & 0xFFu]; }

/* ---- state shared with the ISR ---- */
enum arm_state { ARM_OFF = 0, ARM_OFFSET, ARM_RUN };

static volatile uint8_t s_arm;
static volatile int32_t s_vq;          /* applied Vq (ramped), -1023..1023 scale */
static volatile uint8_t s_hall_fault_req;
static uint32_t s_prev_hall;
static uint32_t s_hall_bad_isr;
static uint32_t s_ms;

/* ---- PWM hardware ---- */

static void pwm_write_t(int32_t ta, int32_t tb, int32_t tc)
{
    MCPWM_TH00 = (uint32_t)(-ta);
    MCPWM_TH01 = (uint32_t)ta;
    MCPWM_TH10 = (uint32_t)(-tb);
    MCPWM_TH11 = (uint32_t)tb;
    MCPWM_TH20 = (uint32_t)(-tc);
    MCPWM_TH21 = (uint32_t)tc;
}

static void pwm_init(void)
{
    MCPWM_PRT = 0xDEAD;
    MCPWM_TCLK = 0;                         /* stopped while configuring */
    MCPWM_TH = PWM_TH;
    MCPWM_TMR0 = 0;
    MCPWM_TMR1 = 0;
    MCPWM_TMR2 = ADC_TRIG_CNT;              /* ADC trigger (adc.c) */
    MCPWM_TMR3 = 0;
    MCPWM_IO01 = 0x4040;                    /* CH0/CH1: P/N swapped, complementary (stock) */
    MCPWM_IO23 = 0x0040;                    /* CH2 the same; CH3 unused */
    MCPWM_FAIL = 0;                         /* no fail inputs yet (F5), MOE=0, defaults low */
    MCPWM_SDCFG = 0x10;                     /* shadows load at T0 (stock) */
    MCPWM_DTH00 = DEADTIME;
    MCPWM_DTH01 = DEADTIME;
    MCPWM_DTH10 = DEADTIME;
    MCPWM_DTH11 = DEADTIME;
    MCPWM_DTH20 = DEADTIME;
    MCPWM_DTH21 = DEADTIME;
    pwm_write_t(0, 0, 0);
    MCPWM_EIE = 0;
    MCPWM_EIF = 0xFFFF;
    MCPWM_IF = 0xFFFF;
    MCPWM_IE = MCPWM_IF_T1;                 /* T1 (counter == 0), once per period (stock) */
    MCPWM_UPDATE = 0xFFFF;
    MCPWM_UPDATE = 0;
    MCPWM_TCLK = 0x500C;                    /* stock */
    MCPWM_PRT = 0xCAFE;

    NVIC_SetPriority(MCPWM_IRQn, 0);
    NVIC_EnableIRQ(MCPWM_IRQn);
}

static void outputs_enable(void)
{
    for (uint32_t pin = 4; pin <= 9; pin++) {
        GPIO_PinAFConfig(PWM_PORT, pin, AF3_MCPWM);
    }
    MCPWM_PRT = 0xDEAD;
    MCPWM_FAIL |= MCPWM_MOE;
    MCPWM_PRT = 0xCAFE;
}

static void outputs_disable(void)
{
    s_arm = ARM_OFF;
    board_outputs_off();
    for (uint32_t pin = 4; pin <= 9; pin++) {
        GPIO_PinAFConfig(PWM_PORT, pin, AF0_GPIO);
    }
    s_vq = 0;
    g_mstat.mode = MOTOR_IDLE;
    g_mstat.vq_applied = 0;
}

void motor_init(void)
{
    outputs_disable();
    pwm_init();
    g_mstat.hall = board_hall();
    s_prev_hall = g_mstat.hall;
}

/* SVPWM from (Valpha, Vbeta) in Vq units (1023 = full linear modulation).
 * Centre-aligned SVPWM == sine + min/max (zero-sequence) injection; scaled so that
 * a 1023-magnitude vector just reaches t = 0 / 3072 like the stock routine. */
static void svpwm(int32_t valpha, int32_t vbeta)
{
    /* inverse Clarke (A on the alpha axis): vb,c = (-Va +- sqrt(3) Vb) / 2;
     * 56756 = sqrt(3) in Q15 */
    int32_t va = valpha;
    int32_t vb = (-valpha + ((vbeta * 56756) >> 15)) / 2;
    int32_t vc = (-valpha - ((vbeta * 56756) >> 15)) / 2;
    int32_t vmax = va > vb ? (va > vc ? va : vc) : (vb > vc ? vb : vc);
    int32_t vmin = va < vb ? (va < vc ? va : vc) : (vb < vc ? vb : vc);
    int32_t vofs = (vmax + vmin) / 2;

    int32_t t[3] = {va - vofs, vb - vofs, vc - vofs};
    for (int i = 0; i < 3; i++) {
        /* |v| max after injection = 1023*sqrt(3)/2 = 886 -> 1536 counts: k = 1536/886 */
        int32_t x = PWM_HALF + (t[i] * 1774) / 1023;
        if (x < 0) x = 0;
        if (x > PWM_T_MAX) x = PWM_T_MAX;
        t[i] = x;
    }
    pwm_write_t(t[0], t[1], t[2]);
}

/* ---- 15.625 kHz ISR ---- */

void MCPWM_IRQHandler(void)
{
    MCPWM_IF = MCPWM_IF_T1;
    g_mstat.isr_count++;

    uint32_t h = board_hall();
    if (h != s_prev_hall) {
        if (s_arm == ARM_RUN) {
            uint32_t i = g_mstat.log_idx;
            g_mstat.log[i % MOTOR_LOG_LEN] = ((s_ms & 0xFFFFu) << 16) | (s_prev_hall << 8) | h;
            g_mstat.log_idx = i + 1;
            g_mstat.hall_edges++;
        }
        s_prev_hall = h;
        g_mstat.hall = h;
    }

    if (s_arm == ARM_OFF) {
        return;
    }
    if (s_arm == ARM_OFFSET) {
        pwm_write_t(0, 0, 0); /* stock offset measurement: TH=0, low sides on */
        return;
    }

    uint32_t sector = hall_to_sector[h & 7u];
    if (sector == 0) {
        if (++s_hall_bad_isr > 20) { /* stock: 20 ISRs of code 0/7 -> hall fault */
            s_hall_fault_req = 1;
        }
        return; /* keep the previous duties */
    }
    s_hall_bad_isr = 0;

    uint32_t theta = (sector_centre[sector] + LOWSPEED_OFFSET) & 0xFFFFu;
    g_mstat.angle = theta;

    /* stock inverse Park with Vd = 0: Valpha = -Vq sin, Vbeta = Vq cos */
    int32_t vq = s_vq;
    int32_t valpha = -((vq * sin_q15(theta)) >> 15);
    int32_t vbeta = (vq * cos_q15(theta)) >> 15;
    svpwm(valpha, vbeta);
}

/* ---- 1 ms supervisor ---- */

static uint32_t s_last_ka_val, s_last_ka_ms;
static int32_t s_vq_target;
static uint32_t s_offset_ms;
static int32_t s_acc_a, s_acc_b, s_acc_bus;
static uint32_t s_oc_count;
static uint32_t s_edges_window_start, s_edges_at_window;

static void fault(uint32_t f)
{
    g_mstat.faults |= f;
    outputs_disable();
}

static void apply_cmd(void)
{
    g_mstat.cmd_seq_seen = g_mcmd.seq;

    if (g_mcmd.clear_faults == 1) {
        g_mcmd.clear_faults = 0;
        g_mstat.faults = 0;
    }
    if (g_mcmd.magic != MOTOR_CMD_MAGIC || g_mcmd.mode > MOTOR_DRIVE ||
        g_mcmd.vq > MOTOR_VQ_MAX || g_mcmd.vq < -MOTOR_VQ_MAX) {
        fault(MF_BAD_CMD);
        return;
    }
    if (g_mcmd.mode == MOTOR_IDLE) {
        outputs_disable();
        return;
    }
    if (g_mstat.faults) {
        return; /* latched: stay off until cleared */
    }

    s_vq_target = g_mcmd.vq;
    if (s_arm == ARM_OFF) {
        s_hall_bad_isr = 0;
        s_hall_fault_req = 0;
        s_vq = 0;
        g_mstat.vq_applied = 0;
        g_mstat.ibus_peak = 0;
        g_mstat.hall_edges = 0;
        s_offset_ms = 0;
        s_acc_a = s_acc_b = s_acc_bus = 0;
        s_oc_count = 0;
        s_arm = ARM_OFFSET;
        outputs_enable();
    }
    g_mstat.mode = MOTOR_DRIVE;
}

void motor_tick_1ms(const int16_t *adc)
{
    s_ms++;

    if (g_mcmd.keepalive != s_last_ka_val) {
        s_last_ka_val = g_mcmd.keepalive;
        s_last_ka_ms = s_ms;
    }
    if (g_mcmd.seq != g_mstat.cmd_seq_seen) {
        s_last_ka_ms = s_ms;
        apply_cmd();
    }
    if (s_arm == ARM_OFF) {
        return;
    }
    if (s_ms - s_last_ka_ms > MOTOR_KEEPALIVE_MS) {
        fault(MF_TIMEOUT);
        return;
    }
    if (adc == 0) {
        fault(MF_ADC);
        return;
    }
    if (adc[ADC_VBAT] < MOTOR_VBAT_MIN_COUNTS) {
        fault(MF_UNDERVOLT);
        return;
    }
    if (adc[ADC_VBAT] > MOTOR_VBAT_MAX_COUNTS) {
        fault(MF_OVERVOLT);
        return;
    }

    if (s_arm == ARM_OFFSET) {
        /* stock: TH=0, wait a few periods, average 16 samples; we settle 20 ms, average 32 */
        s_offset_ms++;
        if (s_offset_ms > 20) {
            s_acc_a += adc[ADC_IA];
            s_acc_b += adc[ADC_IB];
            s_acc_bus += adc[ADC_IBUS];
        }
        if (s_offset_ms == 52) {
            g_mstat.ia_offset = (int16_t)(s_acc_a / 32);
            g_mstat.ib_offset = (int16_t)(s_acc_b / 32);
            g_mstat.ibus_offset = (int16_t)(s_acc_bus / 32);
            s_edges_window_start = s_ms;
            s_edges_at_window = g_mstat.hall_edges;
            s_arm = ARM_RUN;
        }
        return;
    }

    /* currents: phase amps logged only (stock doesn't use them at low speed);
     * bus current (RC-filtered, so ~average) is the protection, as in stock. */
    g_mstat.ia = (int16_t)(adc[ADC_IA] - g_mstat.ia_offset);
    g_mstat.ib = (int16_t)(adc[ADC_IB] - g_mstat.ib_offset);
    int16_t ibus = (int16_t)(adc[ADC_IBUS] - g_mstat.ibus_offset);
    g_mstat.ibus = ibus;
    if (ibus > g_mstat.ibus_peak) {
        g_mstat.ibus_peak = ibus;
    }
    if (ibus > MOTOR_IBUS_LIMIT_COUNTS) {
        if (++s_oc_count >= MOTOR_OC_CONFIRM_MS) {
            fault(MF_OVERCURRENT);
            return;
        }
    } else {
        s_oc_count = 0;
    }

    if (s_hall_fault_req) {
        fault(MF_HALL);
        return;
    }

    if (s_ms - s_edges_window_start >= 1000) {
        g_mstat.edges_last_s = g_mstat.hall_edges - s_edges_at_window;
        s_edges_at_window = g_mstat.hall_edges;
        s_edges_window_start = s_ms;
        if (g_mstat.edges_last_s > MOTOR_HALL_EDGES_MAX_PER_S) {
            fault(MF_OVERSPEED);
            return;
        }
    }

    /* Vq ramp */
    int32_t v = g_mstat.vq_applied;
    if (v < s_vq_target) {
        v += MOTOR_VQ_RAMP_PER_MS;
        if (v > s_vq_target) v = s_vq_target;
    } else if (v > s_vq_target) {
        v -= MOTOR_VQ_RAMP_PER_MS;
        if (v < s_vq_target) v = s_vq_target;
    }
    g_mstat.vq_applied = v;
    s_vq = v;
}
