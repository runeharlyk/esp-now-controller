#pragma once

#include <stdint.h>

/*
 * Wire format broadcast by the ESP-NOW controller.
 *
 * Keep this header in sync between the controller (sender) and the
 * receiver project — both must agree on the byte layout. The struct is
 * packed and little-endian (the native byte order of the ESP32-S3), so a
 * receiver on the same architecture can memcpy the bytes directly.
 *
 * v2: axes are now *calibrated and normalized* to signed -1000..1000
 *     (0 = centered) instead of raw 12-bit ADC counts. Deadzone and
 *     per-axis inversion are applied on the controller before sending.
 */

#define CONTROLLER_PACKET_VERSION 2

/* Normalized axis range: full deflection maps to +/- AXIS_FULL_SCALE. */
#define AXIS_FULL_SCALE 1000

/* Bit positions within controller_packet_t.buttons (a u8 -> up to 8 buttons).
 * Bits 0..1 are the joystick push-switches; 2..4 are the auxiliary buttons.
 * The A/B/C names are position-only; a robot receiver typically maps them to
 * arm / mode / aux. Bits 5..7 are reserved for future buttons. */
#define BTN_LEFT  (1u << 0) /* left joystick push-switch  */
#define BTN_RIGHT (1u << 1) /* right joystick push-switch */
#define BTN_A     (1u << 2) /* auxiliary button A         */
#define BTN_B     (1u << 3) /* auxiliary button B         */
#define BTN_C     (1u << 4) /* auxiliary button C         */

typedef struct __attribute__((packed)) {
    uint8_t  version;  /* == CONTROLLER_PACKET_VERSION                       */
    uint8_t  buttons;  /* bitmask of BTN_* (1 = pressed)                     */
    int16_t  left_x;   /* normalized -AXIS_FULL_SCALE..+AXIS_FULL_SCALE      */
    int16_t  left_y;
    int16_t  right_x;
    int16_t  right_y;
    uint32_t seq;      /* monotonically increasing send counter             */
} controller_packet_t;
