/*
 * Wi-Fi station. The network is stored in flash and kept over restarts; without
 * one, Wi-Fi stays off. The functions are called from one task at a time.
 */
#pragma once

#include <stdbool.h>
#include "esp_err.h"

#define WIFI_SSID_LEN  32

typedef struct {
    char ssid[WIFI_SSID_LEN + 1];   /* empty = no network configured */
    bool connected;
    char ip[16];                    /* empty = not known yet */
    int  rssi;                      /* dBm */
    int  reason;                    /* wifi_err_reason_t of the last failure, 0 = none yet */
} wifi_status_t;

/* Call once. Connects if a network is stored, and again whenever the connection is lost. */
esp_err_t wifi_init(void);

/* Stores the network and connects to it. An empty password means an open network. */
esp_err_t wifi_set_network(const char *ssid, const char *password);

/* Deletes the stored network and switches Wi-Fi off. */
esp_err_t wifi_clear(void);

void wifi_get_status(wifi_status_t *status);

/* Takes a few seconds and slows down connections. Strongest network first. */
esp_err_t wifi_scan(void (*found)(const char *ssid, int rssi, bool open));
