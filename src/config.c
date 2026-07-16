#include "config.h"

#include <string.h>
#include "nvs.h"
#include "esp_log.h"

static const char *TAG = "config";

#define NVS_NAMESPACE "ctrl"
#define NVS_KEY       "cfg"

controller_config_t g_config;

void config_reset_defaults(void)
{
    for (int i = 0; i < NUM_AXES; i++) {
        g_config.axis[i].min    = 0;
        g_config.axis[i].center = 2048;   /* midpoint of 12-bit ADC */
        g_config.axis[i].max    = 4095;
    }
    g_config.deadzone  = 80;
    g_config.invert    = 0;
    g_config.expo      = 0;    /* linear by default */
    g_config.stream_hz = 30;
}

void config_init(void)
{
    config_reset_defaults();

    nvs_handle_t h;
    if (nvs_open(NVS_NAMESPACE, NVS_READONLY, &h) != ESP_OK) {
        ESP_LOGI(TAG, "no stored config, using defaults");
        return;
    }

    controller_config_t stored;
    size_t len = sizeof(stored);
    esp_err_t err = nvs_get_blob(h, NVS_KEY, &stored, &len);
    nvs_close(h);

    if (err == ESP_OK && len == sizeof(stored)) {
        g_config = stored;
        ESP_LOGI(TAG, "loaded config from NVS");
    } else {
        ESP_LOGI(TAG, "stored config missing/incompatible, using defaults");
    }
}

esp_err_t config_save(void)
{
    nvs_handle_t h;
    esp_err_t err = nvs_open(NVS_NAMESPACE, NVS_READWRITE, &h);
    if (err != ESP_OK) return err;

    err = nvs_set_blob(h, NVS_KEY, &g_config, sizeof(g_config));
    if (err == ESP_OK) err = nvs_commit(h);
    nvs_close(h);
    return err;
}
