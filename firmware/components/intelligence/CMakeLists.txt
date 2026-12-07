idf_component_register(SRCS "brain_intelligence.c" "nim_bench.c" "ai_mock.c"
                       INCLUDE_DIRS "include"
                       PRIV_REQUIRES json esp_http_client esp_wifi esp_netif esp_event esp_timer
                                     mbedtls nvs_flash heap storage)
