/* Rotor angle from the hall sensors. See angle.h. */
#include "angle.h"

#define LOW_ENTER  0x119u  /* cnt hysteresis thresholds */
#define LOW_FORCE  0x271u
#define PER_FAST   0x305u  /* below this (and ring full) the accumulator may run past the exit edge */
#define PER_MIN    0x1Fu
#define BAD_MAX    0x14u   /* 20 ISRs of code 0/7 */
#define OFS_DIR0   0x0CCCu /* +18 deg */
#define OFS_DIR1   0x1C71u /* +40 deg */
#define OFS_START  0x149Eu /* +29 deg */

/* hall code (P2.6 P2.5 P2.4) -> sector 1..6, 0 = invalid */
static const uint8_t hall_to_sector[8] = {0, 2, 6, 1, 4, 3, 5, 0};

/* Per-sector rows: centre, entry edge, window min, window max, exit edge, and
 * overshoot (exit + 28 deg: how far the accumulator may run at speed). The window
 * is entry +-28 deg. Forward sweeps upwards through each sector, reverse downwards. */
enum { T_CENTRE, T_ENTRY, T_WMIN, T_WMAX, T_EXIT, T_OVER };
static const uint16_t tab_dir1[6][6] = {
    {0x1555, 0x0000, 0xEC16, 0x13E9, 0x2AAA, 0x3E93},
    {0x3FFF, 0x2AAA, 0x16C1, 0x3E93, 0x5555, 0x693E},
    {0x6AAA, 0x5555, 0x416C, 0x693E, 0x8000, 0x93E9},
    {0x9555, 0x8000, 0x6C17, 0x93E9, 0xAAAA, 0xBE93},
    {0xBFFF, 0xAAAA, 0x96C1, 0xBE93, 0xD555, 0xE93E},
    {0xEAAA, 0xD555, 0xC16C, 0xE93E, 0xFFFF, 0x13E9},
};
static const uint16_t tab_dir0[6][6] = {
    {0x1555, 0x2AAA, 0x16C1, 0x3E93, 0x0000, 0xEC16},
    {0x3FFF, 0x5555, 0x416C, 0x693E, 0x2AAA, 0x16C1},
    {0x6AAA, 0x8000, 0x6C17, 0x93E9, 0x5555, 0x416C},
    {0x9555, 0xAAAA, 0x96C1, 0xBE93, 0x8000, 0x6C17},
    {0xBFFF, 0xD555, 0xC16C, 0xE93E, 0xAAAA, 0x96C1},
    {0xEAAA, 0xFFFF, 0xEC16, 0x13E9, 0xD555, 0xC16C},
};

struct angle_state g_ang;
static uint16_t ring[6]; /* edge intervals */

/* May the accumulator run on to the sector's exit edge? Always above low speed.
 * At low speed only once the speed is known (6 edge intervals in the ring, 6 edges
 * in this direction) and the wheel isn't slowing sharply (period grew by more than
 * 1/8 at the last edge); otherwise it waits at the sector centre. Running to the
 * exit keeps the drive angle moving smoothly between edges instead of stalling
 * mid-sector and jumping at each edge; each edge still resets it to the true
 * position, so the error stays within one sector. */
static int run_to_exit(const struct angle_state *s)
{
    if (!s->low) {
        return 1;
    }
    return s->full && s->nsame > 5 && (int32_t)s->dper * 8 <= (int32_t)s->per;
}

void angle_init(uint32_t hall)
{
    struct angle_state *s = &g_ang;
    uint8_t h = (uint8_t)(hall & 7u);

    *s = (struct angle_state){0};
    for (int i = 0; i < 6; i++) {
        ring[i] = 0;
    }
    /* cnt saturated, so the first update applies the "stopped" reset */
    s->cnt = ANG_CNT_STOP;
    s->per = ANG_PER_STOPPED;
    s->low = 1;
    s->hall = h;
    s->hall_prev = h;
    s->sector = hall_to_sector[h];
    if (s->sector) {
        s->centre = tab_dir0[s->sector - 1][T_CENTRE];
        s->acc = s->centre;
        s->lim = s->centre;
    }
}

static void load_row(struct angle_state *s, const uint16_t row[6])
{
    s->centre = row[T_CENTRE];
    s->entry = row[T_ENTRY];
    s->wmin = row[T_WMIN];
    s->wmax = row[T_WMAX];
    s->exit = row[T_EXIT];
    s->over = row[T_OVER];
}

