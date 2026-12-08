idf_component_register(SRCS "brain_link.c" "link_bench.c" "link_config.c" "link_station.c"
                       INCLUDE_DIRS "include"
                       PRIV_REQUIRES storage intelligence esp_https_server esp_http_client esp_wifi esp_netif esp_event esp_timer json
                                     nvs_flash nvs_sec_provider efuse mbedtls
                       EMBED_TXTFILES "dashboard.html" "dashboard.js")
