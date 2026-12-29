idf_component_register(SRCS "main.c" "services.c" "wifi.c" "wifi_command.c"
                       PRIV_REQUIRES onc_rpc portmapper vxi11 gpib terminal
                                     esp_event esp_netif esp_timer esp_wifi nvs_flash
                       INCLUDE_DIRS "")
