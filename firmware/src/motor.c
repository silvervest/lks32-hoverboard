/* Motor drive, phase F3. See motor.h. */
#include "motor.h"

#include "adc.h"
#include "angle.h"
#include "board.h"
#include "lks32mc08x.h"
#include "lks32mc08x_gpio.h"

/* ---- PWM timing ---- */
#define PWM_TH        3072   /* centre-aligned, counter -TH..+TH -> 15.625 kHz at 96 MHz */
#define PWM_HALF      1536   /* t for 50 % duty */
#define PWM_T_MAX     2736   /* above this the low sides aren't on long enough around the ADC trigger */
#define ADC_TRIG_CNT  0xF460u /* TMR2 = -2976: 1 us after the valley */
#define DEADTIME      115    /* 1.2 us */

#define MCPWM_MOE     (1u << 6)
#define MCPWM_IF_T1   (1u << 1)

/* current-sample limits */
#define RAW_I_MAX     2000   /* raw Ia/Ib must be below this (not saturated) for the Id loop */
#define VMAG2_MAX     0xFF801 /* 1023^2: |(Vd, Vq)| limit */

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
static volatile uint8_t s_no_id_loop;  /* MOTOR_FLAG_NO_ID_LOOP */
static uint32_t s_ms;

/* Id loop state */
static int16_t s_id;
static int16_t s_id_int;      /* integrator */
static int16_t s_vd;
static int32_t s_sin, s_cos;  /* of the angle used for the last PWM update */
static uint8_t s_sample_valid;/* low sides of A and B on at the next sample */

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
    MCPWM_IO01 = 0x4040;                    /* CH0/CH1: P/N swapped, complementary */
    MCPWM_IO23 = 0x0040;                    /* CH2 the same; CH3 unused */
    MCPWM_FAIL = 0;                         /* no fail inputs yet (F5), MOE=0, defaults low */
    MCPWM_SDCFG = 0x10;                     /* shadows load at T0 */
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
    MCPWM_IE = MCPWM_IF_T1;                 /* T1 (counter == 0), once per period */
    MCPWM_UPDATE = 0xFFFF;
    MCPWM_UPDATE = 0;
    MCPWM_TCLK = 0x500C;                    /* run */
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
    angle_init(g_mstat.hall);
}

/* SVPWM from (Valpha, Vbeta) in Vq units (1023 = full linear modulation).
 * Centre-aligned SVPWM == sine + min/max (zero-sequence) injection; scaled so that
 * a 1023-magnitude vector just reaches t = 0 / 3072. */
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
    /* the next current sample is usable only if A and B are below the limit */
    s_sample_valid = (t[0] < PWM_T_MAX) && (t[1] < PWM_T_MAX);
}

/* ---- Id loop ---- */

static uint32_t isqrt(uint32_t x) /* floor(sqrt(x)) */
{
    uint32_t r = 0, bit = 1u << 30;
    while (bit > x) bit >>= 2;
    while (bit) {
        if (x >= r + bit) {
            x -= r + bit;
            r = (r >> 1) + bit;
        } else {
            r >>= 1;
        }
        bit >>= 2;
    }
    return r;
}

static void id_pi_reset(void)
{
    s_id_int = 0;
    s_id = 0;
    s_vd = 0;
}

/* Clarke, Park (d axis only) and a PI driving Id to 0: proportional e/4 plus an
 * integrator stepping +-1 per period, output /8 as Vd. ia, ib are offset - raw.
 * Returns vq limited so |(Vd, Vq)| <= 1023. */
