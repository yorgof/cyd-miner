/*
 * WiFi. With settings, joins the owner's network and keeps reconnecting.
 * In setup mode, serves an open network of its own on which every name
 * leads to the web page, so that a phone joining it is shown the page.
 */
#include <string.h>
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "app.h"
#include "config.h"

static const char *TAG = "net";

/*
 * An uploaded firmware is kept once it has been up this long and on the
 * network; one that crashes or restarts before then is undone by the
 * bootloader. The pool is not waited for: one that is down would undo a good
 * update.
 */
#define CONFIRM_AFTER_SECONDS 60
/* Longest wait between attempts to join the network, after one that failed. */
#define RETRY_MAX_SECONDS 60

static void confirm_if_online(void *arg)
{
    state_lock();
    bool online = g_state.wifi_connected;
    state_unlock();
    if (online) web_confirm_firmware(); /* if not, the next address does it */
}

/* On each new address: confirm now, or once the device has been up long enough. */
static void confirm_firmware_soon(void)
{
    static esp_timer_handle_t timer;
    const esp_timer_create_args_t args = {.callback = confirm_if_online, .name = "confirm"};
    int64_t left = CONFIRM_AFTER_SECONDS * 1000000LL - esp_timer_get_time();

    if (left <= 0) {
        web_confirm_firmware();
    } else if (!timer && esp_timer_create(&args, &timer) == ESP_OK) {
        esp_timer_start_once(timer, left);
    }
}

static void connect_now(void *arg)
{
    esp_wifi_connect();
}

/*
 * Straight back after a drop, then waits that double up to RETRY_MAX_SECONDS
 * while attempts fail, as they do with a wrong password or the router off.
 */
static void retry(int reason)
{
    static esp_timer_handle_t timer;
    static int failures;
    const esp_timer_create_args_t args = {.callback = connect_now, .name = "wifi_retry"};

    if (reason < 0) { /* joined: the next drop is retried at once */
        failures = 0;
        return;
    }
    int wait = failures == 0 ? 0 : failures < 6 ? 1 << failures : RETRY_MAX_SECONDS; /* 0, 2, 4 ... 32, 60 */
    failures++;
    if (!wait) {
        ESP_LOGW(TAG, "disconnected (reason %d), retrying", reason);
        esp_wifi_connect();
        return;
    }
    ESP_LOGW(TAG, "could not join (reason %d), retrying in %d s", reason, wait);
    if (!timer && esp_timer_create(&args, &timer) != ESP_OK) {
        esp_wifi_connect();
        return;
    }
    esp_timer_stop(timer); /* in case one is still pending */
    esp_timer_start_once(timer, wait * 1000000LL);
}

static void on_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        esp_wifi_connect();
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        wifi_event_sta_disconnected_t *ev = data;
        state_lock();
        bool was_connected = g_state.wifi_connected;
        g_state.wifi_connected = false;
        state_unlock();
        if (was_connected) stratum_wifi_lost();
        retry(ev->reason);
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t *ev = data;
        state_lock();
        snprintf(g_state.ip, sizeof(g_state.ip), IPSTR, IP2STR(&ev->ip_info.ip));
        g_state.wifi_connected = true;
        state_unlock();
        ESP_LOGI(TAG, "connected, ip %s", g_state.ip);
        retry(-1);
        confirm_firmware_soon();
    }
}

static void join_network(void)
{
    esp_netif_t *netif = esp_netif_create_default_wifi_sta();
    esp_netif_set_hostname(netif, HOSTNAME);
    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_event, NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_event, NULL));

    /* a name or password of full length fills its field, with no terminator */
    wifi_config_t cfg = {0};
    memcpy(cfg.sta.ssid, g_settings.wifi_ssid, strnlen(g_settings.wifi_ssid, sizeof(cfg.sta.ssid)));
    memcpy(cfg.sta.password, g_settings.wifi_pass, strnlen(g_settings.wifi_pass, sizeof(cfg.sta.password)));
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &cfg));
}

static void serve_setup_network(void)
{
    esp_netif_t *netif = esp_netif_create_default_wifi_ap();
    esp_netif_create_default_wifi_sta(); /* only scans, for the web page's list of networks */

    wifi_config_t cfg = {.ap = {.channel = 1, .max_connection = 4, .authmode = WIFI_AUTH_OPEN}};
    uint8_t mac[6];
    ESP_ERROR_CHECK(esp_wifi_get_mac(WIFI_IF_AP, mac));
    snprintf((char *)cfg.ap.ssid, sizeof(cfg.ap.ssid), HOSTNAME "-%02X%02X", mac[4], mac[5]);
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_APSTA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_AP, &cfg));

    esp_netif_ip_info_t info;
    ESP_ERROR_CHECK(esp_netif_get_ip_info(netif, &info));
    state_lock();
    strlcpy(g_state.ap_ssid, (char *)cfg.ap.ssid, sizeof(g_state.ap_ssid));
    snprintf(g_state.ip, sizeof(g_state.ip), IPSTR, IP2STR(&info.ip));
    state_unlock();
    dns_start(info.ip.addr);
    ESP_LOGI(TAG, "setup network %s, page at http://%s/", g_state.ap_ssid, g_state.ip);
}

void net_start(void)
{
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());

    wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&init));
    /* settings.c keeps the network name and password; the driver need not as well */
    ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_RAM));

    if (g_state.setup) serve_setup_network();
    else join_network();
    /* ahead of the network, so that the page is there when the first address arrives */
    web_start();
    ESP_ERROR_CHECK(esp_wifi_start());
    esp_wifi_set_ps(WIFI_PS_NONE);
    if (g_state.setup) web_confirm_firmware();
}
