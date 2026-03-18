idf_component_register(SRCS "main_gateway.c" "mqtt_handler_gateway.c" "espnow_handler_gateway.c"
                    PRIV_REQUIRES nvs_flash esp_event esp_netif esp_wifi log mqtt             # for esp_mqtt_client_*
                    INCLUDE_DIRS ".")