static int32_t id_pi(int32_t ia, int32_t ib, int32_t vq)
{
    int16_t i_alpha = (int16_t)ia;
    int16_t i_beta = (int16_t)((0x49E7 * (ib * 2 + ia)) >> 15);
    s_id = (int16_t)((s_cos * i_alpha + s_sin * i_beta) >> 15);

    int16_t e = (int16_t)-s_id;
    int16_t p = (int16_t)(e >> 2);
    s_id_int = (int16_t)(s_id_int + (e > 0 ? 1 : (e < 0 ? -1 : 0)));
    int16_t u = (int16_t)(p + s_id_int);
    if (u < -0x4000) {
        u = -0x4000;
        s_id_int = -0x4000;
    } else if (u > 0x4000) {
        u = 0x4000;
        s_id_int = 0x4000;
    }
    s_vd = (int16_t)(u >> 3);

    int32_t r = VMAG2_MAX - (int32_t)s_vd * s_vd;
    r = (r < 1) ? 0 : (int32_t)isqrt((uint32_t)r);
    if (r < vq) {
        vq = r;
    } else if (vq < -r) {
        vq = -r;
    }
    return vq;
}

/* ---- 15.625 kHz ISR ---- */

void MCPWM_IRQHandler(void)
{
    MCPWM_IF = MCPWM_IF_T1;
    g_mstat.isr_count++;

    /* this period's phase-current sample (taken 1 us after the valley, long done) */
    volatile uint32_t *dat = (volatile uint32_t *)ADC0_BASE;
    int32_t raw_a = (int16_t)(dat[ADC_IA] & 0xFFFFu) >> 4;
    int32_t raw_b = (int16_t)(dat[ADC_IB] & 0xFFFFu) >> 4;

    /* hall + angle every period, running or not */
    uint32_t h = board_hall();
    uint32_t theta = angle_update(h);
    if (g_ang.edge) {
        if (s_arm == ARM_RUN) {
            uint32_t i = g_mstat.log_idx;
            g_mstat.log[i % MOTOR_LOG_LEN] =
                ((s_ms & 0xFFFFu) << 16) | ((uint32_t)g_ang.hall_prev << 8) | h;
            g_mstat.log_idx = i + 1;
            g_mstat.hall_edges++;
        }
    }
    g_mstat.hall = h;
    g_mstat.angle = theta;

    if (s_arm == ARM_OFF) {
        return;
    }
    if (s_arm == ARM_OFFSET) {
        pwm_write_t(0, 0, 0); /* offset measurement: TH=0, low sides on */
        s_sample_valid = 1;
        id_pi_reset();
        return;
    }
    if (g_ang.hall_bad) {
        s_hall_fault_req = 1; /* code 0/7 for 20 periods while running */
        board_outputs_off();
        return;
    }

    int32_t vq = s_vq;
    if (!g_ang.low && !s_no_id_loop) {
        if (raw_a < RAW_I_MAX && raw_b < RAW_I_MAX && s_sample_valid) {
            vq = id_pi(g_mstat.ia_offset - raw_a, g_mstat.ib_offset - raw_b, vq);
        }
    } else {
        id_pi_reset();
    }

    /* inverse Park, + Vq = forward */
    s_sin = sin_q15(theta);
    s_cos = cos_q15(theta);
    int32_t vd = s_vd;
    int32_t valpha = (vd * s_cos - vq * s_sin) >> 15;
    int32_t vbeta = (vd * s_sin + vq * s_cos) >> 15;
    svpwm(valpha, vbeta);
}

/* ---- 1 ms supervisor ---- */

static uint32_t s_last_ka_val, s_last_ka_ms;
static int32_t s_vq_target;
static uint32_t s_offset_ms;
static int32_t s_acc_a, s_acc_b, s_acc_bus;
static uint32_t s_oc_count;
static uint32_t s_edges_window_start, s_edges_at_window;

#if BOARD_ROLE_SLAVE
static uint32_t s_supply_high_ms; /* consecutive ms the supervisor reads high */
#else
static int32_t s_vbat;            /* latest battery reading, counts */
#endif

