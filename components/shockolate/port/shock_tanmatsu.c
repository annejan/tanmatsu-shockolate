// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Starts the engine on its own task, gives it a way out, and gives it a
// working directory.

#include "shock_tanmatsu.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "bsp/device.h"
#include "crashlog.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_private/esp_clk.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/task.h"
#include "profiler.h"
#include "sdlog.h"

static const char TAG[] = "shock";

// MacSrc/Shock.c
int main(int argc, char** argv);
// Libraries/LG/Source/LOG/src/log.c
void log_set_fp(FILE* fp);

// The engine's call chains run deep, and some functions keep big arrays on
// the stack. The stack lives in PSRAM.
#define GAME_STACK_SIZE (256 * 1024)

static TaskHandle_t game_handle;
#ifndef SHOCK_RELEASE
static FILE* engine_log;

// FATFS writes a file's size to the directory only on fsync() or fclose(): a
// log that is never synced reads as empty after a crash.
static void engine_log_sync(void) {
    if (engine_log != NULL) {
        fflush(engine_log);
        fsync(fileno(engine_log));
    }
}
#endif

static void game_task(void* arg) {
    (void)arg;
    static char  arg0[] = SHOCK_DATA_DIR "/systemshock";
    static char* argv[] = {arg0, NULL};

#ifndef SHOCK_RELEASE
    // The engine's own log (INFO(), ERROR()) goes to stderr, which ESP-IDF
    // keeps per task and sends to the missing serial console. Give the
    // engine's logger a file of its own instead.
    engine_log = fopen(SHOCK_DATA_DIR "/engine.txt", "w");
    if (engine_log != NULL) {
        log_set_fp(engine_log);
    }
    profiler_start();  // on this task's core, the game's
#endif
    ESP_LOGI(TAG, "Starting System Shock, data in %s", SHOCK_DATA_DIR);
    int result = main(1, argv);
    ESP_LOGI(TAG, "System Shock returned %d", result);
    shock_tanmatsu_quit();
}

// A failed allocation is logged at once: what was asked for, and what was
// left. At most a few a second: at start-up the engine finds out how much
// memory there is by asking for less and less (slorkatron_memory_check() in
// GameSrc/cybmem.c), which fails hundreds of times.
static void alloc_failed(size_t size, uint32_t caps, const char* function) {
    static int64_t window_start;
    static int     in_window;
    int64_t        now = esp_timer_get_time();
    if (now - window_start > 1000000) {
        window_start = now;
        in_window    = 0;
    }
    if (++in_window > 5) {
        return;
    }
    ESP_LOGW(TAG, "Allocation of %u bytes (caps 0x%x) failed in %s; internal %u free (largest %u), PSRAM %u free",
             (unsigned)size, (unsigned)caps, function ? function : "?",
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
}

#ifndef SHOCK_RELEASE
// Every two seconds: is the game task alive, and how much memory is left.
static void heartbeat_task(void* arg) {
    (void)arg;
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(2000));
        ESP_LOGI(TAG,
                 "alive: CPU %d MHz, internal %u free (largest %u), PSRAM %u free (largest %u), game stack %u words left",
                 esp_clk_cpu_freq() / 1000000,
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                 (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL),
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
                 (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM),
                 game_handle ? (unsigned)uxTaskGetStackHighWaterMark(game_handle) : 0u);
        sdlog_sync();
        engine_log_sync();
        profiler_flush();
    }
}
#endif

