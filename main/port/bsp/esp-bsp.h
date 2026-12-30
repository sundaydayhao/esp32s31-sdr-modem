/* ESP32-S31-Korvo-1 board support: the subset of the ESP-BSP API this
 * firmware uses. Audio is in korvo_audio.h. */
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "driver/i2c_master.h"
#include "lvgl.h"
#include "sdkconfig.h"

#define BSP_LCD_H_RES CONFIG_LCD_H_RES
#define BSP_LCD_V_RES CONFIG_LCD_V_RES
#define BSP_SD_MOUNT_POINT "/sdcard"

/* Shared by the touch controller and the audio codec. */
esp_err_t bsp_i2c_init(void);
/* RGB panel, LVGL task and touch. NULL on failure. */
lv_display_t *bsp_display_start(void);
bool bsp_display_lock(uint32_t timeout_ms);
void bsp_display_unlock(void);
