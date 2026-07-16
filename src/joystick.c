#include "joystick.h"
#include "config.h"
#include "controller_packet.h"

#include "driver/gpio.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_log.h"

static const char *TAG = "joystick";

/* Axis -> ADC1 channel. On the ESP32-S3, ADC1_CHn == GPIO(n+1).
 * All axes must stay on ADC1: ESP-NOW owns the Wi-Fi radio, which takes
 * over ADC2, so ADC2 pins would read garbage. */
static const adc_channel_t AXIS_CH[NUM_AXES] = {
    [AX_LX] = ADC_CHANNEL_0, /* GPIO1 */
    [AX_LY] = ADC_CHANNEL_1, /* GPIO2 */
    [AX_RX] = ADC_CHANNEL_3, /* GPIO4 */
    [AX_RY] = ADC_CHANNEL_2, /* GPIO3 */
};

/* Buttons, in bit order (button i -> BTN_* bit i in the packet's u8 field).
 * All are wired active-low to GND with the internal pull-up. Edit this table
 * to add/move buttons; NUM_BUTTONS follows automatically (max 8 — the packet
 * buttons field is a u8). Avoid strapping/USB pins (0, 19, 20, 45, 46) and the
 * ADC1 axes (GPIO1..4). */
static const gpio_num_t BTN_PINS[] = {
    GPIO_NUM_5,   /* [0] left  joystick push-switch  -> BTN_LEFT  */
    GPIO_NUM_6,   /* [1] right joystick push-switch  -> BTN_RIGHT */
    GPIO_NUM_7,   /* [2] aux A (suggested: arm)      -> BTN_A     */
    GPIO_NUM_10,  /* [3] aux B (suggested: mode)     -> BTN_B     */
    GPIO_NUM_11,  /* [4] aux C (suggested: aux)      -> BTN_C     */
};
#define NUM_BUTTONS ((int)(sizeof(BTN_PINS) / sizeof(BTN_PINS[0])))

/* A button must read the same for this many consecutive scans before its
 * debounced state flips. Scans happen once per 20 ms loop, so 2 -> ~40 ms,
 * comfortably longer than switch bounce (typically < 10 ms). */
#define BTN_DEBOUNCE_SCANS 2

static bool    s_btn_state[NUM_BUTTONS];  /* debounced: true = pressed */
static uint8_t s_btn_streak[NUM_BUTTONS]; /* consecutive scans disagreeing */

static adc_oneshot_unit_handle_t s_adc1;

/* --- Input smoothing ----------------------------------------------------
 * ADC_OVERSAMPLE: average this many hardware reads per call to knock down
 *   white noise (noise falls ~1/sqrt(N)).
 * EMA_K: exponential-moving-average strength, alpha = 1/2^EMA_K. Higher is
 *   smoother but laggier. At the 50 Hz send loop the time constant is
 *   ~2^EMA_K / 50 s: K=2 -> ~80 ms (snappy), K=3 -> ~160 ms (very smooth). */
#define ADC_OVERSAMPLE 16
#define EMA_K          2

static int32_t s_ema[NUM_AXES];      /* filter state, scaled by 2^EMA_K */
static bool    s_ema_init[NUM_AXES];

void joystick_init(void)
{
    adc_oneshot_unit_init_cfg_t unit_cfg = { .unit_id = ADC_UNIT_1 };
    ESP_ERROR_CHECK(adc_oneshot_new_unit(&unit_cfg, &s_adc1));

    adc_oneshot_chan_cfg_t chan_cfg = {
        .atten    = ADC_ATTEN_DB_12,      /* full ~0..3.3V range */
        .bitwidth = ADC_BITWIDTH_DEFAULT, /* 12-bit on the S3     */
    };
    for (int i = 0; i < NUM_AXES; i++) {
        ESP_ERROR_CHECK(adc_oneshot_config_channel(s_adc1, AXIS_CH[i], &chan_cfg));
    }

    uint64_t btn_mask = 0;
    for (int i = 0; i < NUM_BUTTONS; i++) btn_mask |= (1ULL << BTN_PINS[i]);
    gpio_config_t btn_cfg = {
        .pin_bit_mask = btn_mask,
        .mode         = GPIO_MODE_INPUT,
        .pull_up_en   = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type    = GPIO_INTR_DISABLE,
    };
    ESP_ERROR_CHECK(gpio_config(&btn_cfg));

    ESP_LOGI(TAG, "initialized 4 axes on ADC1, %d buttons", NUM_BUTTONS);
}