/* speed loop (ours) */
static uint32_t s_mode;
static int32_t s_rpm_target, s_kp_x10, s_ki, s_ff;
static int32_t s_spd_int; /* integrator, milli-Vq */
static uint32_t s_last_nonzero_ms; /* last ms with a non-zero speed target */
static int32_t s_hold_pos;         /* MOTOR_HOLD: odometer value to hold */

/* MOTOR_HOLD: Vq back towards s_hold_pos, with a +-1 edge dead band and damping. */
static int32_t hold_vq(int32_t meas_x10)
{
    int32_t err = s_hold_pos - g_ang.odom;   /* edges, + = pushed backwards */
    int32_t e = 0;
    if (err > 1) e = err - 1;
    if (err < -1) e = err + 1;
    int32_t vq = e * MOTOR_HOLD_KP - (meas_x10 * MOTOR_HOLD_KD_X100) / 100;
    if (vq > MOTOR_HOLD_VQ_MAX) vq = MOTOR_HOLD_VQ_MAX;
    if (vq < -MOTOR_HOLD_VQ_MAX) vq = -MOTOR_HOLD_VQ_MAX;
    return vq;
}

/* Wheel speed in 0.1 rpm from the electrical period; once the time since the
 * last edge exceeds the average edge interval, use that instead so the reading
 * decays when the wheel slows or stops. */
static int32_t speed_x10(void)
{
    uint32_t cnt = g_ang.cnt, per = g_ang.per;
    if (cnt >= ANG_CNT_STOP) {
        return 0;
    }
    if (cnt * 6u > per) {
        per = cnt * 6u;
    }
    if (per == 0) {
        return 0;
    }
    int32_t r = MOTOR_RPM_X10_FROM_PER(per);
    return g_ang.dir ? r : -r;
}

