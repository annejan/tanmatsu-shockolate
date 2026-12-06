// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The rest of SDL2 for Shockolate on the Tanmatsu: start-up, time, threads,
// mutexes and paths.

#include "SDL.h"

#include <stdlib.h>
#include <string.h>

#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "shock_tanmatsu.h"

static char const TAG[] = "sdl";

int SDL_Init(Uint32 flags) {
    (void)flags;
    return 0;
}

void SDL_Quit(void) {}

const char* SDL_GetError(void) {
    return "not supported on the Tanmatsu";
}

SDL_bool SDL_SetHint(const char* name, const char* value) {
    (void)name;
    (void)value;
    return SDL_TRUE;
}

int SDL_ShowSimpleMessageBox(Uint32 flags, const char* title, const char* message, void* window) {
    (void)flags;
    (void)window;
    ESP_LOGE(TAG, "%s: %s", title, message);
    return 0;
}

// Time

Uint32 SDL_GetTicks(void) {
    return (Uint32)(esp_timer_get_time() / 1000);
}

void SDL_Delay(Uint32 ms) {
    // At least one tick, so that a busy-wait loop of SDL_Delay(1) lets the
    // other tasks on the core run.
    TickType_t ticks = pdMS_TO_TICKS(ms);
    vTaskDelay(ticks > 0 ? ticks : 1);
}

// Threads: the MIDI sequencer in MacSrc/Xmi.c is the only one.

struct SDL_Thread {
    SDL_ThreadFunction fn;
    void*              data;
};

static void thread_entry(void* arg) {
    struct SDL_Thread* t = arg;
    t->fn(t->data);
    free(t);
    vTaskDelete(NULL);
}

SDL_Thread* SDL_CreateThread(SDL_ThreadFunction fn, const char* name, void* data) {
    struct SDL_Thread* t = malloc(sizeof(*t));
    if (t == NULL) {
        return NULL;
    }
    t->fn   = fn;
    t->data = data;
    // Core 1, next to the audio task: the game has core 0 to itself.
    if (xTaskCreatePinnedToCore(thread_entry, name ? name : "sdl-thread", 8192, t, 9, NULL, 1) != pdPASS) {
        ESP_LOGE(TAG, "Could not start thread %s", name ? name : "?");
        free(t);
        return NULL;
    }
    return t;
}

void SDL_DetachThread(SDL_Thread* thread) {
    (void)thread;  // the task frees it when it ends
}

struct SDL_mutex {
    SemaphoreHandle_t sem;
};

SDL_mutex* SDL_CreateMutex(void) {
    SDL_mutex* m = malloc(sizeof(*m));
    if (m != NULL) {
        m->sem = xSemaphoreCreateRecursiveMutex();
        if (m->sem == NULL) {
            free(m);
            return NULL;
        }
    }
    return m;
}

int SDL_LockMutex(SDL_mutex* m) {
    if (m == NULL) {
        return -1;
    }
    xSemaphoreTakeRecursive(m->sem, portMAX_DELAY);
    return 0;
}

int SDL_UnlockMutex(SDL_mutex* m) {
    if (m == NULL) {
        return -1;
    }
    xSemaphoreGiveRecursive(m->sem);
    return 0;
}

void SDL_DestroyMutex(SDL_mutex* m) {
    if (m != NULL) {
        vSemaphoreDelete(m->sem);
        free(m);
    }
}

// Paths. Callers free them with SDL_free.

char* SDL_GetBasePath(void) {
    return strdup(SHOCK_DATA_DIR "/");
}

char* SDL_GetPrefPath(const char* org, const char* app) {
    (void)org;
    (void)app;
    return strdup(SHOCK_DATA_DIR "/");
}
