/* TARGET ONLY (ESP-IDF json component = cJSON). Not built on the host. */
#include "set_nvs.h"

#include "cJSON.h"
#include "esp_log.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *TAG = "set_json";

#define MAX_FILE 8192

static const struct {
    const char *name;
    set_vic_slot_t slot;
} k_slots[] = {
    { "bmv",   SET_VIC_BMV },
    { "orion", SET_VIC_ORION },
    { "ip22",  SET_VIC_IP22 },
};

nd_err_t set_config_json_apply(const char *json, size_t len, set_json_result_t *res)
{
    set_json_result_t local = {0};
    if (!res) {
        res = &local;
    }
    res->victron_slots_set = 0;
    res->errors = 0;
    res->wifi_set = 0;
    if (!json) {
        return ND_ERR_ARG;
    }

    cJSON *root = cJSON_ParseWithLength(json, len);
    if (!root) {
        return ND_ERR_FORMAT;
    }
    const cJSON *vic = cJSON_GetObjectItemCaseSensitive(root, "victron");
    for (size_t i = 0; vic && i < sizeof k_slots / sizeof k_slots[0]; i++) {
        const cJSON *dev = cJSON_GetObjectItemCaseSensitive(vic, k_slots[i].name);
        if (!dev) {
            continue;
        }
        const cJSON *mac = cJSON_GetObjectItemCaseSensitive(dev, "mac");
        const cJSON *key = cJSON_GetObjectItemCaseSensitive(dev, "key");
        if (!cJSON_IsString(mac) || !cJSON_IsString(key) ||
            set_put_victron(k_slots[i].slot, mac->valuestring, key->valuestring) != ND_OK) {
            res->errors++;
            ESP_LOGW(TAG, "victron.%s: invalid mac/key", k_slots[i].name);   /* never print the key */
        } else {
            res->victron_slots_set++;
        }
    }
    const cJSON *wf = cJSON_GetObjectItemCaseSensitive(root, "wifi");
    if (wf) {
        const cJSON *ss = cJSON_GetObjectItemCaseSensitive(wf, "ssid");
        const cJSON *pw = cJSON_GetObjectItemCaseSensitive(wf, "password");
        if (!cJSON_IsString(ss) || (pw && !cJSON_IsString(pw)) ||
            set_put_wifi(ss->valuestring, pw ? pw->valuestring : "") != ND_OK) {
            res->errors++;
            ESP_LOGW(TAG, "wifi: invalid ssid/password");   /* never print them */
        } else {
            res->wifi_set = 1;
        }
    }
    cJSON_Delete(root);
    return ND_OK;
}

nd_err_t set_config_json_import(const char *path, set_json_result_t *res)
{
    if (!path) {
        return ND_ERR_ARG;
    }
    FILE *f = fopen(path, "rb");
    if (!f) {
        return ND_ERR_NOT_FOUND;
    }
    char *buf = malloc(MAX_FILE + 1);      /* boot-time only, freed below */
    if (!buf) {
        fclose(f);
        return ND_ERR_FULL;
    }
    size_t n = fread(buf, 1, MAX_FILE + 1, f);
    fclose(f);
    nd_err_t e;
    if (n > MAX_FILE) {
        e = ND_ERR_FORMAT;                 /* too large to be our config */
    } else {
        e = set_config_json_apply(buf, n, res);
    }
    memset(buf, 0, n);                     /* the buffer held keys */
    free(buf);
    return e;
}
