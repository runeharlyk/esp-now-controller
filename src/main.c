/*
 * ESP-NOW controller — ESP32-S3 Super Mini
 *
 * Reads two two-axis analog joysticks (+ push-switches), applies calibration,
 * deadzone and inversion, then broadcasts the normalized state over ESP-NOW
 * at 50 Hz. A line-based CLI on the native USB Serial/JTAG port configures
 * calibration and streams telemetry as JSON — see cli.c. The Svelte app in
 * /app drives that CLI over the Web Serial API.
 */

#include <string.h>
#include <stdio.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "esp_log.h"
#include "esp_now.h"
#include "esp_wifi.h"
#include "esp_event.h"
#include "esp_netif.h"
#include "nvs_flash.h"

#include "controller_packet.h"
#include "config.h"
#include "joystick.h"
#include "cli.h"

static const char *TAG = "main";

#define WIFI_CHANNEL        1     /* sender and receiver must share this channel */
#define SEND_PERIOD_MS      20    /* 50 Hz sample loop */
#define LOOP_HZ             (1000 / SEND_PERIOD_MS)
#define IDLE_SEND_PERIOD_MS 200   /* heartbeat rate when centered (deadzone), 5 Hz */

static const uint8_t BROADCAST_ADDR[ESP_NOW_ETH_ALEN] = {
    0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF
};

static void on_data_sent(const wifi_tx_info_t *info, esp_now_send_status_t status)
{
    /* Broadcast frames are never ACKed, so status is always SUCCESS here;
     * useful only once real unicast peers are added later. */
    if (status != ESP_NOW_SEND_SUCCESS) {
        ESP_LOGW(TAG, "send failed");
    }
}

static void wifi_init(void)
{
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));
    ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_RAM));
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_start());
    ESP_ERROR_CHECK(esp_wifi_set_channel(WIFI_CHANNEL, WIFI_SECOND_CHAN_NONE));
}

static void espnow_init(void)
{
    ESP_ERROR_CHECK(esp_now_init());
    ESP_ERROR_CHECK(esp_now_register_send_cb(on_data_sent));

    esp_now_peer_info_t peer = {
        .channel = WIFI_CHANNEL,
        .ifidx   = WIFI_IF_STA,
        .encrypt = false,
    };
    memcpy(peer.peer_addr, BROADCAST_ADDR, ESP_NOW_ETH_ALEN);
    ESP_ERROR_CHECK(esp_now_add_peer(&peer));
}

void app_main(void)
{
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ret = nvs_flash_init();
    }
    ESP_ERROR_CHECK(ret);

    config_init();
    wifi_init();
    espnow_init();
    joystick_init();
    cli_init();

    uint8_t mac[6];
    esp_wifi_get_mac(WIFI_IF_STA, mac);
    ESP_LOGI(TAG, "controller up — STA MAC %02x:%02x:%02x:%02x:%02x:%02x, ch %d",
             mac[0], mac[1], mac[2], mac[3], mac[4], mac[5], WIFI_CHANNEL);

    char hello[96];
    snprintf(hello, sizeof(hello),
             "{\"t\":\"hello\",\"fw\":\"espnow-controller\",\"ver\":%d}",
             CONTROLLER_PACKET_VERSION);
    cli_emit(hello);
    cli_emit_config();

    controller_packet_t pkt = { .version = CONTROLLER_PACKET_VERSION };
    uint32_t tick = 0;
    bool prev_active = false;
    uint8_t prev_buttons = 0;
    const uint32_t idle_send_every = IDLE_SEND_PERIOD_MS / SEND_PERIOD_MS;

    for (;;) {
        uint16_t raw[NUM_AXES];
        for (int i = 0; i < NUM_AXES; i++) raw[i] = joystick_read_raw(i);

        if (cli_cal_active()) {
            joystick_cal_feed(raw);
        }

        int16_t n[NUM_AXES];
        for (int i = 0; i < NUM_AXES; i++) n[i] = joystick_normalize(i, raw[i]);

        pkt.left_x  = n[AX_LX];
        pkt.left_y  = n[AX_LY];
        pkt.right_x = n[AX_RX];
        pkt.right_y = n[AX_RY];
        pkt.buttons = joystick_read_buttons();

        /* Full 50 Hz only while actually in use. When all axes sit in the
         * deadzone (== 0) and no button is held, drop to a low-rate heartbeat:
         * enough to keep the receiver's "controller active" state alive and
         * hold motion at zero, without flooding the channel. Always fire
         * immediately on any change so start/stop stays crisp. */
        bool active   = pkt.left_x || pkt.left_y || pkt.right_x || pkt.right_y || pkt.buttons;
        bool changed  = (active != prev_active) || (pkt.buttons != prev_buttons);
        bool do_send  = active || changed || (tick % idle_send_every == 0);
        prev_active   = active;
        prev_buttons  = pkt.buttons;

        if (do_send) {
            pkt.seq++;
            esp_err_t err = esp_now_send(BROADCAST_ADDR, (const uint8_t *)&pkt, sizeof(pkt));
            if (err != ESP_OK) {
                ESP_LOGW(TAG, "esp_now_send: %s", esp_err_to_name(err));
            }
        }

        /* Stream telemetry to the host, decimated to the configured rate. */
        if (cli_stream_enabled()) {
            uint16_t hz = g_config.stream_hz ? g_config.stream_hz : 1;
            uint32_t every = LOOP_HZ / hz;
            if (every < 1) every = 1;
            if (tick % every == 0) {
                char buf[200];
                snprintf(buf, sizeof(buf),
                    "{\"t\":\"tlm\",\"raw\":[%u,%u,%u,%u],\"n\":[%d,%d,%d,%d],"
                    "\"btn\":%u,\"seq\":%lu}",
                    raw[AX_LX], raw[AX_LY], raw[AX_RX], raw[AX_RY],
                    n[AX_LX], n[AX_LY], n[AX_RX], n[AX_RY],
                    pkt.buttons, (unsigned long)pkt.seq);
                cli_emit(buf);
            }
        }

        tick++;
        vTaskDelay(pdMS_TO_TICKS(SEND_PERIOD_MS));
    }
}
