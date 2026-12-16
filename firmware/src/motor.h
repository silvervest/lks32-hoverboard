/* Motor drive, phase F3: hall-interpolated sinusoidal drive with an Id loop, speed
 * control and odometry, with bench safety limits on top.
 *
 *   rotor angle: interpolated between hall edges (angle.c)
 *   Vd: Id PI (drives Id to 0) above the low-speed threshold, 0 below it
 *   Vq: commanded directly (MOTOR_DRIVE) or by the speed PI (MOTOR_SPEED),
 *       -1023..+1023 where 1023 = full linear modulation
 *   inverse Park -> centre-aligned SVPWM -> TH = -t / +t around 1536
 *   1.2 us dead time, 15.625 kHz, phase currents sampled at the valley
 *
 * The host drives this through g_mcmd (written over SWD) and reads g_mstat.
 * Every limit below is enforced in firmware regardless of what the host asks. */
#ifndef MOTOR_H
#define MOTOR_H

#include <stdint.h>

/* ---- hard limits (compile time) ---- */
#define MOTOR_VQ_MAX               250   /* of 1023: no-load ~160 rpm at 24 V */
#define MOTOR_VQ_RAMP_PER_MS       1     /* Vq slew limit */
#define MOTOR_KEEPALIVE_MS         300
#define MOTOR_HALL_EDGES_MAX_PER_S 240   /* 160 rpm wheel at 90 edges/rev */
#define MOTOR_RPM_X10_MAX          1500  /* speed command limit, 0.1 rpm units */
#define MOTOR_GAIN_MAX             1000  /* sanity limit on the speed-loop parameters */
#define MOTOR_IBUS_LIMIT_COUNTS    51    /* ~1.5 A average bus current (~34 counts/A) */
#define MOTOR_OC_CONFIRM_MS        5
#define MOTOR_VBAT_MIN_COUNTS      477   /* 17.5 V (master only: the slave has no battery sense) */
#define MOTOR_VBAT_MAX_COUNTS      816   /* 30.0 V */
#define MOTOR_SUPPLY_FAULT_MS      8     /* slave: supervisor high this long -> fault */

/* Default speed-loop gains for host speed requests (bench-tuned in F3, no load). */
#define MOTOR_KP_X10_DEFAULT       20
#define MOTOR_KI_DEFAULT           20
#define MOTOR_FF_DEFAULT           50
/* Speed feed-forward: Vq per rpm of target (x1000). From the no-load bench sweep,
 * steady Vq = ~52 + 1.25 * rpm (5..28 rpm at 24 V); the static part is ff_vq. */
#define MOTOR_KV_FF_X1000          1250
/* Below this target speed the PI gains scale down in proportion to the target
 * (floor at MOTOR_GAIN_SCHED_MIN_X10): the speed reading comes from hall-edge
 * timing and lags more the slower the wheel turns. 0.1 rpm units. */
#define MOTOR_GAIN_SCHED_X10       300
#define MOTOR_GAIN_SCHED_MIN_X10   50
/* Zero speed target: the speed loop stops the wheel actively for this long after
 * the last non-zero target, then the drive holds Vq = 0 (dynamic brake). */
#define MOTOR_STOP_ACTIVE_MS       500
/* Active hold (MOTOR_HOLD): Vq pushes the wheel back towards the position where the
 * hold started. Error is in hall edges (90/rev, ~7 mm at the 203 mm tyre); +-1 edge
 * is a dead band so it doesn't chatter on an edge. The board measures only bus
 * current, which stays small at standstill whatever the winding current, so the
 * hold is bounded by a hard Vq cap instead. */
#define MOTOR_HOLD_KP              15    /* Vq per edge of error beyond the dead band */
#define MOTOR_HOLD_KD_X100         20    /* Vq per 0.1 rpm of speed, x100 (damping) */
#define MOTOR_HOLD_VQ_MAX          60    /* of 1023: ~1.4 V at 24 V */

/* Wheel: the 160 mm hub motor wears a printed tyre sized to the mower's stock
 * 8" (203 mm) rear wheels, so the cutting-height geometry is unchanged.
 * 90 hall edges per turn -> 141 edges per metre. Re-measure the rolled
 * circumference once the tyre is printed (same figure in tools/lksmotor.py
 * and tools/lksvesc.py). */
#define MOTOR_WHEEL_DIAMETER_MM    203
#define MOTOR_POLE_PAIRS           15

/* Wheel speed from the electrical period (PWM periods of 64 us, 15 pole pairs):
 * rpm = 60 / (per * 64e-6 * 15) = 62500 / per */
#define MOTOR_RPM_X10_FROM_PER(p)  (625000 / (int32_t)(p))
#define MOTOR_EDGES_PER_REV        90

