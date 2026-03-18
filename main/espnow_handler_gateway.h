/*
 * espnow_example.h
 *
 * Receive-only ESP-NOW gateway interface.
 *
 * This device only listens for ESP-NOW frames from sensor nodes.
 * It never transmits ESP-NOW data, so all send-side structs and
 * peer-election logic have been removed.
 */

#ifndef ESPNOW_HANDLER_GATEWAY_H
#define ESPNOW_HANDLER_GATEWAY_H

#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "esp_event.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_now.h"
#include "esp_err.h"

/* ------------------------------------------------------------------ */
/*  WiFi mode (configured via menuconfig)                              */
/* ------------------------------------------------------------------ */
#if CONFIG_ESPNOW_WIFI_MODE_STATION
#define ESPNOW_WIFI_MODE WIFI_MODE_STA
#define ESPNOW_WIFI_IF   ESP_IF_WIFI_STA
#else
#define ESPNOW_WIFI_MODE WIFI_MODE_AP
#define ESPNOW_WIFI_IF   ESP_IF_WIFI_AP
#endif

/* ------------------------------------------------------------------ */
/*  Application-level receive callback                                  */
/*                                                                      */
/*  Fired for every ESP-NOW frame that arrives, regardless of whether  */
/*  the sender is already in the peer list.                            */
/*                                                                      */
/*  mac_addr   – 6-byte source MAC                                     */
/*  data       – raw frame bytes as sent by the remote node            */
/*  data_len   – length in bytes                                       */
/*                                                                      */
/*  Called from the espnow_rx_task context – keep it short or hand     */
/*  work off to another queue.                                         */
/* ------------------------------------------------------------------ */
typedef void (*espnow_recv_callback_t)(const uint8_t *mac_addr,
                                       const uint8_t *data,
                                       int            data_len);

/**
 * @brief Register the application receive callback.
 *        Safe to call before or after example_espnow_init().
 *        Pass NULL to stop forwarding.
 */
void espnow_set_recv_callback(espnow_recv_callback_t cb);

/* ------------------------------------------------------------------ */
/*  Init (implemented in espnow_handler.c)                             */
/* ------------------------------------------------------------------ */
void      example_wifi_init(void);
esp_err_t example_espnow_init(void);

#endif /* ESPNOW_EXAMPLE_H */