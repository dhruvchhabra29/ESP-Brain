idf_component_register(SRCS "brain_link.c"
                       INCLUDE_DIRS "include"
                       PRIV_REQUIRES storage intelligence esp_https_server esp_wifi esp_netif esp_event esp_timer json
                       EMBED_TXTFILES "dashboard.html" "dashboard.js")
