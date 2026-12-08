/* Settings as the web page sends them: checked and applied. No platform code, for the host tests. */
#include <ctype.h>
#include <string.h>
#include "cJSON.h"
#include "app.h"

static bool all_of(const char *s, const char *also)
{
    for (; *s; s++) {
        if (!isalnum((unsigned char)*s) && !strchr(also, *s)) return false;
    }
    return true;
}

/*
 * Copies the string at key, if the request has one, into out. The value has
 * to be min to size - 1 characters long and, when also is given, made of
 * letters, digits and the characters in also: the pool settings go into JSON
 * sent to the pool as they are.
 */
static bool take(const cJSON *j, const char *key, char *out, size_t size, size_t min, const char *also)
{
    const cJSON *v = cJSON_GetObjectItem(j, key);
    if (!v) return true;
    if (!cJSON_IsString(v)) return false;
    size_t len = strlen(v->valuestring);
    if (len < min || len >= size || (also && !all_of(v->valuestring, also))) return false;
    strcpy(out, v->valuestring);
    return true;
}

const char *settings_apply(const cJSON *j, settings_t *s)
{
    static const char *const currencies[] = {"USD", "EUR", "GBP", "CAD", "CHF", "AUD", "JPY"};
    const cJSON *v;
    bool known = false;

    if (!take(j, "ssid", s->wifi_ssid, sizeof(s->wifi_ssid), 1, NULL)) return "Enter the name of a WiFi network.";
    if (!take(j, "wifi_pass", s->wifi_pass, sizeof(s->wifi_pass), 0, NULL) ||
        (s->wifi_pass[0] && strlen(s->wifi_pass) < 8))
        return "A WiFi password has 8 to 64 characters.";
    if (!take(j, "pool_host", s->pool_host, sizeof(s->pool_host), 1, ".-")) return "Enter the pool's host name.";
    if ((v = cJSON_GetObjectItem(j, "pool_port"))) {
        if (!cJSON_IsNumber(v) || v->valuedouble < 1 || v->valuedouble > 65535) return "The pool port is 1 to 65535.";
        s->pool_port = (uint16_t)v->valuedouble;
    }
    if (!take(j, "address", s->btc_address, sizeof(s->btc_address), 1, "._-")) return "Enter a Bitcoin address.";
    if (!take(j, "worker", s->worker, sizeof(s->worker), 0, "_-"))
        return "A worker name has up to 31 letters, digits, - or _.";
    if (!take(j, "currency", s->currency, sizeof(s->currency), 3, "")) return "Unknown currency.";
    for (size_t i = 0; i < sizeof(currencies) / sizeof(currencies[0]); i++) known |= !strcmp(s->currency, currencies[i]);
    if (!known) return "Unknown currency.";
    if ((v = cJSON_GetObjectItem(j, "flip"))) s->lcd_flip = cJSON_IsTrue(v);
    if (!take(j, "admin_pass", s->admin_pass, sizeof(s->admin_pass), 0, NULL))
        return "A page password has up to 32 characters.";
    /* trailing bytes of the old password would count as part of the new one */
    memset(s->admin_pass + strlen(s->admin_pass), 0, sizeof(s->admin_pass) - strlen(s->admin_pass));

    if (!s->wifi_ssid[0]) return "Enter the name of a WiFi network.";
    if (!s->btc_address[0]) return "Enter a Bitcoin address.";
    return NULL;
}
