/*
 * controller_check.ino — ESP-NOW receiver to verify the ESP-NOW Controller.
 *
 * Flash this onto a SECOND ESP32 (any Arduino-supported ESP32 / ESP32-S3).
 * It listens for the controller's broadcast, decodes the packet, and prints
 * live axis/button values plus link health (rate, sequence gaps) so you can
 * confirm the controller is transmitting correct, gap-free data.
 *
 * Wire format and channel are kept in sync with the controller firmware:
 *   - include/controller_packet.h  (struct + version + scale)
 *   - src/main.c                   (WIFI_CHANNEL, WIFI_MODE_STA, broadcast)
 *
 * Board: select your ESP32 board in the Arduino IDE. Serial monitor @ 115200.
 */

#include <Arduino.h>
#include <WiFi.h>
#include <esp_now.h>
#include <esp_wifi.h>

/* ---- must match the controller ---------------------------------------- */
#define WIFI_CHANNEL 1
#define CONTROLLER_PACKET_VERSION 2
#define AXIS_FULL_SCALE 1000
#define BTN_LEFT  (1u << 0)
#define BTN_RIGHT (1u << 1)

typedef struct __attribute__((packed)) {
    uint8_t  version;
    uint8_t  buttons;
    int16_t  left_x;
    int16_t  left_y;
    int16_t  right_x;
    int16_t  right_y;
    uint32_t seq;
} controller_packet_t;

static_assert(sizeof(controller_packet_t) == 14,
              "packet layout drifted from the controller firmware");
/* ----------------------------------------------------------------------- */

// Shared with the print loop; written from the ESP-NOW receive callback.
static volatile bool     g_have_packet = false;
static controller_packet_t g_last;
static uint8_t           g_last_mac[6];

static volatile uint32_t g_rx_count   = 0;   // total valid packets
static volatile uint32_t g_bad_ver    = 0;   // version mismatches
static volatile uint32_t g_bad_len    = 0;   // wrong-size frames
static volatile uint32_t g_gaps       = 0;   // dropped-packet events
static volatile uint32_t g_lost       = 0;   // total packets missed
static volatile uint32_t g_last_seq   = 0;
static volatile bool     g_seq_valid  = false;

// Arduino cores differ in the recv-callback signature. Newer (IDF5 / esp32
// core 3.x) pass esp_now_recv_info_t*; older pass a bare MAC pointer.
#if defined(ESP_NOW_RECV_INFO_STRUCT) || (ESP_ARDUINO_VERSION >= ESP_ARDUINO_VERSION_VAL(3, 0, 0))
static void on_recv(const esp_now_recv_info_t *info, const uint8_t *data, int len) {
    const uint8_t *mac = info->src_addr;
#else
static void on_recv(const uint8_t *mac, const uint8_t *data, int len) {
#endif
    if (len != (int)sizeof(controller_packet_t)) {
        g_bad_len++;
        return;
    }

    controller_packet_t pkt;
    memcpy(&pkt, data, sizeof(pkt));

    if (pkt.version != CONTROLLER_PACKET_VERSION) {
        g_bad_ver++;
        return;
    }

    if (g_seq_valid) {
        uint32_t expected = g_last_seq + 1;
        if (pkt.seq != expected) {
            // Count forward gaps only; ignore reordering/restarts.
            if (pkt.seq > expected) {
                g_gaps++;
                g_lost += (pkt.seq - expected);
            }
        }
    }
    g_last_seq  = pkt.seq;
    g_seq_valid = true;

    memcpy((void *)&g_last, &pkt, sizeof(pkt));
    memcpy(g_last_mac, mac, 6);
    g_rx_count++;
    g_have_packet = true;
}

void setup() {
    Serial.begin(115200);
    delay(300);
    Serial.println();
    Serial.println("=== ESP-NOW controller check (receiver) ===");

    WiFi.mode(WIFI_STA);
    WiFi.disconnect();  // ensure we're not chasing an AP off-channel

    // Pin the radio to the controller's channel — ESP-NOW peers must match.
    esp_wifi_set_promiscuous(true);
    esp_wifi_set_channel(WIFI_CHANNEL, WIFI_SECOND_CHAN_NONE);
    esp_wifi_set_promiscuous(false);

    Serial.print("Receiver STA MAC: ");
    Serial.println(WiFi.macAddress());
    Serial.printf("Listening on channel %d\n", WIFI_CHANNEL);

    if (esp_now_init() != ESP_OK) {
        Serial.println("ESP-NOW init FAILED — halting");
        while (true) delay(1000);
    }
    esp_now_register_recv_cb(on_recv);

    // Broadcast frames are received without registering a peer, but adding
    // the broadcast peer mirrors the receiver quick-start in the README.
    esp_now_peer_info_t peer = {};
    memset(peer.peer_addr, 0xFF, 6);
    peer.channel = WIFI_CHANNEL;
    peer.ifidx   = WIFI_IF_STA;
    peer.encrypt = false;
    esp_now_add_peer(&peer);

    Serial.println("Waiting for controller broadcast...");
}

static void mac_to_str(const uint8_t *m, char *out) {
    sprintf(out, "%02X:%02X:%02X:%02X:%02X:%02X", m[0], m[1], m[2], m[3], m[4], m[5]);
}

void loop() {
    static uint32_t last_print_ms = 0;
    static uint32_t last_count    = 0;
    static bool     announced     = false;

    const uint32_t now = millis();
    if (now - last_print_ms < 500) return;

    // Snapshot shared state.
    noInterrupts();
    const bool     have  = g_have_packet;
    controller_packet_t p = g_last;
    uint8_t mac[6]; memcpy(mac, g_last_mac, 6);
    const uint32_t rx    = g_rx_count;
    const uint32_t gaps  = g_gaps;
    const uint32_t lost  = g_lost;
    const uint32_t bver  = g_bad_ver;
    const uint32_t blen  = g_bad_len;
    interrupts();

    const uint32_t dt   = now - last_print_ms;
    const uint32_t rate = (dt > 0) ? ((rx - last_count) * 1000UL) / dt : 0;
    last_print_ms = now;
    last_count    = rx;

    if (!have) {
        Serial.println("[no packets yet] check controller power, channel, and proximity");
        return;
    }

    if (!announced) {
        char macs[18];
        mac_to_str(mac, macs);
        Serial.printf("Locked onto controller %s (packet v%u)\n", macs, p.version);
        announced = true;
    }

    Serial.printf(
        "L(%5d,%5d) R(%5d,%5d)  BTN[%c%c]  seq=%-8u  %2lu Hz  rx=%u gaps=%u lost=%u badver=%u badlen=%u\n",
        p.left_x, p.left_y, p.right_x, p.right_y,
        (p.buttons & BTN_LEFT)  ? 'L' : '-',
        (p.buttons & BTN_RIGHT) ? 'R' : '-',
        p.seq, (unsigned long)rate, rx, gaps, lost, bver, blen);
}