void shock_tanmatsu_start(void) {
    heap_caps_register_failed_alloc_callback(alloc_failed);
    bool               crashed = crashlog_report();
    bool               stalled = crashlog_report_stall();
    esp_reset_reason_t reason  = esp_reset_reason();
    if (reason == ESP_RST_PANIC || reason == ESP_RST_INT_WDT || reason == ESP_RST_TASK_WDT || reason == ESP_RST_WDT) {
        ESP_LOGW(TAG, "The previous run crashed (reset reason %d)", (int)reason);
        crashed = true;
    }
    if (crashed || stalled) {
        // A crash restarts the app, not the launcher. Go to the launcher, so
        // that a crash at start-up does not loop and badgelink can reach the
        // badge (as tanmatsu-lara).
        ESP_LOGW(TAG, "Going to the launcher after the crash");
        sdlog_sync();
        crashlog_reported();
        shock_tanmatsu_quit();
    }
    crashlog_watch();

    BaseType_t res = xTaskCreatePinnedToCoreWithCaps(game_task, "shock", GAME_STACK_SIZE, NULL, 5, &game_handle, 0,
                                                     MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (res != pdPASS) {
        ESP_LOGE(TAG, "Could not start the game task");
    }
#ifndef SHOCK_RELEASE
    xTaskCreatePinnedToCore(heartbeat_task, "ss-heartbeat", 3072, NULL, 2, NULL, 1);
#endif
}

void shock_tanmatsu_quit(void) {
    ESP_LOGI(TAG, "Quitting to the launcher");
    fflush(stdout);
    fflush(stderr);
#ifndef SHOCK_RELEASE
    engine_log_sync();
    profiler_flush();
#endif
    sdlog_stop();
    bsp_device_restart_to_launcher();
    for (;;) {
        vTaskDelay(portMAX_DELAY);
    }
}

// The engine calls exit() when it is done or gives up. On the badge that
// means going back to the launcher (linked with -Wl,--wrap=exit).
__attribute__((noreturn)) void __wrap_exit(int status) {
    ESP_LOGI(TAG, "exit(%d)", status);
    shock_tanmatsu_quit();
}

// ESP-IDF has no working directory, and the engine opens everything by
// relative paths: "res/data/citmat.res", "prefs.txt", "./res/". These
// wrappers (-Wl,--wrap=...) put SHOCK_DATA_DIR in front of a relative path.
// Absolute paths pass unchanged.

#define PATH_SIZE 512

static const char* absolute(const char* path, char* buf) {
    if (path == NULL || path[0] == '/') {
        return path;
    }
    while (path[0] == '.' && path[1] == '/') {
        path += 2;
    }
    if (path[0] == '.' && path[1] == '\0') {
        path++;
    }
    snprintf(buf, PATH_SIZE, "%s%s%s", SHOCK_DATA_DIR, path[0] ? "/" : "", path);
    return buf;
}

FILE* __real_fopen(const char* path, const char* mode);
FILE* __wrap_fopen(const char* path, const char* mode) {
    char buf[PATH_SIZE];
    return __real_fopen(absolute(path, buf), mode);
}

int __real_open(const char* path, int flags, int mode);
int __wrap_open(const char* path, int flags, ...) {
    char    buf[PATH_SIZE];
    va_list ap;
    va_start(ap, flags);
    int mode = (flags & O_CREAT) ? va_arg(ap, int) : 0;
    va_end(ap);
    return __real_open(absolute(path, buf), flags, mode);
}

DIR* __real_opendir(const char* path);
DIR* __wrap_opendir(const char* path) {
    char buf[PATH_SIZE];
    return __real_opendir(absolute(path, buf));
}

int __real_stat(const char* path, struct stat* st);
int __wrap_stat(const char* path, struct stat* st) {
    char buf[PATH_SIZE];
    return __real_stat(absolute(path, buf), st);
}

int __real_access(const char* path, int mode);
int __wrap_access(const char* path, int mode) {
    char buf[PATH_SIZE];
    return __real_access(absolute(path, buf), mode);
}

int __real_unlink(const char* path);
int __wrap_unlink(const char* path) {
    char buf[PATH_SIZE];
    return __real_unlink(absolute(path, buf));
}

int __real_remove(const char* path);
int __wrap_remove(const char* path) {
    char buf[PATH_SIZE];
    return __real_remove(absolute(path, buf));
}

int __real_rename(const char* from, const char* to);
int __wrap_rename(const char* from, const char* to) {
    char a[PATH_SIZE], b[PATH_SIZE];
    return __real_rename(absolute(from, a), absolute(to, b));
}

int __real_mkdir(const char* path, mode_t mode);
int __wrap_mkdir(const char* path, mode_t mode) {
    char buf[PATH_SIZE];
    return __real_mkdir(absolute(path, buf), mode);
}

// The engine's critical_error() prints a message and returns, and the caller
// then carries on with a NULL pointer. On the badge that is a crash and a
// reboot into the game again. Log the error and go back to the launcher
// instead (linked with -Wl,--wrap=critical_error).
void __real_critical_error(unsigned short code);
__attribute__((noreturn)) void __wrap_critical_error(unsigned short code) {
    ESP_LOGE(TAG, "Critical error %u (class %u)", code, code >> 8);
    __real_critical_error(code);
    shock_tanmatsu_quit();
}

#ifndef SHOCK_RELEASE
// Log every resource file the engine opens, and how that went
// (linked with -Wl,--wrap=ResOpenResFile).
int32_t __real_ResOpenResFile(const char* fname, int mode, bool auxinfo);
int32_t __wrap_ResOpenResFile(const char* fname, int mode, bool auxinfo) {
    int32_t res = __real_ResOpenResFile(fname, mode, auxinfo);
    if (res < 0) {
        ESP_LOGE(TAG, "Resource file %s: error %d", fname, (int)res);
    } else {
        ESP_LOGI(TAG, "Resource file %s: file number %d", fname, (int)res);
    }
    return res;
}
#endif
