#include "wifi.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "esp_check.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "mdns.h"

static const char *TAG = "wifi";

#define BACKOFF_MIN_MS 1000
#define BACKOFF_MAX_MS 30000

static esp_netif_t *s_netif;
static esp_timer_handle_t s_retry_timer;
// Held around every esp_wifi_connect() and around the scan's pause, so a retry that is already running
// finishes before a scan starts (esp_timer_stop() does not wait for a running callback).
static SemaphoreHandle_t s_connect_lock;
static bool s_inited;
static bool s_started;
static bool s_have_config;
static volatile bool s_scanning;
static volatile bool s_connected;
static uint32_t s_backoff_ms = BACKOFF_MIN_MS;
static uint32_t s_attempts;
static uint8_t s_last_reason;
static esp_ip4_addr_t s_ip;
static char s_ssid[APP_CFG_SSID_MAX + 1];
static char s_hostname[APP_CFG_HOSTNAME_MAX + 1];

static const char *reason_str(uint8_t reason)
{
    switch (reason) {
    case WIFI_REASON_NO_AP_FOUND:
        return "network not found (2.4 GHz only; check the name with `wifi scan`)";
    case WIFI_REASON_AUTH_FAIL:
    case WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT:
    case WIFI_REASON_HANDSHAKE_TIMEOUT:
        return "authentication failed (wrong password?)";
    case WIFI_REASON_NO_AP_FOUND_W_COMPATIBLE_SECURITY:
        return "network found, but its security mode is not supported";
    case WIFI_REASON_NO_AP_FOUND_IN_AUTHMODE_THRESHOLD:
        return "network found, but it is open or WEP while a password is set";
    case WIFI_REASON_BEACON_TIMEOUT:
        return "signal lost";
    case WIFI_REASON_CONNECTION_FAIL:
        return "connection failed";
    default:
        return "see ESP-IDF wifi_err_reason_t";
    }
}

static const char *authmode_str(wifi_auth_mode_t mode)
{
    switch (mode) {
    case WIFI_AUTH_OPEN: return "open";
    case WIFI_AUTH_WEP: return "WEP";
    case WIFI_AUTH_WPA_PSK: return "WPA";
    case WIFI_AUTH_WPA2_PSK: return "WPA2";
    case WIFI_AUTH_WPA_WPA2_PSK: return "WPA/WPA2";
    case WIFI_AUTH_WPA3_PSK: return "WPA3";
    case WIFI_AUTH_WPA2_WPA3_PSK: return "WPA2/WPA3";
    case WIFI_AUTH_WPA2_ENTERPRISE: return "WPA2-Ent";
    default: return "other";
    }
}

static void connect_unless_scanning(void)
{
    xSemaphoreTake(s_connect_lock, portMAX_DELAY);
    if (s_have_config && !s_scanning) {
        esp_wifi_connect();
    }
    xSemaphoreGive(s_connect_lock);
}

static void retry_cb(void *arg)
{
    connect_unless_scanning();
}

static void on_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        connect_unless_scanning();
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        const wifi_event_sta_disconnected_t *ev = data;
        s_connected = false;
        if (!s_have_config || s_scanning) {
            return;
        }
        s_attempts++;
        s_last_reason = ev->reason;
        ESP_LOGW(TAG, "\"%s\" not connected: %s (reason %d), retry in %lu s", s_ssid, reason_str(ev->reason),
                 ev->reason, (unsigned long)(s_backoff_ms / 1000));
        esp_timer_stop(s_retry_timer);
        esp_timer_start_once(s_retry_timer, (uint64_t)s_backoff_ms * 1000);
        s_backoff_ms = s_backoff_ms * 2 > BACKOFF_MAX_MS ? BACKOFF_MAX_MS : s_backoff_ms * 2;
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        const ip_event_got_ip_t *ev = data;
        s_ip = ev->ip_info.ip;
        s_connected = true;
        s_backoff_ms = BACKOFF_MIN_MS;
        s_attempts = 0;
        ESP_LOGI(TAG, "connected to \"%s\", IP " IPSTR " (%s.local)", s_ssid, IP2STR(&s_ip), s_hostname);
    }
}

static esp_err_t wifi_init_once(void)
{
    s_connect_lock = xSemaphoreCreateMutex();
    ESP_RETURN_ON_FALSE(s_connect_lock, ESP_ERR_NO_MEM, TAG, "lock");
    s_netif = esp_netif_create_default_wifi_sta();
    wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
    ESP_RETURN_ON_ERROR(esp_wifi_init(&init), TAG, "init");
    ESP_RETURN_ON_ERROR(esp_wifi_set_storage(WIFI_STORAGE_RAM), TAG, "storage");
    ESP_RETURN_ON_ERROR(esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_event, NULL, NULL),
                        TAG, "wifi events");
    ESP_RETURN_ON_ERROR(esp_event_handler_instance_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_event, NULL, NULL),
                        TAG, "ip events");
    const esp_timer_create_args_t targs = {.callback = retry_cb, .name = "wifi_retry"};
    ESP_RETURN_ON_ERROR(esp_timer_create(&targs, &s_retry_timer), TAG, "timer");
    ESP_RETURN_ON_ERROR(esp_wifi_set_mode(WIFI_MODE_STA), TAG, "mode");
    if (mdns_init() == ESP_OK) {
        mdns_instance_name_set("PolyDye");
    } else {
        ESP_LOGW(TAG, "mDNS init failed");
    }
    s_inited = true;
    return ESP_OK;
}

