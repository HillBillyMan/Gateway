/*
 * mqtt_handler.c
 *
 * MQTT5 client for the ESP-NOW → MQTT gateway.
 * Connects to the broker defined by CONFIG_BROKER_URL (set via menuconfig).
 * Publishes received ESP-NOW frames to:
 *
 *   espnow/gateway/<AABBCCDDEEFF>
 *
 * where <AABBCCDDEEFF> is the 12-character uppercase hex MAC of the sender.
 */

#include "mqtt_handler_gateway.h"

#include <stdio.h>
#include <string.h>

#include "esp_log.h"
#include "mqtt_client.h"

static const char *TAG = "mqtt_handler";

/* Shared client handle; written once in mqtt_handler_init(). */
static esp_mqtt_client_handle_t s_mqtt_client = NULL;

/* Simple flag so mqtt_publish_espnow_data() can gate on connectivity. */
static volatile bool s_mqtt_connected = false;

/* ------------------------------------------------------------------ */
/*  Internal helpers                                                    */
/* ------------------------------------------------------------------ */

/**
 * Convert a 6-byte MAC address to a 12-character uppercase hex string.
 * out_buf must be at least 13 bytes (12 hex chars + NUL terminator).
 */
static void mac_to_hex_str(const uint8_t *mac, char *out_buf)
{
    snprintf(out_buf, 13, "%02X%02X%02X%02X%02X%02X",
             mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
}

/* ------------------------------------------------------------------ */
/*  MQTT event handler                                                  */
/* ------------------------------------------------------------------ */

static void mqtt_event_handler(void            *handler_args,
                               esp_event_base_t base,
                               int32_t          event_id,
                               void            *event_data)
{
    esp_mqtt_event_handle_t event  = event_data;
    (void)handler_args;
    (void)base;

    switch ((esp_mqtt_event_id_t)event_id) {

    case MQTT_EVENT_CONNECTED:
        ESP_LOGI(TAG, "MQTT broker connected");
        s_mqtt_connected = true;
        break;

    case MQTT_EVENT_DISCONNECTED:
        ESP_LOGW(TAG, "MQTT broker disconnected – will auto-reconnect");
        s_mqtt_connected = false;
        break;

    case MQTT_EVENT_PUBLISHED:
        ESP_LOGD(TAG, "MQTT publish confirmed, msg_id=%d", event->msg_id);
        break;

    case MQTT_EVENT_ERROR:
        ESP_LOGE(TAG, "MQTT error event");
        if (event->error_handle->error_type == MQTT_ERROR_TYPE_TCP_TRANSPORT) {
            ESP_LOGE(TAG, "  TCP transport errno: %d",
                     event->error_handle->esp_transport_sock_errno);
        }
        break;

    default:
        ESP_LOGD(TAG, "Unhandled MQTT event id: %" PRId32, event_id);
        break;
    }
}

/* ------------------------------------------------------------------ */
/*  Public API                                                          */
/* ------------------------------------------------------------------ */

esp_err_t mqtt_handler_init(void)
{
    esp_mqtt_client_config_t mqtt_cfg = {
        .broker.address.uri          = CONFIG_BROKER_URL,
        .session.protocol_ver        = MQTT_PROTOCOL_V_5,
        /* Keep connection alive; the gateway is a long-running process. */
        .session.keepalive           = 30,
        .network.reconnect_timeout_ms = 5000,
    };

    s_mqtt_client = esp_mqtt_client_init(&mqtt_cfg);
    if (s_mqtt_client == NULL) {
        ESP_LOGE(TAG, "Failed to create MQTT client");
        return ESP_FAIL;
    }

    ESP_ERROR_CHECK(
        esp_mqtt_client_register_event(s_mqtt_client,
                                       ESP_EVENT_ANY_ID,
                                       mqtt_event_handler,
                                       NULL));

    ESP_ERROR_CHECK(esp_mqtt_client_start(s_mqtt_client));

    ESP_LOGI(TAG, "MQTT client started – broker: %s", CONFIG_BROKER_URL);
    return ESP_OK;
}

esp_err_t mqtt_publish_espnow_data(const uint8_t *mac_addr,
                                   const uint8_t *data,
                                   int            data_len)
{
    if (!s_mqtt_connected) {
        ESP_LOGW(TAG, "MQTT not connected – dropping frame from "
                      "%02X:%02X:%02X:%02X:%02X:%02X",
                 mac_addr[0], mac_addr[1], mac_addr[2],
                 mac_addr[3], mac_addr[4], mac_addr[5]);
        return ESP_FAIL;
    }

    /* Build the unique per-device topic. */
    char mac_str[13];   /* 12 hex chars + NUL */
    char topic[48];     /* "espnow/gateway/" (15) + 12 + NUL */
    mac_to_hex_str(mac_addr, mac_str);
    snprintf(topic, sizeof(topic), "espnow/gateway/%s", mac_str);

    int msg_id = esp_mqtt_client_publish(s_mqtt_client,
                                         topic,
                                         (const char *)data,
                                         data_len,
                                         /*qos*/ 1,
                                         /*retain*/ 0);
    if (msg_id < 0) {
        ESP_LOGE(TAG, "esp_mqtt_client_publish failed for topic %s", topic);
        return ESP_FAIL;
    }

    ESP_LOGI(TAG, "Published %d bytes → %s (msg_id=%d)",
             data_len, topic, msg_id);
    return ESP_OK;
}