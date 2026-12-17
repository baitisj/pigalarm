/*
 * LVGL heap in PSRAM.
 *
 * With LVGL on the C library malloc, every widget, style and label text is a
 * small allocation, and ESP-IDF serves malloc() requests under
 * CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL (16 KB) from internal RAM. The Settings
 * pages (Wi-Fi, Date & Time, Phone alerts, Mirror) create hundreds of objects at
 * boot, which used up internal RAM: the next FreeRTOS mutex could not be made
 * and the board aborted in lock_init_generic on every boot (main ac75c7b,
 * 2026-12-17). Internal RAM is kept for task stacks, FreeRTOS objects, Wi-Fi
 * and BLE; LVGL now allocates from PSRAM, falling back to internal RAM only
 * when PSRAM is full.
 *
 * Selected by CONFIG_LV_USE_CUSTOM_MALLOC=y in sdkconfig.defaults.
 */
#include <stdlib.h>
#include "esp_heap_caps.h"
#include "lvgl.h"
#include "lv_mem_psram.h"

#if LV_USE_STDLIB_MALLOC == LV_STDLIB_CUSTOM

#define LV_HEAP_CAPS_PSRAM (MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)
#define LV_HEAP_CAPS_ANY   (MALLOC_CAP_DEFAULT)

void lv_mem_init(void)
{
}

void lv_mem_deinit(void)
{
}

lv_mem_pool_t lv_mem_add_pool(void *mem, size_t bytes)
{
    LV_UNUSED(mem);
    LV_UNUSED(bytes);
    return NULL;
}

void lv_mem_remove_pool(lv_mem_pool_t pool)
{
    LV_UNUSED(pool);
}

void *lv_malloc_core(size_t size)
{
    return heap_caps_malloc_prefer(size, 2, LV_HEAP_CAPS_PSRAM, LV_HEAP_CAPS_ANY);
}

void *lv_realloc_core(void *p, size_t new_size)
{
    return heap_caps_realloc_prefer(p, new_size, 2, LV_HEAP_CAPS_PSRAM, LV_HEAP_CAPS_ANY);
}

void lv_free_core(void *p)
{
    heap_caps_free(p);
}

void lv_mem_monitor_core(lv_mem_monitor_t *mon_p)
{
    multi_heap_info_t info;
    heap_caps_get_info(&info, LV_HEAP_CAPS_PSRAM);
    mon_p->total_size = info.total_free_bytes + info.total_allocated_bytes;
    mon_p->free_cnt = info.free_blocks;
    mon_p->free_size = info.total_free_bytes;
    mon_p->free_biggest_size = info.largest_free_block;
    mon_p->used_cnt = info.allocated_blocks;
    mon_p->max_used = mon_p->total_size - info.minimum_free_bytes;
    mon_p->used_pct = mon_p->total_size
        ? (uint8_t)(100 - (100 * (uint64_t)info.total_free_bytes) / mon_p->total_size)
        : 0;
    mon_p->frag_pct = info.total_free_bytes
        ? (uint8_t)(100 - (100 * (uint64_t)info.largest_free_block) / info.total_free_bytes)
        : 0;
}

lv_result_t lv_mem_test_core(void)
{
    return heap_caps_check_integrity(LV_HEAP_CAPS_PSRAM, false) ? LV_RESULT_OK : LV_RESULT_INVALID;
}

#endif /* LV_STDLIB_CUSTOM */

void lv_mem_psram_report(lv_mem_psram_report_t *r)
{
    r->internal_free = heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    r->internal_min = heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    r->internal_largest = heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    r->psram_free = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
    r->lvgl_in_psram = (LV_USE_STDLIB_MALLOC == LV_STDLIB_CUSTOM);
}
