#include "cli.h"
#include "config.h"
#include "joystick.h"

#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"

#include "driver/usb_serial_jtag.h"
#include "driver/usb_serial_jtag_vfs.h"
#include "esp_log.h"

static const char *TAG = "cli";

static SemaphoreHandle_t s_out_mtx;
static volatile bool s_stream_on  = false;
static volatile bool s_cal_active = false;

bool cli_stream_enabled(void) { return s_stream_on; }
bool cli_cal_active(void)     { return s_cal_active; }

void cli_emit(const char *line)
{
    xSemaphoreTake(s_out_mtx, portMAX_DELAY);
    fputs(line, stdout);
    fputc('\n', stdout);
    fflush(stdout);
    xSemaphoreGive(s_out_mtx);
}

void cli_emit_config(void)
{
    char buf[320];
    const axis_cal_t *a = g_config.axis;
    snprintf(buf, sizeof(buf),
        "{\"t\":\"cfg\",\"dz\":%u,\"inv\":%u,\"expo\":%u,\"hz\":%u,\"cal\":%s,\"axis\":["
        "{\"min\":%u,\"c\":%u,\"max\":%u},"
        "{\"min\":%u,\"c\":%u,\"max\":%u},"
        "{\"min\":%u,\"c\":%u,\"max\":%u},"
        "{\"min\":%u,\"c\":%u,\"max\":%u}]}",
        g_config.deadzone, g_config.invert, g_config.expo, g_config.stream_hz,
        s_cal_active ? "true" : "false",
        a[0].min, a[0].center, a[0].max,
        a[1].min, a[1].center, a[1].max,
        a[2].min, a[2].center, a[2].max,
        a[3].min, a[3].center, a[3].max);
    cli_emit(buf);
}

static void emit_ok(const char *msg)
{
    char b[96];
    snprintf(b, sizeof(b), "{\"t\":\"ok\",\"msg\":\"%s\"}", msg);
    cli_emit(b);
}

static void emit_err(const char *msg)
{
    char b[96];
    snprintf(b, sizeof(b), "{\"t\":\"err\",\"msg\":\"%s\"}", msg);
    cli_emit(b);
}

static int axis_from_name(const char *s)
{
    if (!strcmp(s, "lx")) return AX_LX;
    if (!strcmp(s, "ly")) return AX_LY;
    if (!strcmp(s, "rx")) return AX_RX;
    if (!strcmp(s, "ry")) return AX_RY;
    return -1;
}

static void snapshot_raw(uint16_t raw[NUM_AXES])
{
    for (int i = 0; i < NUM_AXES; i++) raw[i] = joystick_read_raw(i);
}

/* "cal <sub>" handler. */
static void cmd_cal(char *args)
{
    char *sub = strtok(args, " ");
    if (!sub) { emit_err("cal: need start|stop|center|save|reset"); return; }

    if (!strcmp(sub, "start")) {
        joystick_cal_begin();
        s_cal_active = true;
        emit_ok("cal capturing — move both sticks to all extremes");
    } else if (!strcmp(sub, "stop")) {
        s_cal_active = false;
        emit_ok("cal stopped");
        cli_emit_config();
    } else if (!strcmp(sub, "center")) {
        uint16_t raw[NUM_AXES];
        snapshot_raw(raw);
        joystick_cal_set_center(raw);
        emit_ok("center set");
        cli_emit_config();
    } else if (!strcmp(sub, "save")) {
        s_cal_active = false;
        emit_ok(config_save() == ESP_OK ? "saved" : "save failed");
    } else if (!strcmp(sub, "reset")) {
        config_reset_defaults();
        s_cal_active = false;
        emit_ok("config reset to defaults (not yet saved)");
        cli_emit_config();
    } else {
        emit_err("cal: unknown subcommand");
    }
}

static void print_help(void)
{
    /* Each line is its own JSON log entry so the web console can render it. */
    static const char *lines[] = {
        "help                 - this list",
        "get                  - print current config",
        "save                 - persist config to flash",
        "reset                - restore default config (then save to keep)",
        "deadzone <n>         - set deadzone in raw counts (0..2000)",
        "invert <lx|ly|rx|ry> <0|1> - invert an axis",
        "expo <n>             - response curve strength (0..100, 0=linear)",
        "streamhz <n>         - telemetry rate in Hz (1..100)",
        "stream <on|off>      - toggle telemetry streaming",
        "cal start            - begin min/max capture",
        "cal center           - capture current rest position",
        "cal stop             - end capture",
        "cal save             - persist calibration",
        "cal reset            - restore defaults",
    };
    for (size_t i = 0; i < sizeof(lines) / sizeof(lines[0]); i++) {
        char b[160];
        snprintf(b, sizeof(b), "{\"t\":\"log\",\"msg\":\"%s\"}", lines[i]);
        cli_emit(b);
    }
}

