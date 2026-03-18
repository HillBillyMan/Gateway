/*
 * main.c  –  ESP-NOW → MQTT Sensor Gateway
 *
 * Receives sensor data from ESP-NOW nodes and forwards each payload
 * to a unique MQTT topic:
 *
 *   espnow/gateway/<AABBCCDDEEFF>
 *
 * where <AABBCCDDEEFF> is the sender's MAC address (uppercase, no colons).
 */

#include "nvs_flash.h"
#include "esp_log.h"

#include "espnow_handler_gateway.h"
#include "mqtt_handler_gateway.h"

static const char *TAG = "gateway_main";

/* ------------------------------------------------------------------ */
/*  ESP-NOW → MQTT forwarding glue                                      */
/* ------------------------------------------------------------------ */

static void forward_to_mqtt(const uint8_t *mac_addr,
                             const uint8_t *payload,
                             int            payload_len)
{
    ESP_LOGD(TAG, "Forwarding %d bytes from " MACSTR " → MQTT",
             payload_len, MAC2STR(mac_addr));

    mqtt_publish_espnow_data(mac_addr, payload, payload_len);
}

/* ------------------------------------------------------------------ */
/*  app_main                                                            */
/* ------------------------------------------------------------------ */

void app_main(void)
{
    /* 1. NVS – required by WiFi. */
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES ||
        ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ret = nvs_flash_init();
    }
    ESP_ERROR_CHECK(ret);

    /* 2. WiFi – must come before both MQTT and ESP-NOW. */
    example_wifi_init();
    ESP_LOGI(TAG, "WiFi initialised");

    /* 3. MQTT client – connects to CONFIG_BROKER_URL in the background.
     *    Frames received before the broker connection is ready are dropped
     *    with a warning. Add a local queue here if guaranteed delivery
     *    is required. */
    ESP_ERROR_CHECK(mqtt_handler_init());
    ESP_LOGI(TAG, "MQTT client started");

    /* 4. ESP-NOW – begin peer discovery and frame reception. */
    ESP_ERROR_CHECK(example_espnow_init());
    ESP_LOGI(TAG, "ESP-NOW initialised");

    /* 5. Wire ESP-NOW receive events to MQTT publish. */
    espnow_set_recv_callback(forward_to_mqtt);
    ESP_LOGI(TAG, "Gateway running – topics: espnow/gateway/<MAC>");
}