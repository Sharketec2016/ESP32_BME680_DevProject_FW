#include "esp_wdog.h"

#include "esp_system.h"
#include "esp_private/panic_internal.h"
#include "esp_bme_errors.h"
#include "esp_err.h"



#define TWDT_timeout_MS  3000  

void initWDOG(void)
{
    esp_task_wdt_config_t wdog_config = {
        .idle_core_mask = (1 << portNUM_PROCESSORS) - 1,
        .timeout_ms = TWDT_timeout_MS,
        .trigger_panic = true
    };
    #if !CONFIG_ESP_TASK_WDT_INIT
    ESP_ERROR_CHECK(esp_task_wdt_init(&wdog_config));
    #else
    ESP_ERROR_CHECK(esp_task_wdt_reconfigure(&wdog_config));
    #endif //CONFIG_ESP_TASK_WDT_INIT
}

