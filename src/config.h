#pragma once

#include <stdint.h>
#include <stdbool.h>
#include "esp_err.h"

/* Axis indices into controller_config_t.axis[] and telemetry arrays. */
enum { AX_LX = 0, AX_LY, AX_RX, AX_RY, NUM_AXES };

typedef struct {
    uint16_t min;     /* raw ADC reading at one extreme  */
    uint16_t center;  /* raw ADC reading at rest         */
    uint16_t max;     /* raw ADC reading at other extreme*/
} axis_cal_t;

typedef struct {
    axis_cal_t axis[NUM_AXES];
    uint16_t   deadzone;   /* raw counts around center treated as 0 */
    uint8_t    invert;     /* bitmask, bit i set => axis i inverted */
    uint8_t    expo;       /* response curve strength, 0..100 (0 = linear) */
    uint16_t   stream_hz;  /* telemetry stream rate, Hz             */
} controller_config_t;

/* The single live configuration, loaded at boot. */
extern controller_config_t g_config;

/* Load config from NVS, falling back to defaults if absent/invalid. */
void      config_init(void);
/* Persist the current g_config to NVS. */
esp_err_t config_save(void);
/* Overwrite g_config with compiled-in defaults (does not persist). */
void      config_reset_defaults(void);
