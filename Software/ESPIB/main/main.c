/*
 * ESPIB: bridge between the GPIB bus and VXI-11 clients on the network or
 * programs on the USB port
 */
#include "esp_event.h"
#include "esp_netif.h"
#include "gpib.h"
#include "services.h"
#include "terminal.h"
#include "wifi.h"
#include "wifi_command.h"

void app_main(void)
{
    ESP_ERROR_CHECK(gpib_init());
    ESP_ERROR_CHECK(terminal_start());

    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    ESP_ERROR_CHECK(wifi_init());
    terminal_add_command(&wifi_command);
    ESP_ERROR_CHECK(services_start());
}
