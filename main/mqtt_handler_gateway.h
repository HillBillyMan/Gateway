/*
 * mqtt_handler.h
 *
 * Manages the MQTT5 client lifecycle and exposes a publish function
 * for forwarding ESP-NOW payloads to the broker.
 *
 * Topic format: espnow/gateway/<AABBCCDDEEFF>
 * where <AABBCCDDEEFF> is the sender's MAC address (uppercase, no colons).
 */

#ifndef MQTT_HANDLER_GATEWAY_H
#define MQTT_HANDLER_GATEWAY_H

#include <stdint.h>
#include "esp_err.h"

/**
 * @brief Initialise the MQTT5 client and begin connecting to the broker.
 *        Must be called after WiFi/network is up.
 *
 * @return ESP_OK on success, ESP_FAIL if the client could not be created.
 */
esp_err_t mqtt_handler_init(void);

/**
 * @brief Publish an ESP-NOW payload to the broker.
 *        Topic: espnow/gateway/<MAC>
 *        QoS  : 1  (at-least-once)
 *
 * @param mac_addr  6-byte sender MAC address.
 * @param data      Raw payload bytes (may be binary).
 * @param data_len  Length of payload in bytes.
 *
 * @return ESP_OK if the message was queued for delivery, ESP_FAIL otherwise
 *         (e.g. client not yet connected).
 */
esp_err_t mqtt_publish_espnow_data(const uint8_t *mac_addr,
                                   const uint8_t *data,
                                   int            data_len);

#endif /* MQTT_HANDLER_H */