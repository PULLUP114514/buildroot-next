#include "esp_cache.h"
#include "esp_private/esp_cache_private.h"
#include "sdkconfig.h"

#if !CONFIG_APP_BUILD_TYPE_PURE_RAM_APP || !CONFIG_IDF_TARGET_ESP32C3
#error "These SPI driver hooks apply only to uncached internal C3 SRAM"
#endif

/* IDF 6.0.2's GP-SPI driver references these even with DMA disabled.
 * Pure RAM excludes esp_cache_msync.c; this target has no data cache. */
esp_err_t esp_cache_get_alignment(uint32_t caps, size_t *alignment)
{
    if (!alignment) return ESP_ERR_INVALID_ARG;
    *alignment = 1;
    return ESP_OK;
}

esp_err_t esp_cache_msync(void *addr, size_t size, int flags)
{
    return ESP_ERR_NOT_SUPPORTED;
}
