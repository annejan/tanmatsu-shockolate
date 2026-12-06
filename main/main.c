// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// System Shock for Tanmatsu: brings up the badge, finds the game data on the
// SD card and hands over to the engine (components/shockolate).

#include <stdio.h>
#include <sys/stat.h>
#include "bsp/device.h"
#include "bsp/display.h"
#include "bsp/input.h"
#include "bsp/storage.h"
#include "esp_log.h"
#include "sdkconfig.h"
#include "esp_pm.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs_flash.h"
#include "pax_fonts.h"
#include "pax_gfx.h"
#include "pax_text.h"
#include "sdlog.h"
#include "shock_tanmatsu.h"
#include "usb_mouse.h"

static char const TAG[] = "main";

// Draws a screen with a title, a message and a footer. Only used before the
// engine owns the display.
static void show_screen(const char* message, const char* footer) {
    size_t                     h_res = 0, v_res = 0;
    bsp_display_color_format_t format = 0;
    bsp_display_endianness_t   endian = 0;
    if (bsp_display_get_parameters(&h_res, &v_res, &format, &endian) == ESP_OK) {
        pax_buf_t fb = {0};
        pax_buf_init(&fb, NULL, h_res, v_res, PAX_BUF_16_565RGB);
        pax_buf_reversed(&fb, endian == BSP_DISPLAY_ENDIAN_BIG);
        switch (bsp_display_get_default_rotation()) {
            case BSP_DISPLAY_ROTATION_90:
                pax_buf_set_orientation(&fb, PAX_O_ROT_CCW);
                break;
            case BSP_DISPLAY_ROTATION_180:
                pax_buf_set_orientation(&fb, PAX_O_ROT_HALF);
                break;
            case BSP_DISPLAY_ROTATION_270:
                pax_buf_set_orientation(&fb, PAX_O_ROT_CW);
                break;
            default:
                break;
        }
        pax_background(&fb, 0xFF000000);
        pax_draw_text(&fb, 0xFF40FF80, pax_font_sky_mono, 24, 48, 40, "System Shock");
        pax_draw_text(&fb, 0xFFFFFFFF, pax_font_sky_mono, 16, 48, 80, message);
        pax_draw_text(&fb, 0xFFA0A0A0, pax_font_sky_mono, 16, 48, pax_buf_get_height(&fb) - 56, footer);
        bsp_display_blit(0, 0, h_res, v_res, pax_buf_get_pixels(&fb));
        bsp_display_wait(UINT32_MAX);
        pax_buf_destroy(&fb);
    }
}

// Shows a message on the panel until a key is pressed, then returns to the
// launcher.
static void fatal_message(const char* message) {
    ESP_LOGE(TAG, "%s", message);
    show_screen(message, "Press any key to return to the launcher");

    QueueHandle_t queue = NULL;
    if (bsp_input_get_queue(&queue) == ESP_OK) {
        bsp_input_event_t event;
        xQueueReset(queue);
        while (xQueueReceive(queue, &event, portMAX_DELAY) == pdTRUE) {
            if (event.type == INPUT_EVENT_TYPE_KEYBOARD || event.type == INPUT_EVENT_TYPE_NAVIGATION) {
                break;
            }
        }
    }
    bsp_device_restart_to_launcher();
}

// The BSP owns the SD card. A card that was busy in the launcher a moment ago
// can need a second try.
//
// The engine keeps its resource files open for the whole game, up to 31 of
// them (MAX_RESFILENUM in ss/src/Libraries/RES/Source/res.h), and the logs and
// saved games come on top. The BSP's default of 10 open files is not enough.
#define SD_MAX_FILES 40

static esp_err_t mount_sd_card(void) {
    esp_err_t err = ESP_FAIL;
    for (int attempt = 0; attempt < 3; attempt++) {
        err = bsp_storage_mount_advanced(BSP_STORAGE_TYPE_SDCARD, SHOCK_SD_MOUNT, SD_MAX_FILES, false);
        if (err == ESP_OK) {
            return ESP_OK;
        }
        ESP_LOGW(TAG, "SD mount attempt %d failed: %s", attempt + 1, esp_err_to_name(err));
        vTaskDelay(pdMS_TO_TICKS(300));
    }
    return err;
}

static bool dir_exists(const char* path) {
    struct stat st;
    return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

void app_main(void) {
    esp_err_t res = nvs_flash_init();
    if (res == ESP_ERR_NVS_NO_FREE_PAGES || res == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        nvs_flash_erase();
        nvs_flash_init();
    }

    const bsp_configuration_t bsp_configuration = {
        .display =
            {
                .requested_color_format = BSP_DISPLAY_COLOR_FORMAT_16_565RGB,
                .num_fbs                = 2,  // the PPA draws into one while the other is on screen
            },
    };
#if CONFIG_PM_ENABLE
    // A game wants the CPU at full speed all the time, not scaled down by
    // dynamic frequency scaling (as in tanmatsu-lara and the Graceloader).
    esp_pm_lock_handle_t pm_lock = NULL;
    if (esp_pm_lock_create(ESP_PM_CPU_FREQ_MAX, 0, "shock", &pm_lock) == ESP_OK) {
        esp_pm_lock_acquire(pm_lock);
    }
#endif

    res = bsp_device_initialize(&bsp_configuration);
    if (res != ESP_OK) {
        ESP_LOGE(TAG, "Failed to initialize BSP: %s", esp_err_to_name(res));
        return;
    }

    if (mount_sd_card() != ESP_OK) {
        fatal_message("No SD card found.\n\nCopy the res folder of System Shock\nto " SHOCK_DATA_DIR "/res on the SD card.");
        return;
    }

    mkdir(SHOCK_DATA_DIR, 0777);
#ifndef SHOCK_RELEASE
    // The P4 has no serial console on the Tanmatsu: keep the log on the card.
    sdlog_start(SHOCK_DATA_DIR "/log.txt", SHOCK_DATA_DIR "/log.old.txt");
#endif
    ESP_LOGI(TAG, "System Shock for Tanmatsu starting");

    if (!dir_exists(SHOCK_DATA_DIR "/res/data")) {
        fatal_message("Game data not found.\n\n"
                      "Copy the res folder of System Shock (CD version\n"
                      "or Enhanced Edition) to " SHOCK_DATA_DIR "/res\n"
                      "on the SD card.");
        return;
    }

    show_screen("Loading...", "Leave the game with Quit in the main menu");
    // The USB HID host logs every gamepad report, about 45 lines a second
    // (as found in tanmatsu-lara): only its warnings.
    esp_log_level_set("BADGE_HID_HOST", ESP_LOG_WARN);
    esp_log_level_set("BADGE_HID_DRIVER", ESP_LOG_WARN);
    shock_tanmatsu_start();
    usb_mouse_start();
}
