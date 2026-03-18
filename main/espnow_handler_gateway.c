/*
 * espnow_handler_gateway.c
 *
 * Receive-only ESP-NOW handler for the sensor gateway.
 *
 * Responsibilities:
 *  - Initialise WiFi in station mode and connect to the configured AP.
 *  - After connection, read the ACTUAL operating channel (the AP's channel)
 *    and store it.  This is the value the sensor nodes must also use.
 *  - Initialise ESP-NOW and register the low-level receive callback.
 *  - Accept frames from ANY sender by using a broadcast peer entry whose
 *    channel is set to 0 (= "current WiFi channel") so it always tracks
 *    the AP channel rather than the static CONFIG_ESPNOW_CHANNEL value.
 *  - Forward every received frame to the application callback registered
 *    via espnow_set_recv_callback() (used by mqtt_handler).
 *
 * ── Channel alignment note ────────────────────────────────────────────
 * Because the gateway is connected to a WiFi AP, its radio is LOCKED to
 * the AP's channel.  ESP-NOW shares that same radio.  Sensor nodes MUST
 * transmit on this same channel.  The actual channel is printed at boot
 * with the tag [ESPNOW CHANNEL] so you can set the sensor's
 * CONFIG_ESPNOW_CHANNEL menuconfig entry to match.
 * ─────────────────────────────────────────────────────────────────────
 */

#include "espnow_handler_gateway.h"

#include <stdlib.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "freertos/event_groups.h"

#include "esp_log.h"
#include "esp_now.h"
#include "esp_wifi.h"
#include "esp_netif.h"
#include "esp_event.h"
#include "esp_mac.h"
#include "lwip/ip4_addr.h"

static const char *TAG = "espnow_handler";

/* Queue depth: number of frames that can be buffered between the WiFi
 * callback and the processing task. Increase if sensor nodes burst.  */
#define RX_QUEUE_SIZE 8

/* Internal message passed through the queue.                          */
typedef struct {
    uint8_t  mac_addr[ESP_NOW_ETH_ALEN];
    uint8_t *data;
    int      data_len;
} espnow_rx_event_t;

static QueueHandle_t          s_rx_queue    = NULL;
static espnow_recv_callback_t s_app_recv_cb = NULL;

/* Actual AP channel learned after WiFi connect; used for diagnostics
 * and for the ESP-NOW peer entry.  0 means "not yet known".          */
static uint8_t s_actual_channel = 0;

/* ────────────────────────────────────────────────────────────────────
 * Public: register application callback
 * ──────────────────────────────────────────────────────────────────── */

void espnow_set_recv_callback(espnow_recv_callback_t cb)
{
    s_app_recv_cb = cb;
}

/* ────────────────────────────────────────────────────────────────────
 * WiFi connection helpers
 * ──────────────────────────────────────────────────────────────────── */

#define WIFI_CONNECTED_BIT BIT0
#define WIFI_FAIL_BIT      BIT1
#define WIFI_MAX_RETRY     10

static EventGroupHandle_t s_wifi_event_group = NULL;
static int                s_retry_count      = 0;

static void wifi_event_handler(void            *arg,
                                esp_event_base_t event_base,
                                int32_t          event_id,
                                void            *event_data)
{
    if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_START) {
        esp_wifi_connect();

    } else if (event_base == WIFI_EVENT &&
               event_id == WIFI_EVENT_STA_DISCONNECTED) {
        if (s_retry_count < WIFI_MAX_RETRY) {
            esp_wifi_connect();
            s_retry_count++;
            ESP_LOGW(TAG, "WiFi disconnected – retry %d/%d",
                     s_retry_count, WIFI_MAX_RETRY);
        } else {
            ESP_LOGE(TAG, "WiFi: max retries reached");
            xEventGroupSetBits(s_wifi_event_group, WIFI_FAIL_BIT);
        }

    } else if (event_base == IP_EVENT &&
               event_id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t *event = (ip_event_got_ip_t *)event_data;
        ESP_LOGI(TAG, "Got IP: " IPSTR, IP2STR(&event->ip_info.ip));
        s_retry_count = 0;
        xEventGroupSetBits(s_wifi_event_group, WIFI_CONNECTED_BIT);
    }
}

/* ────────────────────────────────────────────────────────────────────
 * WiFi init – connects to AP and blocks until IP is assigned
 * ──────────────────────────────────────────────────────────────────── */

