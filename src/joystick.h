#pragma once

#include <stdint.h>
#include <stdbool.h>

/* Configure ADC1 channels for the four axes and the two button GPIOs. */
void joystick_init(void);

/* Raw 12-bit ADC reading (0..4095) for an axis (AX_LX..AX_RY). */
uint16_t joystick_read_raw(int axis);

/* Apply calibration + deadzone + inversion -> normalized -1000..1000. */
int16_t  joystick_normalize(int axis, uint16_t raw);

/* Debounced button state as a bitmask (BTN_* bits from controller_packet.h);
 * a set bit means pressed. Call once per control loop — debouncing assumes a
 * fixed scan cadence. */
uint8_t  joystick_read_buttons(void);

/* --- Calibration (min/max capture) ---
 * cal_begin() seeds min/max so the first samples define the range.
 * cal_feed() should be called each loop with fresh raw readings while
 * capturing; it widens g_config.axis[].min/max. cal_set_center() snapshots
 * the supplied readings as the rest position. */
void joystick_cal_begin(void);
void joystick_cal_feed(const uint16_t raw[]);
void joystick_cal_set_center(const uint16_t raw[]);