#define MOTOR_CMD_MAGIC 0x4D434D44u /* "MCMD" */

enum motor_mode {
    MOTOR_IDLE = 0,
    MOTOR_DRIVE = 1,   /* open loop: Vq from the command */
    MOTOR_SPEED = 2,   /* closed loop: Vq from the speed PI */
    MOTOR_HOLD = 3,    /* active hold at the position where the hold started */
};

/* cmd.flags */
#define MOTOR_FLAG_NO_ID_LOOP (1u << 0) /* bench: keep Vd = 0 at speed */

enum motor_fault {
    MF_TIMEOUT     = 1u << 0,
    MF_OVERCURRENT = 1u << 1,
    MF_UNDERVOLT   = 1u << 2,
    MF_OVERVOLT    = 1u << 3,
    MF_HALL        = 1u << 4,
    MF_OVERSPEED   = 1u << 5,
    MF_BAD_CMD     = 1u << 6,
    MF_ADC         = 1u << 8,
    MF_SUPPLY      = 1u << 9,  /* slave: supply supervisor reports low supply */
};

/* Written by the host. A new command takes effect when seq changes. */
struct motor_cmd {
    uint32_t magic;          /* must be MOTOR_CMD_MAGIC */
    uint32_t seq;            /* bump to submit a new command */
    uint32_t keepalive;      /* bump at least every 100 ms while driving */
    uint32_t mode;           /* enum motor_mode */
    int32_t vq;              /* MOTOR_DRIVE: -MOTOR_VQ_MAX..+MOTOR_VQ_MAX; sign = direction */
    uint32_t clear_faults;   /* 1 with a seq bump clears latched faults */
    int32_t rpm_x10;         /* MOTOR_SPEED: target wheel speed, 0.1 rpm, + = forward */
    int32_t kp_x10;          /* speed PI: Vq per rpm, x10 */
    int32_t ki;              /* speed PI: Vq per rpm per second */
    int32_t ff_vq;           /* speed PI: static feed-forward (dead-band), Vq */
    uint32_t flags;          /* MOTOR_FLAG_* */
};

#define MOTOR_LOG_LEN 64

struct motor_status {
    uint32_t mode;           /* applied mode */
    uint32_t faults;         /* latched */
    uint32_t cmd_seq_seen;
    int32_t vq_applied;      /* after ramp */
    uint32_t angle;          /* modulation angle (u16) */
    uint32_t hall;
    uint32_t hall_edges;     /* since arm */
    uint32_t edges_last_s;   /* hall edges in the last 1 s window */
    int16_t ia_offset, ib_offset, ibus_offset, pad;
    int16_t ia, ib, ibus;    /* latest, offset removed (counts) */
    int16_t ibus_peak;       /* max ibus since arm (counts) */
    uint32_t isr_count;
    /* F3 */
    int32_t rpm_x10;         /* measured wheel speed, + = forward */
    int32_t odom;            /* signed hall edges since boot, + = forward */
    int32_t vq_cmd;          /* Vq requested by the command or the speed PI (before ramp) */
    int16_t vd, id;          /* Id loop output and input (Vd units, current counts) */
    uint16_t per, step;      /* angle estimator: electrical period, accumulator step */
    uint8_t low, dir, nsame, full; /* angle estimator flags (angle.h) */
    uint32_t bad_steps;      /* hall edges that skipped a sector */
    uint32_t log_idx;        /* entries written to log */
    uint32_t log[MOTOR_LOG_LEN]; /* hall change: (ms & 0xFFFF) << 16 | prev << 8 | new */
};

extern volatile struct motor_cmd g_mcmd;
extern volatile struct motor_status g_mstat;

void motor_init(void);
/* Call once per millisecond from the main loop with the latest ADC scan
 * (NULL if the scan failed, which stops the motor). */
void motor_tick_1ms(const int16_t *adc);

/* Host interface (main-loop context, e.g. the UART protocol). Submits a closed-loop
 * speed command through g_mcmd exactly as an SWD host would, with the default
 * gains, and counts as a keepalive. rpm_x10 is clamped to +-MOTOR_RPM_X10_MAX.
 * clear_faults: clear latched faults first (the caller decides when that is safe). */
void motor_request_speed(int32_t rpm_x10, int clear_faults);
/* Release the motor (outputs off, wheel freewheels) without a fault. Counts as a
 * keepalive; the next speed request re-arms the outputs. */
void motor_request_release(int clear_faults);
/* Hold the wheel where it is now (MOTOR_HOLD). Counts as a keepalive. */
void motor_request_hold(int clear_faults);
/* Latest battery reading in ADC counts (master; 0 on the slave). */
int32_t motor_vbat_counts(void);

#endif