static int32_t speed_pi(int32_t target, int32_t meas)
{
    if (target == 0 && meas == 0) {
        s_spd_int = 0;
        return 0;
    }
    int32_t err = target - meas;                       /* 0.1 rpm */
    /* feed-forward: static (friction) + back-EMF that grows with speed */
    int32_t ff = target > 0 ? s_ff : (target < 0 ? -s_ff : 0);
    ff += (target * MOTOR_KV_FF_X1000) / 10000;        /* target is 0.1 rpm */
    /* gain schedule: gentler at low speed, where the reading lags more */
    int32_t sched = target < 0 ? -target : target;
    if (sched > MOTOR_GAIN_SCHED_X10) sched = MOTOR_GAIN_SCHED_X10;
    if (sched < MOTOR_GAIN_SCHED_MIN_X10) sched = MOTOR_GAIN_SCHED_MIN_X10;
    int32_t p = (s_kp_x10 * err * sched) / (100 * MOTOR_GAIN_SCHED_X10);   /* Vq */
    int32_t i = s_spd_int + (s_ki * err * sched) / (10 * MOTOR_GAIN_SCHED_X10); /* milli-Vq per ms */
    const int32_t imax = MOTOR_VQ_MAX * 1000;
    if (i > imax) i = imax;
    if (i < -imax) i = -imax;

    int32_t out = ff + p + i / 1000;
    if (out > MOTOR_VQ_MAX) {
        out = MOTOR_VQ_MAX;
        if (err < 0) s_spd_int = i;  /* integrate only towards unsaturating */
    } else if (out < -MOTOR_VQ_MAX) {
        out = -MOTOR_VQ_MAX;
        if (err > 0) s_spd_int = i;
    } else {
        s_spd_int = i;
    }
    return out;
}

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
    uint32_t mode = g_mcmd.mode;
    int32_t vq = g_mcmd.vq, rpm = g_mcmd.rpm_x10;
    int32_t kp = g_mcmd.kp_x10, ki = g_mcmd.ki, ff = g_mcmd.ff_vq;
    if (g_mcmd.magic != MOTOR_CMD_MAGIC || mode > MOTOR_HOLD ||
        vq > MOTOR_VQ_MAX || vq < -MOTOR_VQ_MAX ||
        rpm > MOTOR_RPM_X10_MAX || rpm < -MOTOR_RPM_X10_MAX ||
        kp < 0 || kp > MOTOR_GAIN_MAX || ki < 0 || ki > MOTOR_GAIN_MAX ||
        ff < 0 || ff > MOTOR_VQ_MAX) {
        fault(MF_BAD_CMD);
        return;
    }
    if (mode == MOTOR_IDLE) {
        outputs_disable();
        return;
    }
    if (g_mstat.faults) {
        return; /* latched: stay off until cleared */
    }

    s_no_id_loop = (g_mcmd.flags & MOTOR_FLAG_NO_ID_LOOP) ? 1 : 0;
    s_rpm_target = rpm;
    s_kp_x10 = kp;
    s_ki = ki;
    s_ff = ff;
    if (mode == MOTOR_SPEED && s_mode != MOTOR_SPEED) {
        /* bumpless: start the integrator at the Vq already applied */
        int32_t ffs = rpm > 0 ? ff : (rpm < 0 ? -ff : 0);
        s_spd_int = (g_mstat.vq_applied - ffs) * 1000;
    }
    if (mode == MOTOR_HOLD && (s_mode != MOTOR_HOLD || s_arm == ARM_OFF)) {
        /* hold here: also re-taken after the outputs were off, since the wheel
         * may have been moved while it was released */
        s_hold_pos = g_ang.odom;
    }
    s_mode = mode;
    if (mode == MOTOR_DRIVE) {
        s_vq_target = vq;
    }

    if (s_arm == ARM_OFF) {
        s_hall_fault_req = 0;
        s_vq = 0;
        s_vq_target = (mode == MOTOR_DRIVE) ? vq : 0;
        s_spd_int = 0;
        g_mstat.vq_applied = 0;
        g_mstat.ibus_peak = 0;
        g_mstat.hall_edges = 0;
        g_mstat.edges_last_s = 0;
        s_offset_ms = 0;
        s_acc_a = s_acc_b = s_acc_bus = 0;
        s_oc_count = 0;
        s_arm = ARM_OFFSET;
        outputs_enable();
    }
    g_mstat.mode = mode;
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

    /* estimator diagnostics, also while idle (e.g. wheel turned by hand) */
    int32_t rpm = speed_x10();
    g_mstat.rpm_x10 = rpm;
    g_mstat.odom = g_ang.odom;
    g_mstat.bad_steps = g_ang.bad_steps;
    g_mstat.per = g_ang.per;
    g_mstat.step = g_ang.step;
    g_mstat.low = g_ang.low;
    g_mstat.dir = g_ang.dir;
    g_mstat.nsame = g_ang.nsame;
    g_mstat.full = g_ang.full;
    g_mstat.vd = s_vd;
    g_mstat.id = s_id;
#if BOARD_ROLE_SLAVE
    if (board_supply_fault()) {
        if (s_supply_high_ms < MOTOR_SUPPLY_FAULT_MS) s_supply_high_ms++;
    } else {
        s_supply_high_ms = 0;
    }
#else
    if (adc) {
        s_vbat = adc[ADC_VBAT];
    }
