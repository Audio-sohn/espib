/*
 *   ++wifi                    state
 *   ++wifi scan               networks in reach
 *   ++wifi ssid <name>        select a network
 *   ++wifi pass <password>    store it with this password and connect
 *   ++wifi open               the same without a password
 *   ++wifi clear              delete the network and switch Wi-Fi off
 *
 * The value of ssid and pass is everything up to the end of the line,
 * including spaces.
 */
#include <string.h>
#include "esp_wifi_types.h"
#include "wifi.h"
#include "wifi_command.h"

/* Selected, but not stored yet */
static char s_ssid[WIFI_SSID_LEN + 1];

/* Names come from strangers: no control characters for the terminal */
static const char *printable(const char *ssid)
{
    static char buf[WIFI_SSID_LEN + 1];
    size_t i;

    for (i = 0; ssid[i] != '\0' && i < WIFI_SSID_LEN; i++) {
        unsigned char c = ssid[i];
        buf[i] = c < ' ' || c == 0x7F ? '?' : ssid[i];
    }
    buf[i] = '\0';
    return buf;
}

static void print_failure(int reason)
{
    switch (reason) {
    case WIFI_REASON_NO_AP_FOUND:
        terminal_reply("not connected, network not found");
        break;
    case WIFI_REASON_AUTH_FAIL:
    case WIFI_REASON_AUTH_EXPIRE:
    case WIFI_REASON_MIC_FAILURE:
    case WIFI_REASON_HANDSHAKE_TIMEOUT:
    case WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT:
        terminal_reply("not connected, login failed, wrong password?");
        break;
    default:
        terminal_reply("not connected, reason %d", reason);
        break;
    }
}

static void print_status(void)
{
    wifi_status_t s;

    wifi_get_status(&s);
    if (s.ssid[0] == '\0') {
        terminal_reply("off, no network configured");
        return;
    }
    terminal_reply("network: %s", printable(s.ssid));
    if (s.connected && s.ip[0] != '\0') {
        terminal_reply("connected, address %s, signal %d dBm", s.ip, s.rssi);
    } else if (s.connected) {
        terminal_reply("connected, no address yet");
    } else if (s.reason != 0) {
        print_failure(s.reason);
    } else {
        terminal_reply("connecting");
    }
}

static void print_result(esp_err_t err, const char *text)
{
    if (err == ESP_OK) {
        terminal_reply("%s", text);
    } else {
        terminal_reply("error: %s", esp_err_to_name(err));
    }
}

static void print_network(const char *ssid, int rssi, bool open)
{
    if (ssid[0] != '\0') {      /* hidden network */
        terminal_reply("%4d dBm  %s%s", rssi, printable(ssid), open ? "  (open)" : "");
    }
}

static void select_network(const char *ssid)
{
    if (strlen(ssid) == 0 || strlen(ssid) > WIFI_SSID_LEN) {
        terminal_reply("error: a name has 1 to %d characters", WIFI_SSID_LEN);
        return;
    }
    strcpy(s_ssid, ssid);
    terminal_reply("now enter ++wifi pass <password>, or ++wifi open");
}

static void set_network(const char *password)
{
    if (s_ssid[0] == '\0') {        /* only a new password */
        wifi_status_t s;

        wifi_get_status(&s);
        strcpy(s_ssid, s.ssid);
    }
    if (s_ssid[0] == '\0') {
        terminal_reply("error: first select a network with ++wifi ssid <name>");
        return;
    }
    print_result(wifi_set_network(s_ssid, password), "stored, connecting, see ++wifi");
    s_ssid[0] = '\0';
}

static bool run(char *args)
{
    if (args[0] == '\0') {
        print_status();
    } else if (strcmp(args, "scan") == 0) {
        esp_err_t err = wifi_scan(print_network);
        if (err != ESP_OK) {
            print_result(err, "");
        }
    } else if (strncmp(args, "ssid ", 5) == 0) {
        select_network(args + 5);
    } else if (strncmp(args, "pass ", 5) == 0) {
        size_t len = strlen(args + 5);
        if (len < 8 || len > 64) {
            terminal_reply("error: a password has 8 to 64 characters");
        } else {
            set_network(args + 5);
        }
    } else if (strcmp(args, "open") == 0) {
        set_network("");
    } else if (strcmp(args, "clear") == 0) {
        s_ssid[0] = '\0';
        print_result(wifi_clear(), "network deleted, Wi-Fi off");
    } else {
        return false;
    }
    return true;
}

const terminal_command_t wifi_command = {
    .name   = "wifi",
    .run    = run,
    .secret = "pass",
    .help   = "[scan | ssid <name> | pass <password> | open | clear]   state or network",
};
