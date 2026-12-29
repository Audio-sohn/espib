#include <stdio.h>
#include <string.h>
#include "esp_check.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "nvs_flash.h"
#include "wifi.h"

#define RETRY_US     (2 * 1000 * 1000)
#define MAX_RECORDS  20

static const char *TAG = "wifi";
static esp_timer_handle_t retry_timer;
static esp_netif_t       *netif;
static bool               started;

/* Written by the event task */
static volatile bool connected;
static volatile int  last_reason;

/* Written by the caller, keeps the event task from connecting */
static volatile bool paused = true;

static void connect(void *arg)
{
    if (!paused && !connected) {
        esp_wifi_connect();     /* fails if an attempt is already running */
    }
}

static void on_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        connect(NULL);
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_CONNECTED) {
        connected = true;
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        const wifi_event_sta_disconnected_t *e = data;
        connected = false;
        if (!paused && e->reason != WIFI_REASON_ASSOC_LEAVE) {      /* not by ourselves */
            last_reason = e->reason;
            ESP_LOGW(TAG, "not connected, reason %d", e->reason);
        }
        esp_timer_start_once(retry_timer, RETRY_US);    /* fails if already running */
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        const ip_event_got_ip_t *e = data;
        last_reason = 0;
        ESP_LOGI(TAG, "address " IPSTR, IP2STR(&e->ip_info.ip));
    }
}

static esp_err_t start(void)
{
    ESP_RETURN_ON_ERROR(esp_wifi_start(), TAG, "start");
    started = true;
    return esp_wifi_set_ps(WIFI_PS_NONE);   /* power save adds 100 ms and more per request */
}

/* Also ends an attempt to connect, which would block a change of the network */
static esp_err_t stop(void)
{
    paused = true;
    ESP_RETURN_ON_ERROR(esp_wifi_stop(), TAG, "stop");
    started = false;
    connected = false;
    last_reason = 0;
    return ESP_OK;
}

esp_err_t wifi_init(void)
{
    /* The memory holds the network and the RF calibration. If it is unusable, start over. */
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_RETURN_ON_ERROR(nvs_flash_erase(), TAG, "nvs erase");
        err = nvs_flash_init();
    }
    ESP_RETURN_ON_ERROR(err, TAG, "nvs");

    const esp_timer_create_args_t timer = { .callback = connect, .name = "wifi_retry" };
    ESP_RETURN_ON_ERROR(esp_timer_create(&timer, &retry_timer), TAG, "timer");

    netif = esp_netif_create_default_wifi_sta();
    ESP_RETURN_ON_ERROR(esp_netif_set_hostname(netif, "espib"), TAG, "hostname");

    const wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
    ESP_RETURN_ON_ERROR(esp_wifi_init(&init), TAG, "init");
    ESP_RETURN_ON_ERROR(esp_wifi_set_storage(WIFI_STORAGE_FLASH), TAG, "storage");
    ESP_RETURN_ON_ERROR(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_event, NULL),
                        TAG, "events");
    ESP_RETURN_ON_ERROR(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_event, NULL),
                        TAG, "events");
    ESP_RETURN_ON_ERROR(esp_wifi_set_mode(WIFI_MODE_STA), TAG, "mode");

    wifi_status_t s;
    wifi_get_status(&s);
    if (s.ssid[0] == '\0') {
        ESP_LOGW(TAG, "no network configured, use ++wifi in the terminal");
        return ESP_OK;
    }
    paused = false;
    return start();
}

esp_err_t wifi_set_network(const char *ssid, const char *password)
{
    wifi_config_t cfg = { 0 };
    size_t ssid_len = strlen(ssid), password_len = strlen(password);

    if (ssid_len == 0 || ssid_len > sizeof(cfg.sta.ssid) ||
        password_len > sizeof(cfg.sta.password)) {
        return ESP_ERR_INVALID_ARG;
    }
    /* full length fields have no terminating null byte */
    memcpy(cfg.sta.ssid, ssid, ssid_len);
    memcpy(cfg.sta.password, password, password_len);

    ESP_RETURN_ON_ERROR(stop(), TAG, "stop");
    ESP_RETURN_ON_ERROR(esp_wifi_set_config(WIFI_IF_STA, &cfg), TAG, "config");
    paused = false;
    return start();
}

esp_err_t wifi_clear(void)
{
    wifi_config_t cfg = { 0 };

    ESP_RETURN_ON_ERROR(stop(), TAG, "stop");
    return esp_wifi_set_config(WIFI_IF_STA, &cfg);
}

void wifi_get_status(wifi_status_t *status)
{
    wifi_config_t cfg;
    wifi_ap_record_t ap;
    esp_netif_ip_info_t ip;

    memset(status, 0, sizeof(*status));
    if (esp_wifi_get_config(WIFI_IF_STA, &cfg) == ESP_OK) {
        memcpy(status->ssid, cfg.sta.ssid, sizeof(cfg.sta.ssid));
    }
    status->reason = last_reason;
    status->connected = connected && esp_wifi_sta_get_ap_info(&ap) == ESP_OK;
    if (status->connected) {
        status->rssi = ap.rssi;
        if (esp_netif_get_ip_info(netif, &ip) == ESP_OK && ip.ip.addr != 0) {
            snprintf(status->ip, sizeof(status->ip), IPSTR, IP2STR(&ip.ip));
        }
    }
}

esp_err_t wifi_scan(void (*found)(const char *ssid, int rssi, bool open))
{
    static wifi_ap_record_t records[MAX_RECORDS];
    uint16_t n = MAX_RECORDS;
    bool was_started = started;
    esp_err_t err = ESP_OK;

    paused = true;
    if (!started) {
        err = start();
    } else if (!connected) {
        esp_wifi_disconnect();      /* no scan during an attempt to connect */
    }
    if (err == ESP_OK) {
        err = esp_wifi_scan_start(NULL, true);
    }
    if (err == ESP_OK) {
        err = esp_wifi_scan_get_ap_records(&n, records);
    }
    if (was_started) {
        paused = false;
        connect(NULL);
    } else {
        stop();
    }
    for (int i = 0; err == ESP_OK && i < n; i++) {
        found((const char *)records[i].ssid, records[i].rssi,
              records[i].authmode == WIFI_AUTH_OPEN);
    }
    return err;
}