void example_wifi_init(void)
{
    s_wifi_event_group = xEventGroupCreate();

    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());

    /* Create the default STA netif so DHCP runs automatically.        */
    esp_netif_create_default_wifi_sta();

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));

    /* Register handlers for both WiFi and IP events.                  */
    esp_event_handler_instance_t h_wifi, h_ip;
    ESP_ERROR_CHECK(esp_event_handler_instance_register(
        WIFI_EVENT, ESP_EVENT_ANY_ID, wifi_event_handler, NULL, &h_wifi));
    ESP_ERROR_CHECK(esp_event_handler_instance_register(
        IP_EVENT, IP_EVENT_STA_GOT_IP, wifi_event_handler, NULL, &h_ip));

    ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_RAM));
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));

    wifi_config_t wifi_cfg = {
        .sta = {
            .ssid        = CONFIG_EXAMPLE_WIFI_SSID,
            .password    = CONFIG_EXAMPLE_WIFI_PASSWORD,
            .scan_method = WIFI_ALL_CHANNEL_SCAN,
            .sort_method = WIFI_CONNECT_AP_BY_SIGNAL,
            .threshold.rssi     = -127,
            .threshold.authmode = WIFI_AUTH_OPEN,
        },
    };
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &wifi_cfg));
    ESP_ERROR_CHECK(esp_wifi_start());

    /* Block until connected (or failed).                              */
    EventBits_t bits = xEventGroupWaitBits(
        s_wifi_event_group,
        WIFI_CONNECTED_BIT | WIFI_FAIL_BIT,
        pdFALSE, pdFALSE,
        portMAX_DELAY);

    if (bits & WIFI_CONNECTED_BIT) {
        ESP_LOGI(TAG, "Connected to AP: %s", CONFIG_EXAMPLE_WIFI_SSID);
    } else {
        ESP_LOGE(TAG, "Failed to connect to AP: %s",
                 CONFIG_EXAMPLE_WIFI_SSID);
    }

    /* Handlers no longer needed after connection.                     */
    esp_event_handler_instance_unregister(IP_EVENT,   IP_EVENT_STA_GOT_IP, h_ip);
    esp_event_handler_instance_unregister(WIFI_EVENT, ESP_EVENT_ANY_ID,    h_wifi);
    vEventGroupDelete(s_wifi_event_group);

    /* ── Read and store the ACTUAL operating channel ──────────────────
     * The gateway's channel is dictated by the AP it is connected to.
     * Attempting to override it with esp_wifi_set_channel() while STA
     * is associated returns ESP_FAIL.  We read it instead and require
     * sensor nodes to match it via their CONFIG_ESPNOW_CHANNEL setting.
     * ────────────────────────────────────────────────────────────────*/
    wifi_second_chan_t second;
    esp_wifi_get_channel(&s_actual_channel, &second);

    /* Gateway own MAC – print so operator can verify sensor's hardcoded
     * gateway_mac matches this device.                                */
    uint8_t own_mac[6];
    esp_wifi_get_mac(WIFI_IF_STA, own_mac);

    ESP_LOGW(TAG,
             "╔══════════════════════════════════════════════════╗");
    ESP_LOGW(TAG,
             "║          GATEWAY DIAGNOSTIC INFORMATION          ║");
    ESP_LOGW(TAG,
             "║  Gateway MAC : " MACSTR "              ║",
             MAC2STR(own_mac));
    ESP_LOGW(TAG,
             "║  AP channel  : %2d  (sensor CONFIG_ESPNOW_CHANNEL ║",
             s_actual_channel);
    ESP_LOGW(TAG,
             "║               must equal this value)            ║");
    ESP_LOGW(TAG,
             "╚══════════════════════════════════════════════════╝");

#if CONFIG_ESPNOW_ENABLE_LONG_RANGE
    ESP_ERROR_CHECK(esp_wifi_set_protocol(
        ESPNOW_WIFI_IF,
        WIFI_PROTOCOL_11B | WIFI_PROTOCOL_11G |
        WIFI_PROTOCOL_11N | WIFI_PROTOCOL_LR));
#endif
}

/* ────────────────────────────────────────────────────────────────────
 * ESP-NOW receive callback (runs in WiFi task – must be fast)
 * ──────────────────────────────────────────────────────────────────── */

static void espnow_recv_cb(const esp_now_recv_info_t *recv_info,
                            const uint8_t             *data,
                            int                        len)
{
    if (recv_info == NULL || data == NULL || len <= 0) {
        ESP_LOGE(TAG, "Invalid receive callback arguments");
        return;
    }

    espnow_rx_event_t evt;
    memcpy(evt.mac_addr, recv_info->src_addr, ESP_NOW_ETH_ALEN);

    evt.data = malloc(len);
    if (evt.data == NULL) {
        ESP_LOGE(TAG, "malloc failed for incoming frame (%d bytes)", len);
        return;
    }
    memcpy(evt.data, data, len);
    evt.data_len = len;

    if (xQueueSend(s_rx_queue, &evt, 0) != pdTRUE) {
        ESP_LOGW(TAG, "RX queue full – dropping frame from "
                      MACSTR, MAC2STR(evt.mac_addr));
        free(evt.data);
    }
}

/* ────────────────────────────────────────────────────────────────────
 * RX processing task
 * ──────────────────────────────────────────────────────────────────── */

/* ────────────────────────────────────────────────────────────────────
 * is_json_payload()
 *
 * A received frame is a sensor JSON payload if and only if:
 *   • It starts with '{'
 *   • It ends with '}'
 *   • Every byte is a printable ASCII character or common whitespace
 *
 * This filters out binary walkie-talkie frames (discovery broadcasts,
 * PTT control packets, and raw PCM audio frames – all 260-byte packed
 * structs that start with a low-value type byte 0x00-0x03) which share
 * the same ESP-NOW channel and would otherwise be forwarded to MQTT as
 * unintelligible symbol strings.
 * ──────────────────────────────────────────────────────────────────── */
