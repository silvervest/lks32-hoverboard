/* Motor drive, phase F2: port of the stock firmware's low-speed/startup drive
 * (FINDINGS 3-4), with bench safety limits on top.
 *
 *   rotor angle = sector_centre(hall) + 29 deg      (stock low-speed path)
 *   Vd = 0, Vq = commanded torque (-1023..+1023, 1023 = full linear modulation)
 *   inverse Park -> centre-aligned SVPWM -> TH = -t / +t around 1536
 *   1.2 us dead time, 15.625 kHz, phase currents sampled at the valley
 *
 * The host drives this through g_mcmd (written over SWD) and reads g_mstat.
 * Every limit below is enforced in firmware regardless of what the host asks. */
#ifndef MOTOR_H
#define MOTOR_H

#include <stdint.h>

/* ---- hard limits (compile time) ---- */
#define MOTOR_VQ_MAX               120   /* of 1023: ~12 % -> no-load ~43 rpm at 24 V */
#define MOTOR_VQ_RAMP_PER_MS       1     /* Vq slew (stock slews 3 per ISR; we're gentler) */
#define MOTOR_KEEPALIVE_MS         300
#define MOTOR_HALL_EDGES_MAX_PER_S 75    /* ~50 rpm wheel at 90 edges/rev */
#define MOTOR_IBUS_LIMIT_COUNTS    51    /* ~1.5 A average bus current (~34 counts/A) */
#define MOTOR_OC_CONFIRM_MS        5
#define MOTOR_VBAT_MIN_COUNTS      477   /* 17.5 V */
#define MOTOR_VBAT_MAX_COUNTS      816   /* 30.0 V */

#define MOTOR_CMD_MAGIC 0x4D434D44u /* "MCMD" */

enum motor_mode {
    MOTOR_IDLE = 0,
    MOTOR_DRIVE = 1,
};

enum motor_fault {
    MF_TIMEOUT     = 1u << 0,
    MF_OVERCURRENT = 1u << 1,
    MF_UNDERVOLT   = 1u << 2,
    MF_OVERVOLT    = 1u << 3,
    MF_HALL        = 1u << 4,
    MF_OVERSPEED   = 1u << 5,
    MF_BAD_CMD     = 1u << 6,
    MF_ADC         = 1u << 8,
};

/* Written by the host. A new command takes effect when seq changes. */
struct motor_cmd {
    uint32_t magic;          /* must be MOTOR_CMD_MAGIC */
    uint32_t seq;            /* bump to submit a new command */
    uint32_t keepalive;      /* bump at least every 100 ms while driving */
    uint32_t mode;           /* enum motor_mode */
    int32_t vq;              /* -MOTOR_VQ_MAX..+MOTOR_VQ_MAX; sign = direction */
    uint32_t clear_faults;   /* 1 with a seq bump clears latched faults */
};

#define MOTOR_LOG_LEN 64

struct motor_status {
    uint32_t mode;           /* applied mode */
    uint32_t faults;         /* latched */
    uint32_t cmd_seq_seen;
    int32_t vq_applied;      /* after ramp */
    uint32_t angle;          /* electrical angle of the rotor estimate (u16) */
    uint32_t hall;
    uint32_t hall_edges;     /* since arm */
    uint32_t edges_last_s;   /* hall edges in the last 1 s window */
    int16_t ia_offset, ib_offset, ibus_offset, pad;
    int16_t ia, ib, ibus;    /* latest, offset removed (counts) */
    int16_t ibus_peak;       /* max ibus since arm (counts) */
    uint32_t isr_count;
    uint32_t log_idx;        /* entries written to log */
    uint32_t log[MOTOR_LOG_LEN]; /* hall change: (ms & 0xFFFF) << 16 | prev << 8 | new */
};

extern volatile struct motor_cmd g_mcmd;
extern volatile struct motor_status g_mstat;

void motor_init(void);
/* Call once per millisecond from the main loop with the latest ADC scan
 * (NULL if the scan failed, which stops the motor). */
void motor_tick_1ms(const int16_t *adc);

#endif
