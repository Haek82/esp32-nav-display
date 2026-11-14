/* Target implementation of nd_port.h (ESP-IDF / FreeRTOS). */
#include "nd_port.h"

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "esp_timer.h"

struct nd_mutex {
    SemaphoreHandle_t h;
    StaticSemaphore_t buf;
};

nd_mutex_t *nd_mutex_create(void)
{
    nd_mutex_t *m = pvPortMalloc(sizeof(*m));
    if (m) {
        m->h = xSemaphoreCreateMutexStatic(&m->buf);
    }
    return m;
}

void nd_mutex_lock(nd_mutex_t *m)   { xSemaphoreTake(m->h, portMAX_DELAY); }
void nd_mutex_unlock(nd_mutex_t *m) { xSemaphoreGive(m->h); }

nd_time_ms_t nd_now_ms(void)
{
    return (nd_time_ms_t)(esp_timer_get_time() / 1000);
}