static bool is_json_payload(const uint8_t *data, int len)
{
    if (len < 2) return false;
    if (data[0] != '{' || data[len - 1] != '}') return false;

    for (int i = 0; i < len; i++) {
        uint8_t c = data[i];
        /* Allow printable ASCII (0x20–0x7E) plus tab, CR, LF          */
        if (c < 0x20 && c != '\t' && c != '\r' && c != '\n') return false;
        if (c > 0x7E) return false;
    }
    return true;
}

/* ────────────────────────────────────────────────────────────────────
 * RX processing task
 * ──────────────────────────────────────────────────────────────────── */

static void espnow_rx_task(void *arg)
{
    espnow_rx_event_t evt;

    while (xQueueReceive(s_rx_queue, &evt, portMAX_DELAY) == pdTRUE) {

        ESP_LOGI(TAG, "Frame from " MACSTR " – %d bytes",
                 MAC2STR(evt.mac_addr), evt.data_len);

        /* Only forward frames that are valid JSON sensor payloads.
         * Binary walkie-talkie frames (discovery, control, audio) share
         * this channel and must be silently discarded here.            */
        if (!is_json_payload(evt.data, evt.data_len)) {
            ESP_LOGD(TAG, "Non-JSON frame discarded (first byte=0x%02x, len=%d)",
                     evt.data[0], evt.data_len);
            free(evt.data);
            continue;
        }

        if (s_app_recv_cb != NULL) {
            s_app_recv_cb(evt.mac_addr, evt.data, evt.data_len);
        } else {
            ESP_LOGW(TAG, "No app callback registered – frame discarded");
        }

        free(evt.data);
    }
}

/* ────────────────────────────────────────────────────────────────────
 * Public init
 * ──────────────────────────────────────────────────────────────────── */

esp_err_t example_espnow_init(void)
{
    s_rx_queue = xQueueCreate(RX_QUEUE_SIZE, sizeof(espnow_rx_event_t));
    if (s_rx_queue == NULL) {
        ESP_LOGE(TAG, "Failed to create RX queue");
        return ESP_FAIL;
    }

    ESP_ERROR_CHECK(esp_now_init());
    ESP_ERROR_CHECK(esp_now_register_recv_cb(espnow_recv_cb));

    /* ── PMK ────────────────────────────────────────────────
     * CONFIG_ESPNOW_PMK is always defined by Kconfig (it has a default
     * value), so a bare #ifdef is sufficient.  The empty-string guard
     * is done at runtime with strlen() -- sizeof() cannot be used inside
     * a preprocessor #if because the preprocessor has no knowledge of
     * C operators.
     * ─────────────────────────────────────────────────────────*/
#ifdef CONFIG_ESPNOW_PMK
    if (strlen(CONFIG_ESPNOW_PMK) > 0) {
        ESP_ERROR_CHECK(esp_now_set_pmk((uint8_t *)CONFIG_ESPNOW_PMK));
        ESP_LOGI(TAG, "ESP-NOW PMK set");
    }
#endif

    /* ── Broadcast peer ─────────────────────────────────────────────
     * Registering the broadcast address as a peer with channel = 0
     * (meaning "use the current WiFi channel") lets the gateway receive
     * ESP-NOW frames from any sender without needing per-sensor
     * registration.
     *
     * BUG FIX: previously used CONFIG_ESPNOW_CHANNEL (default 1) which
     * does NOT match the actual AP channel the gateway is locked to.
     * Using channel = 0 fixes this – ESP-NOW always uses whichever
     * channel WiFi is currently operating on.
     * ─────────────────────────────────────────────────────────────*/
    esp_now_peer_info_t *peer = malloc(sizeof(esp_now_peer_info_t));
    if (peer == NULL) {
        ESP_LOGE(TAG, "Failed to allocate peer info");
        esp_now_deinit();
        vQueueDelete(s_rx_queue);
        return ESP_FAIL;
    }
    memset(peer, 0, sizeof(esp_now_peer_info_t));
    peer->channel = 0;               /* 0 = current WiFi channel       */
    peer->ifidx   = ESPNOW_WIFI_IF;
    peer->encrypt = false;
    memset(peer->peer_addr, 0xFF, ESP_NOW_ETH_ALEN); /* broadcast MAC  */
    ESP_ERROR_CHECK(esp_now_add_peer(peer));
    free(peer);

    /* Start the frame-processing task.                                */
    xTaskCreate(espnow_rx_task, "espnow_rx", 4096, NULL, 5, NULL);

    ESP_LOGI(TAG,
             "ESP-NOW receive-only gateway ready.  "
             "Operating on AP channel: %d.  "
             "Sensor CONFIG_ESPNOW_CHANNEL must equal %d.",
             s_actual_channel, s_actual_channel);

    return ESP_OK;
}