static void snap_to_entry(struct angle_state *s)
{
    s->acc = s->entry;
    s->corr = 0;
    s->wrap_b = 0;
}

/* A hall edge: direction, period, and the accumulator check against the edge angle */
static void on_edge(struct angle_state *s)
{
    s->wrap_b = 0;
    s->have1 = 1;

    /* direction from the sector step */
    int8_t delta = (int8_t)(hall_to_sector[s->hall] - s->sector);
    if (delta == 1 || delta == -5) {
        s->dir = 1;
        s->odom++;
        s->odom_abs++;
    } else if (delta == -1 || delta == 5) {
        s->dir = 0;
        s->odom--;
        s->odom_abs++;
    } else {
        s->bad_steps++;
    }
    if (s->nsame < 6) {
        s->nsame++;
    }
    if (s->dir_prev != s->dir) {
        s->per = ANG_PER_STOPPED;
        s->have1 = 0;
        s->full = 0;
        s->ridx = 0;
        s->nsame = 0;
        s->low = 1;
    }
    s->dir_prev = s->dir;

    /* period ring */
    ring[s->ridx] = s->cnt;
    s->cnt = 0;
    if (!s->full) {
        if (!s->have1) {
            s->per = ANG_PER_STOPPED;
            s->low = 1;
        } else {
            s->per = (uint16_t)(ring[s->ridx] * 6u);
        }
        if (s->ridx == 5) {
            s->full = 1;
        }
    } else {
        uint16_t sum = 0;
        for (int i = 0; i < 6; i++) {
            sum = (uint16_t)(sum + ring[i]);
        }
        s->per = sum;
    }
    s->ridx = (s->ridx < 5) ? (uint8_t)(s->ridx + 1) : 0;
    if (s->per < PER_MIN) {
        s->per = PER_MIN;
    }

    s->sector = hall_to_sector[s->hall];
    s->hall_prev = s->hall;

    if (s->sector != 0) {
        /* error of the accumulator against this edge's angle */
        if (s->dir == 0) {
            load_row(s, tab_dir0[s->sector - 1]);
            if (s->sector == 6) {
                if (!s->wrap_a) {
                    s->wrap_b = 1;
                    s->corr = (int16_t)s->acc;
                } else {
                    s->corr = (int16_t)(s->acc + 1);
                }
            } else {
                s->corr = (int16_t)(s->acc - s->entry);
            }
        } else {
            load_row(s, tab_dir1[s->sector - 1]);
            if (s->sector == 1) {
                if (!s->wrap_a) {
                    s->wrap_b = 1;
                    s->corr = (int16_t)(-(int32_t)s->acc - 1);
                } else {
                    s->corr = (int16_t)(-(int32_t)s->acc);
                }
            } else {
                s->corr = (int16_t)(s->entry - s->acc);
            }
        }

        if (run_to_exit(s)) {
            if (!s->low && s->per < PER_FAST && s->full) {
                s->lim = s->over;
                /* snap back if the accumulator is outside the window around the edge */
                if (s->dir == 0) {
                    if (s->sector == 6) {
                        if (!s->wrap_a) {
                            if (s->wmax < s->acc) snap_to_entry(s);
                        } else if (s->acc < s->wmin) {
                            snap_to_entry(s);
                        }
                    } else if (s->wmax < s->acc || s->acc < s->wmin) {
                        snap_to_entry(s);
                    }
                } else if (s->sector == 1) {
                    if (!s->wrap_a) {
                        if (s->acc < s->wmin) snap_to_entry(s);
                    } else if (s->wmax < s->acc) {
                        snap_to_entry(s);
                    }
                } else if (s->wmax < s->acc || s->acc < s->wmin) {
                    snap_to_entry(s);
                }
            } else {
                s->acc = s->entry;
                s->lim = s->exit;
                s->corr = 0;
                s->wrap_b = 0;
            }
        } else {
            s->acc = s->entry;
            s->lim = s->centre;
            s->corr = 0;
            s->wrap_b = 0;
        }
    }

    /* step = round((65535 + corr) / per) */
    int32_t num = (int32_t)(s->per >> 1) + (int32_t)s->corr + 0xFFFF;
    s->dper = (int16_t)(s->per - s->per_prev);
    s->step = (uint16_t)(num / (int32_t)(int16_t)s->per);
    s->per_prev = s->per;
    s->wrap_a = 0;
}

