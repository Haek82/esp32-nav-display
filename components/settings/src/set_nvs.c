/* TARGET ONLY (ESP-IDF). Not built on the host. */
#include "set_nvs.h"

#include "nvs.h"
#include "esp_log.h"

#include <string.h>

#define NS "nd_set"

static const char *TAG = "set_nvs";
static nvs_handle_t s_h;
static bool s_open;

static nd_err_t map(esp_err_t e)
{
    switch (e) {
    case ESP_OK:                    return ND_OK;
    case ESP_ERR_NVS_NOT_FOUND:     return ND_ERR_NOT_FOUND;
    case ESP_ERR_NVS_INVALID_LENGTH:return ND_ERR_FULL;
    default:                        return ND_ERR_IO;
    }
}

static nd_err_t nvs_rd(void *ctx, const char *key, void *buf, size_t cap, size_t *len)
{
    (void)ctx;
    size_t n = cap;
    esp_err_t e = nvs_get_blob(s_h, key, buf, &n);
    if (e == ESP_OK) {
        *len = n;
    }
    return map(e);
}

static nd_err_t nvs_wr(void *ctx, const char *key, const void *data, size_t len)
{
    (void)ctx;
    return map(nvs_set_blob(s_h, key, data, len));
}

static nd_err_t nvs_cm(void *ctx)
{
    (void)ctx;
    return map(nvs_commit(s_h));     /* NVS commits are atomic: power loss keeps old or new (NF-5) */
}

nd_err_t set_nvs_backend_init(set_backend_t *be)
{
    if (!be) {
        return ND_ERR_ARG;
    }
    if (!s_open) {
        esp_err_t e = nvs_open(NS, NVS_READWRITE, &s_h);
        if (e != ESP_OK) {
            ESP_LOGE(TAG, "nvs_open failed: %s", esp_err_to_name(e));
            return ND_ERR_IO;
        }
        s_open = true;
    }
    be->ctx = NULL;
    be->read = nvs_rd;
    be->write = nvs_wr;
    be->commit = nvs_cm;
    return ND_OK;
}

nd_err_t set_nvs_erase_all(void)
{
    if (!s_open) {
        return ND_ERR_STATE;
    }
    esp_err_t e = nvs_erase_all(s_h);
    if (e == ESP_OK) {
        e = nvs_commit(s_h);
    }
    return map(e);
}
