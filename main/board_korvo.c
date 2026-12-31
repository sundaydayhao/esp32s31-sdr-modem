/* ESP32-S31-Korvo-1: 800x480 RGB LCD, GT911 or FT5x06 touch, shared I2C bus. */
#include "bsp/esp-bsp.h"

#include "driver/gpio.h"
#include "esp_check.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_rgb.h"
#include "esp_log.h"
#include "esp_lvgl_port.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#define TOUCH_TIMEOUT_MS 20
#define GT911_PRODUCT_ID_REG 0x8140
#define GT911_STATUS_REG 0x814e
#define GT911_POINT1_REG 0x8150
#define FT5X06_TD_STATUS_REG 0x02
#define FT5X06_P1_XH_REG 0x03

static const char *TAG = "board";
static i2c_master_bus_handle_t i2c_bus;
static i2c_master_dev_handle_t touch_dev;
static bool touch_is_gt911;

esp_err_t bsp_i2c_init(void)
{
    if (i2c_bus) return ESP_OK;
    const i2c_master_bus_config_t config = {
        .i2c_port = CONFIG_TOUCH_I2C_PORT,
        .sda_io_num = CONFIG_TOUCH_I2C_SDA_GPIO,
        .scl_io_num = CONFIG_TOUCH_I2C_SCL_GPIO,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };
    return i2c_new_master_bus(&config, &i2c_bus);
}

static esp_err_t read_reg16(uint16_t reg, uint8_t *data, size_t len)
{
    const uint8_t address[2] = {reg >> 8, reg & 0xff};
    return i2c_master_transmit_receive(touch_dev, address, sizeof(address), data, len, TOUCH_TIMEOUT_MS);
}

static void gt911_ack(void)
{
    const uint8_t clear[3] = {GT911_STATUS_REG >> 8, GT911_STATUS_REG & 0xff, 0};
    (void)i2c_master_transmit(touch_dev, clear, sizeof(clear), TOUCH_TIMEOUT_MS);
}

/* 1 pressed, 0 released, -1 no new report (keep the previous state). */
static int gt911_point(uint16_t *x, uint16_t *y)
{
    uint8_t status = 0, point[4];
    if (read_reg16(GT911_STATUS_REG, &status, 1) != ESP_OK) return 0;
    if (!(status & 0x80)) return -1;
    const bool pressed = (status & 0x0f) && read_reg16(GT911_POINT1_REG, point, sizeof(point)) == ESP_OK;
    if (pressed) {
        *x = (uint16_t)(point[1] << 8 | point[0]);
        *y = (uint16_t)(point[3] << 8 | point[2]);
    }
    gt911_ack();
    return pressed;
}

static int ft5x06_point(uint16_t *x, uint16_t *y)
{
    uint8_t reg = FT5X06_TD_STATUS_REG, count = 0, point[4];
    if (i2c_master_transmit_receive(touch_dev, &reg, 1, &count, 1, TOUCH_TIMEOUT_MS) != ESP_OK ||
        !(count & 0x0f))
        return 0;
    reg = FT5X06_P1_XH_REG;
    if (i2c_master_transmit_receive(touch_dev, &reg, 1, point, sizeof(point), TOUCH_TIMEOUT_MS) != ESP_OK)
        return 0;
    *x = (uint16_t)(((point[0] & 0x0f) << 8) | point[1]);
    *y = (uint16_t)(((point[2] & 0x0f) << 8) | point[3]);
    return 1;
}

static void touch_read(lv_indev_t *indev, lv_indev_data_t *data)
{
    static uint16_t last_x, last_y;
    static bool down;
    uint16_t x = 0, y = 0;
    const int result = touch_is_gt911 ? gt911_point(&x, &y) : ft5x06_point(&x, &y);
    if (result > 0) {
#if CONFIG_TOUCH_SWAP_XY
        const uint16_t swap = x;
        x = y;
        y = swap;
#endif
        if (x >= BSP_LCD_H_RES) x = BSP_LCD_H_RES - 1;
        if (y >= BSP_LCD_V_RES) y = BSP_LCD_V_RES - 1;
#if CONFIG_TOUCH_MIRROR_X
        x = BSP_LCD_H_RES - 1 - x;
#endif
#if CONFIG_TOUCH_MIRROR_Y
        y = BSP_LCD_V_RES - 1 - y;
#endif
        last_x = x;
        last_y = y;
    }
    if (result >= 0) down = result;
    data->point.x = last_x;
    data->point.y = last_y;
    data->state = down ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
}

static bool add_touch_device(uint8_t address)
{
    if (i2c_master_probe(i2c_bus, address, TOUCH_TIMEOUT_MS) != ESP_OK) return false;
    const i2c_device_config_t config = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = address,
        .scl_speed_hz = CONFIG_TOUCH_I2C_FREQ_HZ,
    };
    return i2c_master_bus_add_device(i2c_bus, &config, &touch_dev) == ESP_OK;
}

