// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Sampling profiler for the debug build: where does the game's core spend
// its time?
//
// A hardware timer interrupts the game's core 1000 times a second. The
// interrupt handler takes the address the core was running (mepc) and puts
// it in a ring buffer in PSRAM. profiler_flush(), from the heartbeat task on
// the other core, appends the new addresses to /sd/shock/profile.bin as
// little-endian 32-bit words. On the PC, riscv32-esp-elf-addr2line turns
// them into function names (see README.md, "Profiling").

#include "profiler.h"

#include <stdint.h>
#include <stdio.h>
#include <unistd.h>

#include "driver/gptimer.h"
#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "riscv/csr.h"
#include "shock_tanmatsu.h"

static const char TAG[] = "profiler";

#define PROFILE_RATE_HZ 1000
#define RING_SIZE       (64 * 1024)  // 65 s of samples between flushes at most

static uint32_t*         ring;
static volatile uint32_t head;  // written by the interrupt only
static uint32_t          tail;  // read by profiler_flush() only
static FILE*             out;

static bool IRAM_ATTR on_alarm(gptimer_handle_t timer, const gptimer_alarm_event_data_t* event, void* arg) {
    (void)timer;
    (void)event;
    (void)arg;
    // mepc still holds the address the core was interrupted at: the
    // interrupt entry code saves it but does not change it.
    uint32_t h        = head;
    ring[h % RING_SIZE] = (uint32_t)RV_READ_CSR(mepc);
    head              = h + 1;
    return false;
}

void profiler_start(void) {
    ring = heap_caps_malloc(RING_SIZE * sizeof(uint32_t), MALLOC_CAP_SPIRAM);
    out  = fopen(SHOCK_DATA_DIR "/profile.bin", "wb");
    if (ring == NULL || out == NULL) {
        ESP_LOGW(TAG, "No memory or file for the profile");
        return;
    }

    // The interrupt goes to the core that registers the callbacks: this one.
    gptimer_handle_t        timer  = NULL;
    const gptimer_config_t  config = {
         .clk_src       = GPTIMER_CLK_SRC_DEFAULT,
         .direction     = GPTIMER_COUNT_UP,
         .resolution_hz = 1000000,
    };
    const gptimer_alarm_config_t alarm = {
        .alarm_count                = 1000000 / PROFILE_RATE_HZ,
        .reload_count               = 0,
        .flags.auto_reload_on_alarm = true,
    };
    const gptimer_event_callbacks_t callbacks = {.on_alarm = on_alarm};
    if (gptimer_new_timer(&config, &timer) != ESP_OK || gptimer_set_alarm_action(timer, &alarm) != ESP_OK ||
        gptimer_register_event_callbacks(timer, &callbacks, NULL) != ESP_OK || gptimer_enable(timer) != ESP_OK ||
        gptimer_start(timer) != ESP_OK) {
        ESP_LOGW(TAG, "Could not start the profile timer");
        return;
    }
    ESP_LOGI(TAG, "Sampling core %d at %d Hz into %s/profile.bin", xPortGetCoreID(), PROFILE_RATE_HZ,
             SHOCK_DATA_DIR);
}

void profiler_flush(void) {
    if (out == NULL || ring == NULL) {
        return;
    }
    uint32_t h = head;
    if (h - tail > RING_SIZE) {
        tail = h - RING_SIZE;  // overrun: keep the newest
    }
    while (tail != h) {
        uint32_t start = tail % RING_SIZE;
        uint32_t n     = h - tail;
        if (n > RING_SIZE - start) {
            n = RING_SIZE - start;
        }
        fwrite(ring + start, sizeof(uint32_t), n, out);
        tail += n;
    }
    fflush(out);
    fsync(fileno(out));
}
