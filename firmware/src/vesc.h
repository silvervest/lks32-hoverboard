/* Host interface: the subset of the VESC UART protocol that OpenMower's
 * `xesc_mini` driver (xesc_ros/vesc_driver) uses, on UART0 at 115200 8N1.
 *
 * Frames: 0x02 len payload crc16 0x03 (len < 256), or 0x03 lenH lenL payload
 * crc16 0x03. CRC-16/XMODEM (poly 0x1021, init 0) over the payload, big-endian.
 * payload[0] is the command.
 *
 *   COMM_FW_VERSION (0)  -> reply [0, 5, 3, "lks32-wheel\0"]. 5.3 is the
 *                           COMM_GET_VALUES layout implemented below, which the
 *                           driver reports as "compatible".
 *   COMM_GET_VALUES (4)  -> reply with the 5.x values layout up to the fault code.
 *   COMM_SET_DUTY (5)    -> int32 duty x 100000. OpenMower sends the wheel's target
 *                           speed in m/s here, so it is used as a closed-loop speed
 *                           target: duty 1.0 = 1 m/s. Each one is also the keepalive.
 *                           Zero stops the wheel actively for 0.5 s, then holds a
 *                           dynamic brake (zero voltage, windings shorted).
 *   COMM_SET_CURRENT (6) -> int32 milliamps. Only 0 is supported: release the motor
 *                           (outputs off, the wheel freewheels), as on a VESC. Also a
 *                           keepalive. Other values are ignored.
 *   COMM_SET_HANDBRAKE (10) -> hold the wheel where it is (active position hold,
 *                           strength fixed in motor.h; the value is ignored). Also a
 *                           keepalive.
 *
 * Anything else is ignored. Faults latch the outputs off; they are cleared once
 * the host has asked for zero speed, release or hold continuously for
 * VESC_CLEAR_HOLD_MS. */
#ifndef VESC_H
#define VESC_H

#include <stdint.h>

#define VESC_CLEAR_HOLD_MS 500u

struct vesc_stats {
    uint32_t frames_ok;
    uint32_t crc_errors;
    uint32_t framing_errors;  /* bad length or end byte */
    uint32_t tx_dropped;      /* replies that didn't fit the TX buffer */
    uint32_t duty_cmds;
    int32_t last_duty_e5;     /* last SET_DUTY value, x 100000 */
};

extern volatile struct vesc_stats g_vesc;

/* Main loop: parse received bytes, answer requests, pass commands on. */
void vesc_poll(void);

#endif
