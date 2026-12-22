idf_component_register(SRCS "main.c" "rf_learning.c" INCLUDE_DIRS "." EMBED_TXTFILES "index.html"
    REQUIRES esp_driver_rmt esp_wifi esp_netif esp_event esp_http_server mqtt nvs_flash json esp_timer esp_hw_support)