/* Move the accumulator one step towards lim, tracking the 0/360 crossing in the
 * sectors either side of it */
static void advance(struct angle_state *s)
{
    uint32_t acc = s->acc, step = s->step, lim = s->lim;
    int run = run_to_exit(s);

    if (s->dir == 0) {
        if (s->sector == 1) {
            if (!s->wrap_a) {
                if (run) {
                    if (acc < step) s->wrap_a = 1;
                    acc -= step;
                } else if (step + 0x1555u < acc) {
                    acc -= step;
                } else {
                    acc = 0x1555u;
                }
            } else if (lim == 0) {
                acc = 0xFFFFu;
            } else if (lim + step < acc) {
                acc -= step;
            } else {
                acc = lim;
            }
        } else if (!s->wrap_b) {
            if (lim + step < acc) acc -= step; else acc = lim;
        } else if (run) {
            if (acc < step) s->wrap_b = 0;
            acc -= step;
        } else if (lim + step < acc) {
            acc -= step;
        } else {
            acc = lim;
        }
    } else {
        if (s->sector == 6) {
            if (!s->wrap_a) {
                if (run) {
                    if ((int32_t)(0xFFFFu - step) < (int32_t)acc) s->wrap_a = 1;
                    acc += step;
                } else if ((int32_t)acc < (int32_t)(0xEAAAu - step)) {
                    acc += step;
                } else {
                    acc = 0xEAAAu;
                }
            } else if (lim == 0xFFFFu) {
                acc = 0;
            } else if ((int32_t)acc < (int32_t)lim - (int32_t)step) {
                acc += step;
            } else {
                acc = lim;
            }
        } else if (!s->wrap_b) {
            if ((int32_t)acc < (int32_t)lim - (int32_t)step) acc += step; else acc = lim;
        } else if (run) {
            if ((int32_t)(0xFFFFu - step) < (int32_t)acc) s->wrap_b = 0;
            acc += step;
        } else if ((int32_t)acc < (int32_t)lim - (int32_t)step) {
            acc += step;
        } else {
            acc = lim;
        }
    }
    s->acc = (uint16_t)acc;
}

uint16_t angle_update(uint32_t hall)
{
    struct angle_state *s = &g_ang;

    s->edge = 0;

    /* time since the last edge; "stopped" reset when it saturates */
    if (s->cnt < ANG_CNT_STOP) {
        s->cnt++;
    } else {
        s->per = ANG_PER_STOPPED;
        s->have1 = 0;
        s->full = 0;
        s->ridx = 0;
        s->low = 1;
        s->nsame = 0;
    }

    /* low-speed flag with hysteresis */
    if (!s->low) {
        if ((s->cnt > LOW_ENTER && s->dper > 0x28) || s->cnt > LOW_FORCE) {
            s->low = 1;
            s->lim = s->centre;
            s->nsame = 0;
        }
    } else if ((s->cnt < LOW_ENTER || (s->cnt < LOW_FORCE && s->dper < -2)) && s->nsame > 5) {
        s->low = 0;
    }
    if (s->per > 0x304u || (uint32_t)s->cnt * 6u > 0x303u) {
        s->lim = run_to_exit(s) ? s->exit : s->centre;
    }

    advance(s);

    /* hall read; code 0/7 is ignored for up to 20 ISRs */
    uint8_t h = (uint8_t)(hall & 7u);
    if (h == 0 || h == 7) {
        if (s->bad_cnt < BAD_MAX) {
            s->bad_cnt++;
            h = s->hall_prev;
        } else {
            s->hall_bad = 1;
        }
    } else {
        s->bad_cnt = 0;
        s->hall_bad = 0;
    }
    s->hall = h;
    if (s->hall != s->hall_prev) {
        s->edge = 1;
        on_edge(s);
    }

    /* modulation angle */
    if (!s->low || s->nsame > 2) {
        s->angle = (uint16_t)(s->acc + (s->dir == 0 ? OFS_DIR0 : OFS_DIR1));
    } else {
        s->acc = s->centre;
        s->angle = (uint16_t)(s->centre + OFS_START);
    }
    return s->angle;
}
