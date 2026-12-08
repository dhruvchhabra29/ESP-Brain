idf_component_register(SRCS "vpn_client.c" "vpn_wireguard.c"
                       INCLUDE_DIRS "include"
                       PRIV_REQUIRES mbedtls esp_netif esp_wifi esp_event nvs_flash lwip esp_timer log)