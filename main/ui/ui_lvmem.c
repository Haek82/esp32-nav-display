/* LVGL allocator in PSRAM (CONFIG_LV_USE_CUSTOM_MALLOC).
 *
 * With the C library allocator every LVGL object (all < 16 KB) landed in
 * internal RAM because of CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL, and three
 * pages used up all internal RAM (1 KB left on the board). Internal RAM is
 * needed for DMA, the bounce buffers, Wi-Fi/BLE and task stacks; LVGL objects
 * are fine in PSRAM (rendering cost measured as negligible).
 */
#include "lvgl.h"
#include "src/stdlib/lv_mem.h"

#if LV_USE_STDLIB_MALLOC == LV_STDLIB_CUSTOM

#include "esp_heap_caps.h"

#define LVMEM_CAPS (MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)

void lv_mem_init(void) {}
void lv_mem_deinit(void) {}

lv_mem_pool_t lv_mem_add_pool(void *mem, size_t bytes)
{
    LV_UNUSED(mem);
    LV_UNUSED(bytes);
    return NULL;
}

void lv_mem_remove_pool(lv_mem_pool_t pool) { LV_UNUSED(pool); }

void *lv_malloc_core(size_t size)
{
    void *p = heap_caps_malloc(size, LVMEM_CAPS);
    return p ? p : heap_caps_malloc(size, MALLOC_CAP_8BIT);   /* fallback: any RAM */
}

void *lv_realloc_core(void *p, size_t new_size)
{
    void *q = heap_caps_realloc(p, new_size, LVMEM_CAPS);
    return q ? q : heap_caps_realloc(p, new_size, MALLOC_CAP_8BIT);
}

void lv_free_core(void *p) { heap_caps_free(p); }

void lv_mem_monitor_core(lv_mem_monitor_t *mon_p)
{
    if (!mon_p) return;
    mon_p->free_size = heap_caps_get_free_size(LVMEM_CAPS);
    mon_p->free_biggest_size = heap_caps_get_largest_free_block(LVMEM_CAPS);
    mon_p->total_size = heap_caps_get_total_size(LVMEM_CAPS);
}

lv_result_t lv_mem_test_core(void) { return LV_RESULT_OK; }

#endif