static esp_err_t touch_start(lv_display_t *display)
{
    if (CONFIG_TOUCH_RST_GPIO >= 0) {
        const gpio_config_t reset = {.pin_bit_mask = 1ULL << (CONFIG_TOUCH_RST_GPIO & 63), .mode = GPIO_MODE_OUTPUT};
        ESP_RETURN_ON_ERROR(gpio_config(&reset), TAG, "touch reset gpio");
        gpio_set_level(CONFIG_TOUCH_RST_GPIO, 0);
        vTaskDelay(pdMS_TO_TICKS(10));
        gpio_set_level(CONFIG_TOUCH_RST_GPIO, 1);
        vTaskDelay(pdMS_TO_TICKS(80));
    }
    ESP_RETURN_ON_ERROR(bsp_i2c_init(), TAG, "i2c");
    uint8_t product[4];
    touch_is_gt911 = add_touch_device(CONFIG_TOUCH_GT911_ADDR) &&
                     read_reg16(GT911_PRODUCT_ID_REG, product, sizeof(product)) == ESP_OK;
    if (!touch_is_gt911) {
        if (touch_dev) {
            i2c_master_bus_rm_device(touch_dev);
            touch_dev = NULL;
        }
        if (!add_touch_device(CONFIG_TOUCH_FT5X06_ADDR)) return ESP_ERR_NOT_FOUND;
    }
    if (!lvgl_port_lock(0)) return ESP_ERR_TIMEOUT;
    lv_indev_t *indev = lv_indev_create();
    lv_indev_set_type(indev, LV_INDEV_TYPE_POINTER);
    lv_indev_set_display(indev, display);
    lv_indev_set_read_cb(indev, touch_read);
    lvgl_port_unlock();
    ESP_LOGI(TAG, "%s touch ready", touch_is_gt911 ? "GT911" : "FT5x06");
    return ESP_OK;
}

static esp_err_t panel_start(esp_lcd_panel_handle_t *panel)
{
    const esp_lcd_rgb_panel_config_t config = {
        .clk_src = LCD_CLK_SRC_DEFAULT,
        .timings = {
            .pclk_hz = CONFIG_LCD_PIXEL_CLOCK_HZ,
            .h_res = BSP_LCD_H_RES,
            .v_res = BSP_LCD_V_RES,
            .hsync_pulse_width = CONFIG_LCD_HSYNC,
            .hsync_back_porch = CONFIG_LCD_HBP,
            .hsync_front_porch = CONFIG_LCD_HFP,
            .vsync_pulse_width = CONFIG_LCD_VSYNC,
            .vsync_back_porch = CONFIG_LCD_VBP,
            .vsync_front_porch = CONFIG_LCD_VFP,
#if CONFIG_LCD_PCLK_ACTIVE_NEG
            .flags.pclk_active_neg = true,
#endif
        },
        .data_width = CONFIG_LCD_DATA_WIDTH,
        .in_color_format = LCD_COLOR_FMT_RGB565,
        .out_color_format = LCD_COLOR_FMT_RGB565,
        .num_fbs = 1,
        .bounce_buffer_size_px = 10 * BSP_LCD_H_RES,
        .dma_burst_size = 64,
        .hsync_gpio_num = CONFIG_LCD_HSYNC_GPIO,
        .vsync_gpio_num = CONFIG_LCD_VSYNC_GPIO,
        .de_gpio_num = CONFIG_LCD_DE_GPIO,
        .pclk_gpio_num = CONFIG_LCD_PCLK_GPIO,
        .disp_gpio_num = -1,
        .data_gpio_nums = {
            CONFIG_LCD_DATA0_GPIO, CONFIG_LCD_DATA1_GPIO, CONFIG_LCD_DATA2_GPIO, CONFIG_LCD_DATA3_GPIO,
            CONFIG_LCD_DATA4_GPIO, CONFIG_LCD_DATA5_GPIO, CONFIG_LCD_DATA6_GPIO, CONFIG_LCD_DATA7_GPIO,
            CONFIG_LCD_DATA8_GPIO, CONFIG_LCD_DATA9_GPIO, CONFIG_LCD_DATA10_GPIO, CONFIG_LCD_DATA11_GPIO,
            CONFIG_LCD_DATA12_GPIO, CONFIG_LCD_DATA13_GPIO, CONFIG_LCD_DATA14_GPIO, CONFIG_LCD_DATA15_GPIO,
        },
        .flags.fb_in_psram = true,
    };
    ESP_RETURN_ON_ERROR(esp_lcd_new_rgb_panel(&config, panel), TAG, "new RGB panel");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_reset(*panel), TAG, "panel reset");
    return esp_lcd_panel_init(*panel);
}

lv_display_t *bsp_display_start(void)
{
    esp_lcd_panel_handle_t panel = NULL;
    lvgl_port_cfg_t port = ESP_LVGL_PORT_INIT_CONFIG();
    port.task_stack = CONFIG_LVGL_TASK_STACK_SIZE;
    port.task_priority = CONFIG_LVGL_TASK_PRIORITY;
    /* Core 1 belongs to the DSP task (80 % busy during WFM). An unpinned LVGL
     * task that started there got ~15 % of it, so one frame took 0.8 s and
     * touches waited that long while core 0 sat idle. */
    port.task_affinity = 0;
    if (panel_start(&panel) != ESP_OK || lvgl_port_init(&port) != ESP_OK) return NULL;
    const lvgl_port_display_cfg_t display_config = {
        .panel_handle = panel,
        .buffer_size = BSP_LCD_H_RES * CONFIG_LVGL_DRAW_BUF_LINES,
        .hres = BSP_LCD_H_RES,
        .vres = BSP_LCD_V_RES,
        .color_format = LV_COLOR_FORMAT_RGB565,
        .flags.buff_spiram = true,
    };
    const lvgl_port_display_rgb_cfg_t rgb_config = {.flags.bb_mode = true};
    lv_display_t *display = lvgl_port_add_disp_rgb(&display_config, &rgb_config);
    if (!display) return NULL;
    const esp_err_t touch = touch_start(display);
    if (touch != ESP_OK) ESP_LOGW(TAG, "no touch input (%s)", esp_err_to_name(touch));
    return display;
}

bool bsp_display_lock(uint32_t timeout_ms)
{
    return lvgl_port_lock(timeout_ms);
}

void bsp_display_unlock(void)
{
    lvgl_port_unlock();
}