static void dispatch(char *line)
{
    char *cmd = strtok(line, " ");
    if (!cmd) return;
    char *rest = strtok(NULL, "");   /* remainder of the line, may be NULL */

    if (!strcmp(cmd, "help")) {
        print_help();
    } else if (!strcmp(cmd, "get")) {
        cli_emit_config();
    } else if (!strcmp(cmd, "save")) {
        emit_ok(config_save() == ESP_OK ? "saved" : "save failed");
    } else if (!strcmp(cmd, "reset")) {
        config_reset_defaults();
        emit_ok("config reset to defaults (not yet saved)");
        cli_emit_config();
    } else if (!strcmp(cmd, "deadzone")) {
        if (!rest) { emit_err("deadzone: need a value"); return; }
        int v = atoi(rest);
        if (v < 0 || v > 2000) { emit_err("deadzone out of range"); return; }
        g_config.deadzone = (uint16_t)v;
        cli_emit_config();
    } else if (!strcmp(cmd, "invert")) {
        char *name = rest ? strtok(rest, " ") : NULL;
        char *val  = name ? strtok(NULL, " ") : NULL;
        int ax = name ? axis_from_name(name) : -1;
        if (ax < 0 || !val) { emit_err("invert: usage invert <lx|ly|rx|ry> <0|1>"); return; }
        if (atoi(val)) g_config.invert |=  (1u << ax);
        else           g_config.invert &= ~(1u << ax);
        cli_emit_config();
    } else if (!strcmp(cmd, "expo")) {
        if (!rest) { emit_err("expo: need a value"); return; }
        int v = atoi(rest);
        if (v < 0 || v > 100) { emit_err("expo out of range (0..100)"); return; }
        g_config.expo = (uint8_t)v;
        cli_emit_config();
    } else if (!strcmp(cmd, "streamhz")) {
        if (!rest) { emit_err("streamhz: need a value"); return; }
        int v = atoi(rest);
        if (v < 1 || v > 100) { emit_err("streamhz out of range (1..100)"); return; }
        g_config.stream_hz = (uint16_t)v;
        cli_emit_config();
    } else if (!strcmp(cmd, "stream")) {
        if (rest && !strcmp(rest, "on"))       s_stream_on = true;
        else if (rest && !strcmp(rest, "off")) s_stream_on = false;
        else { emit_err("stream: usage stream <on|off>"); return; }
        emit_ok(s_stream_on ? "streaming on" : "streaming off");
    } else if (!strcmp(cmd, "cal")) {
        cmd_cal(rest ? rest : "");
    } else {
        emit_err("unknown command (try 'help')");
    }
}

static void reader_task(void *arg)
{
    char line[160];
    size_t len = 0;
    uint8_t ch;

    for (;;) {
        int n = usb_serial_jtag_read_bytes(&ch, 1, pdMS_TO_TICKS(100));
        if (n <= 0) continue;
        if (ch == '\r') continue;
        if (ch == '\n') {
            line[len] = '\0';
            if (len > 0) dispatch(line);
            len = 0;
        } else if (len < sizeof(line) - 1) {
            line[len++] = (char)ch;
        } else {
            len = 0; /* overlong line, drop it */
            emit_err("line too long");
        }
    }
}

void cli_init(void)
{
    s_out_mtx = xSemaphoreCreateMutex();

    usb_serial_jtag_driver_config_t cfg = USB_SERIAL_JTAG_DRIVER_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(usb_serial_jtag_driver_install(&cfg));
    /* Route stdin/stdout through the driver so printf and read_bytes coexist. */
    usb_serial_jtag_vfs_use_driver();
    setvbuf(stdout, NULL, _IONBF, 0);

    xTaskCreate(reader_task, "cli_reader", 4096, NULL, 5, NULL);
    ESP_LOGI(TAG, "CLI ready (type 'help')");
}