uint16_t joystick_read_raw(int axis)
{
    /* 1) oversample: average ADC_OVERSAMPLE hardware reads */
    int32_t acc = 0;
    for (int k = 0; k < ADC_OVERSAMPLE; k++) {
        int raw = 0;
        if (adc_oneshot_read(s_adc1, AXIS_CH[axis], &raw) == ESP_OK) {
            acc += raw;
        }
    }
    int32_t sample = acc / ADC_OVERSAMPLE;

    /* 2) integer exponential moving average (IIR low-pass).
     *    steady state: sample == s_ema >> EMA_K  ==> output tracks input. */
    if (!s_ema_init[axis]) {
        s_ema[axis] = sample << EMA_K;
        s_ema_init[axis] = true;
    }
    s_ema[axis] += sample - (s_ema[axis] >> EMA_K);
    return (uint16_t)(s_ema[axis] >> EMA_K);
}

int16_t joystick_normalize(int axis, uint16_t raw)
{
    const axis_cal_t *c = &g_config.axis[axis];
    int32_t center = c->center;
    int32_t v      = (int32_t)raw - center;
    int32_t dz     = g_config.deadzone;
    int32_t out;

    if (v > dz) {
        int32_t range = (int32_t)c->max - center - dz;
        if (range < 1) range = 1;
        out = (v - dz) * AXIS_FULL_SCALE / range;
    } else if (v < -dz) {
        int32_t range = center - (int32_t)c->min - dz;
        if (range < 1) range = 1;
        out = (v + dz) * AXIS_FULL_SCALE / range;
    } else {
        out = 0;
    }

    if (out >  AXIS_FULL_SCALE) out =  AXIS_FULL_SCALE;
    if (out < -AXIS_FULL_SCALE) out = -AXIS_FULL_SCALE;

    /* Response curve: blend linear with cubic, out = (1-e)*x + e*x^3, with
     * x normalized to +/-1 and e = expo/100. Endpoints stay at full scale
     * while the region around center is softened for finer control — the
     * standard RC "expo" feel. Odd function, so it commutes with inversion. */
    if (g_config.expo) {
        int64_t e  = g_config.expo;                 /* 0..100 */
        int64_t x  = out;                           /* -1000..1000 */
        int64_t x3 = x * x * x
                   / ((int64_t)AXIS_FULL_SCALE * AXIS_FULL_SCALE);
        out = (int32_t)(((100 - e) * x + e * x3) / 100);
    }

    if (g_config.invert & (1u << axis)) out = -out;

    return (int16_t)out;
}

uint8_t joystick_read_buttons(void)
{
    uint8_t mask = 0;
    for (int i = 0; i < NUM_BUTTONS; i++) {
        bool pressed = gpio_get_level(BTN_PINS[i]) == 0; /* active-low */
        if (pressed == s_btn_state[i]) {
            s_btn_streak[i] = 0;
        } else if (++s_btn_streak[i] >= BTN_DEBOUNCE_SCANS) {
            s_btn_state[i]  = pressed;
            s_btn_streak[i] = 0;
        }
        if (s_btn_state[i]) mask |= (1u << i);
    }
    return mask;
}

void joystick_cal_begin(void)
{
    for (int i = 0; i < NUM_AXES; i++) {
        /* Seed inverted so the first real samples define the bounds. */
        g_config.axis[i].min = 4095;
        g_config.axis[i].max = 0;
    }
}

void joystick_cal_feed(const uint16_t raw[])
{
    for (int i = 0; i < NUM_AXES; i++) {
        if (raw[i] < g_config.axis[i].min) g_config.axis[i].min = raw[i];
        if (raw[i] > g_config.axis[i].max) g_config.axis[i].max = raw[i];
    }
}

void joystick_cal_set_center(const uint16_t raw[])
{
    for (int i = 0; i < NUM_AXES; i++) {
        g_config.axis[i].center = raw[i];
    }
}
