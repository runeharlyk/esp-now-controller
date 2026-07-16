#pragma once

#include <stdint.h>
#include <stdbool.h>

/* Install the USB Serial/JTAG driver and start the command reader task. */
void cli_init(void);

/* Thread-safe: write one complete line (a newline is appended). Use for all
 * device->host output so JSON lines never interleave. */
void cli_emit(const char *line);

/* Emit the current configuration as a {"t":"cfg",...} line. */
void cli_emit_config(void);

/* Telemetry streaming state, polled by the main loop. */
bool     cli_stream_enabled(void);
/* True while a min/max calibration capture is running. */
bool     cli_cal_active(void);
