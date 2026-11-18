/* Rollback self-test and slot info (wave 5, O2). See app_ota.h. */
#include <stdio.h>
#include <string.h>

#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_app_desc.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include "app.h"
#include "app_ota.h"

#define OTA_OK_AFTER_S   60   /* healthy this long before marking valid */
#define OTA_GIVEUP_S     90   /* not healthy by then: roll back */
#define OTA_MIN_TICKS    55   /* nav loop iterations needed within the first 60 s */

static const char *TAG = "OTA";

const char *app_ota_slot_letter(const char *label)
{
    if (label && strcmp(label, "ota_0") == 0) return "A";
    if (label && strcmp(label, "ota_1") == 0) return "B";
    return "?";
}

static bool task_alive(const char *name)
{
    TaskHandle_t h = xTaskGetHandle(name);
    return h != NULL && eTaskGetState(h) != eDeleted;
}

/* esp_ota_get_state_partition() and the mark-valid calls map the otadata partition into the small
 * flash-data MMU window. Two tasks doing that at the same time make one of them fail with
 * "mmap otadata failed" (seen with the UI tick and the HTTP server in update mode). One lock for all. */
static SemaphoreHandle_t ota_mtx(void)
{
    static StaticSemaphore_t sb;
    static SemaphoreHandle_t h;
    static portMUX_TYPE l = portMUX_INITIALIZER_UNLOCKED;
    if (!h) {
        portENTER_CRITICAL(&l);
        if (!h) {
            h = xSemaphoreCreateMutexStatic(&sb);
        }
        portEXIT_CRITICAL(&l);
    }
    return h;
}

void app_ota_lock(void)   { xSemaphoreTake(ota_mtx(), portMAX_DELAY); }
void app_ota_unlock(void) { xSemaphoreGive(ota_mtx()); }

void app_ota_get_info(app_ota_info_t *o)
{
    app_ota_lock();
    memset(o, 0, sizeof *o);
    const esp_partition_t *run = esp_ota_get_running_partition();
    if (run) {
        snprintf(o->running_slot, sizeof o->running_slot, "%s", run->label);
        esp_ota_img_states_t st;
        o->pending_verify = (esp_ota_get_state_partition(run, &st) == ESP_OK &&
                             st == ESP_OTA_IMG_PENDING_VERIFY);
    }
    const esp_app_desc_t *ad = esp_app_get_description();
    if (ad) snprintf(o->version, sizeof o->version, "%s", ad->version);

    const esp_partition_t *oth = esp_ota_get_next_update_partition(run);
    if (oth) {
        snprintf(o->other_slot, sizeof o->other_slot, "%s", oth->label);
        esp_app_desc_t d;
        esp_ota_img_states_t st;
        if (esp_ota_get_partition_description(oth, &d) == ESP_OK) {
            snprintf(o->other_version, sizeof o->other_version, "%s", d.version);
            /* INVALID/ABORTED = the bootloader or a failed self-test rejected it. */
            o->other_valid = !(esp_ota_get_state_partition(oth, &st) == ESP_OK &&
                               (st == ESP_OTA_IMG_INVALID || st == ESP_OTA_IMG_ABORTED));
        }
    }
    app_ota_unlock();
}

static void check_task(void *arg)
{
    (void)arg;
    const uint32_t t0_ticks = app_nav_ticks();
    for (unsigned s = 1; s <= OTA_GIVEUP_S; s++) {
        vTaskDelay(pdMS_TO_TICKS(1000));
        if (s < OTA_OK_AFTER_S) continue;

        uint32_t ticks = app_nav_ticks() - t0_ticks;
        bool ui = task_alive("ui"), n2k = g_app.n2k_ok && task_alive("n2k_rx");
        bool nav = ticks >= OTA_MIN_TICKS;
        if (ui && n2k && nav) {
            app_ota_lock();
            esp_err_t mv = esp_ota_mark_app_valid_cancel_rollback();
            app_ota_unlock();
            if (mv == ESP_OK) {
                ESP_LOGI(TAG, "marked valid after %u s (ui, n2k ok, nav loop %u ticks)",
                         s, (unsigned)ticks);
            } else {
                ESP_LOGE(TAG, "mark valid failed");
            }
            vTaskDelete(NULL);
        }
        if (s % 10 == 0) {
            ESP_LOGW(TAG, "not healthy yet at %u s: ui=%d n2k=%d nav ticks=%u/%d",
                     s, ui, n2k, (unsigned)ticks, OTA_MIN_TICKS);
        }
    }
    ESP_LOGE(TAG, "health check failed, rolling back (ui=%d n2k=%d nav ticks=%u)",
             task_alive("ui"), g_app.n2k_ok && task_alive("n2k_rx"),
             (unsigned)(app_nav_ticks() - t0_ticks));
    vTaskDelay(pdMS_TO_TICKS(200));   /* let the log drain */
    esp_ota_mark_app_invalid_rollback_and_reboot();   /* does not return on success */
    ESP_LOGE(TAG, "rollback failed (no other valid slot?); staying on this firmware");
    vTaskDelete(NULL);
}

#if CONFIG_ND_OTA_TEST_CRASH_S > 0
/* Test only (docs/BUILD.md "Testing rollback"): deliberately broken image. */
static void test_crash_task(void *arg)
{
    (void)arg;
    vTaskDelay(pdMS_TO_TICKS(CONFIG_ND_OTA_TEST_CRASH_S * 1000));
    ESP_LOGE(TAG, "TEST BUILD: aborting on purpose");
    abort();
}
#endif

void app_ota_start(void)
{
#if CONFIG_ND_OTA_TEST_CRASH_S > 0
    xTaskCreate(test_crash_task, "ota_crash", 3072, NULL, 1, NULL);
#endif
    app_ota_info_t i;
    app_ota_get_info(&i);
    ESP_LOGI(TAG, "running %s v%s; other slot %s: %s%s%s", i.running_slot, i.version,
             i.other_slot, i.other_valid ? "valid image" : "empty/invalid",
             i.other_version[0] ? " v" : "", i.other_version);
    if (!i.pending_verify) return;
    ESP_LOGW(TAG, "new firmware v%s pending verify: marking valid after %d s healthy, else rollback",
             i.version, OTA_OK_AFTER_S);
    if (xTaskCreate(check_task, "ota_chk", 4096, NULL, 1, NULL) != pdPASS) {
        ESP_LOGE(TAG, "checker task failed to start; the bootloader rolls back at the next reset");
    }
}