#endif

    if (s_arm == ARM_OFF) {
        s_mode = MOTOR_IDLE;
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
#if BOARD_ROLE_SLAVE
    /* No battery sense here: the master measures the pack, and the host stops
     * both wheels on a master voltage fault. */
    if (s_supply_high_ms >= MOTOR_SUPPLY_FAULT_MS) {
        fault(MF_SUPPLY);
        return;
    }
#else
    if (adc[ADC_VBAT] < MOTOR_VBAT_MIN_COUNTS) {
        fault(MF_UNDERVOLT);
        return;
    }
    if (adc[ADC_VBAT] > MOTOR_VBAT_MAX_COUNTS) {
        fault(MF_OVERVOLT);
        return;
    }
#endif

    if (s_arm == ARM_OFFSET) {
        /* TH=0 (low sides on): settle 20 ms, then average 32 samples */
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

    /* currents: phase amps logged here (the Id loop reads them in the ISR);
     * bus current (RC-filtered, so ~average) is the protection. */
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

    if (s_mode == MOTOR_SPEED) {
        if (s_rpm_target != 0) {
            s_last_nonzero_ms = s_ms;
        }
        if (s_rpm_target == 0 && s_ms - s_last_nonzero_ms >= MOTOR_STOP_ACTIVE_MS) {
            /* Dynamic brake: zero voltage with the outputs on shorts the windings,
             * so the wheel resists motion in proportion to its speed. The speed loop
             * isn't used here: at zero target it alternated between pushing back and
             * letting go as the speed reading dropped to zero between slow edges. */
            s_vq_target = 0;
            s_spd_int = 0;
        } else {
            /* driving, or the first MOTOR_STOP_ACTIVE_MS of a stop: actively */
            s_vq_target = speed_pi(s_rpm_target, rpm);
        }
    } else if (s_mode == MOTOR_HOLD) {
        s_spd_int = 0;
        s_vq_target = hold_vq(rpm);
    }
    g_mstat.vq_cmd = s_vq_target;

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

/* ---- host interface ---- */

void motor_request_speed(int32_t rpm_x10, int clear_faults)
{
    if (rpm_x10 > MOTOR_RPM_X10_MAX) rpm_x10 = MOTOR_RPM_X10_MAX;
    if (rpm_x10 < -MOTOR_RPM_X10_MAX) rpm_x10 = -MOTOR_RPM_X10_MAX;

    g_mcmd.magic = MOTOR_CMD_MAGIC;
    g_mcmd.mode = MOTOR_SPEED;
    g_mcmd.vq = 0;
    g_mcmd.rpm_x10 = rpm_x10;
    g_mcmd.kp_x10 = MOTOR_KP_X10_DEFAULT;
    g_mcmd.ki = MOTOR_KI_DEFAULT;
    g_mcmd.ff_vq = MOTOR_FF_DEFAULT;
    g_mcmd.flags = 0;
    g_mcmd.clear_faults = clear_faults ? 1u : 0u;
    g_mcmd.keepalive++;
    g_mcmd.seq++;
}

void motor_request_hold(int clear_faults)
{
    g_mcmd.magic = MOTOR_CMD_MAGIC;
    g_mcmd.mode = MOTOR_HOLD;
    g_mcmd.vq = 0;
    g_mcmd.rpm_x10 = 0;
    g_mcmd.kp_x10 = MOTOR_KP_X10_DEFAULT;
    g_mcmd.ki = MOTOR_KI_DEFAULT;
    g_mcmd.ff_vq = MOTOR_FF_DEFAULT;
    g_mcmd.flags = 0;
    g_mcmd.clear_faults = clear_faults ? 1u : 0u;
    g_mcmd.keepalive++;
    g_mcmd.seq++;
}

void motor_request_release(int clear_faults)
{
    g_mcmd.magic = MOTOR_CMD_MAGIC;
    g_mcmd.mode = MOTOR_IDLE;
    g_mcmd.vq = 0;
    g_mcmd.rpm_x10 = 0;
    g_mcmd.kp_x10 = MOTOR_KP_X10_DEFAULT;
    g_mcmd.ki = MOTOR_KI_DEFAULT;
    g_mcmd.ff_vq = MOTOR_FF_DEFAULT;
    g_mcmd.flags = 0;
    g_mcmd.clear_faults = clear_faults ? 1u : 0u;
    g_mcmd.keepalive++;
    g_mcmd.seq++;
}

int32_t motor_vbat_counts(void)
{
#if BOARD_ROLE_SLAVE
    return 0;
#else
    return s_vbat;
#endif
}
