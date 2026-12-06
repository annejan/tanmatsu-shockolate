// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// USB mouse support through badge_hid (from tanmatsu-lara). badge_hid keeps a
// running total of how far the mouse moved and which buttons are down; a task
// reads it every 10 ms and hands the changes to the game (shock_input_mouse_*).
// USB keyboards go straight into the BSP's input queue, like the built-in one.

#include "usb_mouse.h"

#include "badge_hid_host.h"
#include "bsp/input.h"
#include "bsp/power.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "usb/usb_host.h"
#include "shock_tanmatsu.h"

static char const TAG[] = "usb_mouse";

static void usb_mouse_task(void* arg) {
    (void)arg;

    // Let the game get through its start before the USB host claims its share.
    vTaskDelay(pdMS_TO_TICKS(3000));

    esp_err_t err = bsp_power_set_usb_host_boost_enabled(true);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "USB host power failed: %s", esp_err_to_name(err));
        vTaskDelete(NULL);
        return;
    }

    QueueHandle_t input_queue = NULL;
    bsp_input_get_queue(&input_queue);
    err = badge_hid_init(input_queue);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "USB HID host failed: %s", esp_err_to_name(err));
        bsp_power_set_usb_host_boost_enabled(false);
        vTaskDelete(NULL);
        return;
    }
    ESP_LOGI(TAG, "USB HID host started");

    uint32_t sequence = 0;
    int      x = 0, y = 0, scroll = 0;
    uint8_t  buttons = 0;
    bool     seen    = false;

    int      ticks = 0;
    int      last_devices = -1;
    bool     last_connected = false;
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(10));

        // Take the mouse's latched presses and releases too, so a click
        // shorter than the 10 ms between polls is not lost.
        badge_hid_state_t state;
        badge_hid_take_state(&state, true, false);

        // Once a second: log when what the USB host sees changes.
        if (++ticks % 100 == 0) {
            usb_host_lib_info_t info = {0};
            usb_host_lib_info(&info);
            if (info.num_devices != last_devices || state.device_connected != last_connected) {
                ESP_LOGI(TAG, "USB devices: %d, HID connected: %d (%s)", info.num_devices, state.device_connected,
                         state.protocol);
                last_devices   = info.num_devices;
                last_connected = state.device_connected;
            }
        }
        uint8_t pressed  = state.mouse_pressed & 0x07;
        uint8_t released = state.mouse_released & 0x07;
        if (!state.mouse_seen || (state.sequence == sequence && (pressed | released) == 0)) {
            continue;
        }
        sequence = state.sequence;

        if (!seen) {
            // First report: start counting from here.
            ESP_LOGI(TAG, "Mouse connected: %s %s", state.manufacturer, state.product);
            x = state.mouse_x;
            y = state.mouse_y;
            scroll = state.mouse_scroll;
            seen = true;
        }

        int dx = state.mouse_x - x;
        int dy = state.mouse_y - y;
        if (dx != 0 || dy != 0) {
            shock_input_mouse_move(dx, dy);
        }
        x = state.mouse_x;
        y = state.mouse_y;

        if (state.mouse_scroll != scroll) {
            shock_input_mouse_wheel(state.mouse_scroll - scroll);
            scroll = state.mouse_scroll;
        }

        // button1 is left, button2 right, button3 middle; the game counts 0, 1, 2.
        // A release (perhaps followed by a new press), a press, and a tap
        // (press and release) between two polls all reach the game in order.
        uint8_t now = state.mouse.buttons.val & 0x07;
        for (int b = 0; b < 3; b++) {
            uint8_t bit  = 1 << b;
            bool    down = buttons & bit;
            if (down && (released & bit)) {
                shock_input_mouse_button(b, false);
                down = false;
            }
            if (!down && ((pressed | now) & bit)) {
                shock_input_mouse_button(b, true);
                down = true;
            }
            if (down && !(now & bit)) {
                shock_input_mouse_button(b, false);
                down = false;
            }
            buttons = down ? (buttons | bit) : (buttons & ~bit);
        }
    }
}

void usb_mouse_start(void) {
    xTaskCreatePinnedToCore(usb_mouse_task, "usb-mouse", 4096, NULL, 4, NULL, 1);
}