static void wifi_stop_station(void)
{
    if (!s_started) {
        return;
    }
    xSemaphoreTake(s_connect_lock, portMAX_DELAY);
    s_have_config = false;  // also stops the disconnect event from scheduling retries
    esp_timer_stop(s_retry_timer);
    xSemaphoreGive(s_connect_lock);
    esp_wifi_stop();
    s_started = false;
    s_connected = false;
}

esp_err_t wifi_start(const app_config_t *cfg)
{
    if (!cfg->wifi_ssid[0]) {
        wifi_stop_station();
        ESP_LOGI(TAG, "no wifi_ssid in config.txt, Wi-Fi off");
        return ESP_OK;
    }
    if (!s_inited) {
        ESP_RETURN_ON_ERROR(wifi_init_once(), TAG, "Wi-Fi init failed");
    } else {
        wifi_stop_station();
    }

    strcpy(s_ssid, cfg->wifi_ssid);
    strcpy(s_hostname, cfg->hostname);
    esp_netif_set_hostname(s_netif, s_hostname);
    mdns_hostname_set(s_hostname);

    wifi_config_t wc = {0};
    memcpy(wc.sta.ssid, cfg->wifi_ssid, strlen(cfg->wifi_ssid));
    memcpy(wc.sta.password, cfg->wifi_password, strlen(cfg->wifi_password));
    wc.sta.threshold.authmode = cfg->wifi_password[0] ? WIFI_AUTH_WPA_PSK : WIFI_AUTH_OPEN;
    wc.sta.sae_pwe_h2e = WPA3_SAE_PWE_BOTH;
    ESP_RETURN_ON_ERROR(esp_wifi_set_config(WIFI_IF_STA, &wc), TAG, "config");

    s_connected = false;
    s_backoff_ms = BACKOFF_MIN_MS;
    s_attempts = 0;
    s_last_reason = 0;
    s_have_config = true;
    ESP_LOGI(TAG, "connecting to \"%s\" in the background", s_ssid);
    ESP_RETURN_ON_ERROR(esp_wifi_start(), TAG, "start");
    s_started = true;
    return ESP_OK;
}

esp_err_t wifi_scan(void)
{
    if (!s_inited) {
        ESP_RETURN_ON_ERROR(wifi_init_once(), TAG, "Wi-Fi init failed");
    }
    if (!s_started) {
        ESP_RETURN_ON_ERROR(esp_wifi_start(), TAG, "start");
        s_started = true;
    }

    // Pause the background connect attempts so they don't fight the scan.
    xSemaphoreTake(s_connect_lock, portMAX_DELAY);
    s_scanning = true;
    esp_timer_stop(s_retry_timer);
    xSemaphoreGive(s_connect_lock);
    if (!s_connected) {
        esp_wifi_disconnect();
    }
    printf("scanning...\n");
    esp_err_t err = ESP_FAIL;
    for (int i = 0; i < 10; i++) {
        err = esp_wifi_scan_start(NULL, true);
        if (err != ESP_ERR_WIFI_STATE) {
            break;
        }
        vTaskDelay(pdMS_TO_TICKS(200));  // the aborted connect attempt is still winding down
    }
    uint16_t count = 0;
    if (err == ESP_OK) {
        esp_wifi_scan_get_ap_num(&count);
    }
    wifi_ap_record_t *recs = count ? calloc(count, sizeof(*recs)) : NULL;
    if (count && !recs) {
        esp_wifi_clear_ap_list();
        err = ESP_ERR_NO_MEM;
    } else if (err == ESP_OK) {
        esp_wifi_scan_get_ap_records(&count, recs);
        printf("%-5s %-3s %-10s %s\n", "RSSI", "CH", "SECURITY", "NAME");
        for (uint16_t i = 0; i < count; i++) {
            const char *ssid = (const char *)recs[i].ssid;
            const char *name = ssid[0] ? ssid : "(hidden)";
            const char *mark = "";
            if (s_have_config && strcmp(ssid, s_ssid) == 0) {
                mark = "   <- config.txt";
            } else if (s_have_config && strcasecmp(ssid, s_ssid) == 0) {
                mark = "   <- config.txt has different upper/lower case; names are case-sensitive";
            }
            printf("%-5d %-3d %-10s %s%s\n", recs[i].rssi, recs[i].primary, authmode_str(recs[i].authmode), name, mark);
        }
        printf("%u network(s). Only 2.4 GHz networks are visible to the ESP32-S3.\n", count);
    }
    free(recs);

    xSemaphoreTake(s_connect_lock, portMAX_DELAY);
    s_scanning = false;
    if (s_have_config && !s_connected) {
        esp_timer_stop(s_retry_timer);
        esp_timer_start_once(s_retry_timer, 500 * 1000);
    }
    xSemaphoreGive(s_connect_lock);
    return err;
}

void wifi_print_status(void)
{
    if (!s_have_config) {
        printf("off (no wifi_ssid in config.txt)\n");
        return;
    }
    if (s_connected) {
        wifi_ap_record_t ap;
        int rssi = esp_wifi_sta_get_ap_info(&ap) == ESP_OK ? ap.rssi : 0;
        printf("connected to \"%s\", IP " IPSTR ", RSSI %d dBm, hostname %s.local\n", s_ssid, IP2STR(&s_ip), rssi,
               s_hostname);
    } else if (s_attempts == 0) {
        printf("connecting to \"%s\"...\n", s_ssid);
    } else {
        printf("connecting to \"%s\": %lu failed attempt(s), last: %s (reason %d)\n", s_ssid,
               (unsigned long)s_attempts, reason_str(s_last_reason), s_last_reason);
    }
}
