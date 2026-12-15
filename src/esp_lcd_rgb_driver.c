#include "esp_idf_version.h"
#if ESP_IDF_VERSION != ESP_IDF_VERSION_VAL(5, 5, 2)
#error "Review the RGB DMA backport for this ESP-IDF release"
#endif
#include "../vendor/esp_idf_rgb/esp_lcd_panel_rgb.c"
