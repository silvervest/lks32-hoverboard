/* Rotor angle from the hall sensors. Called once per PWM period (64 us), whether
 * the outputs are on or off.
 *
 *   - Every hall edge stores the time since the previous edge in a 6-entry ring;
 *     their sum is one electrical period (`per`, in PWM periods).
 *   - An accumulator advances by step = (65535 + correction) / per each period, so
 *     it sweeps 360 deg per electrical period. On each edge it is compared with the
 *     edge angle: the difference corrects the next step, and if it is outside a
 *     window around the edge it is snapped back to the edge.
 *   - A low-speed flag (hysteresis on the time since the last edge); the motor code
 *     uses it to switch the Id loop off. At low speed the accumulator stops at the
 *     sector centre until the speed is known (6 edges) and steady, then runs on to
 *     the sector's exit edge like it does above low speed, so the drive angle keeps
 *     moving between edges instead of stepping.
 *   - Modulation angle = accumulator + 18 deg (reverse) / 40 deg (forward), or
 *     sector centre + 29 deg for the first two edges after a start or reversal.
 *   - A signed odometer counts edges (+ forward, - reverse), and an absolute one
 *     counts every valid edge. */
#ifndef ANGLE_H
#define ANGLE_H

#include <stdint.h>

#define ANG_CNT_STOP    0x0AFCu /* periods without an edge = stopped (180 ms) */
#define ANG_PER_STOPPED 0x41E8u /* period assumed after a stop (= 6 * ANG_CNT_STOP) */

struct angle_state {
    uint16_t cnt;      /* periods since the last edge, saturates at ANG_CNT_STOP */
    uint16_t per;      /* electrical period (sum of the last 6 edge intervals) */
    uint16_t per_prev; /* per at the previous edge */
    int16_t dper;      /* per - per_prev at the last edge (> 0 = slowing down) */
    uint16_t step;     /* accumulator step per period */
    uint16_t acc;      /* accumulator, 65536 = 360 deg electrical */
    int16_t corr;      /* accumulator error at the last edge */
    uint16_t lim;      /* how far the accumulator may run in this sector */
    uint16_t centre;   /* \                                          */
    uint16_t entry;    /*  | this sector's row of the angle table     */
    uint16_t wmax;     /*  | for the current direction                */
    uint16_t wmin;     /*  |                                          */
    uint16_t exit;     /*  |                                          */
    uint16_t over;     /* /                                           */
    uint16_t angle;    /* modulation angle */
    uint8_t sector;    /* 1..6, 0 = invalid */
    uint8_t dir;       /* 1 = forward (sector +1, hall 3-1-5-4-6-2), 0 = reverse */
    uint8_t low;       /* low-speed flag */
    uint8_t nsame;     /* edges since the last start/reversal, saturates at 6 */
    uint8_t have1;     /* an edge interval has been measured */
    uint8_t full;      /* ring holds 6 intervals */
    uint8_t ridx;      /* next ring slot */
    uint8_t wrap_a;    /* accumulator crossed 0/360 in this sector */
    uint8_t wrap_b;    /* accumulator still has to cross 0/360 */
    uint8_t hall;      /* hall code used this period */
    uint8_t hall_prev;
    uint8_t bad_cnt;   /* consecutive periods reading 0 or 7 */
    uint8_t dir_prev;
    uint8_t hall_bad;  /* code 0/7 for 20+ periods: hall fault if running */
    uint8_t edge;      /* 1 for the period that saw an edge */
    uint8_t pad[2];
    int32_t odom;      /* +1 per forward edge, -1 per reverse edge */
    uint32_t bad_steps;/* edges that skipped a sector */
    uint32_t odom_abs; /* +1 per valid edge in either direction */
};

extern struct angle_state g_ang;

/* Start in the "stopped" state for the current hall code. */
void angle_init(uint32_t hall);
/* One PWM period. hall = (P2.6 P2.5 P2.4). Updates g_ang; returns g_ang.angle. */
uint16_t angle_update(uint32_t hall);

#endif
