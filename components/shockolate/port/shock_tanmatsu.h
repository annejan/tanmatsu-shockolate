// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Glue between the ESP-IDF app (main/) and the Shockolate engine.
#pragma once

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

// Mount point of the SD card, and the folder with the game's res folder in
// it. The engine opens its files by relative paths ("res/data/..."); they
// are taken relative to this folder (see shock_tanmatsu.c).
#define SHOCK_SD_MOUNT "/sd"
#define SHOCK_DATA_DIR SHOCK_SD_MOUNT "/shock"

// Run the game on a task with a large PSRAM stack. Returns once the task has
// started; the game restarts the badge into the launcher when it quits.
void shock_tanmatsu_start(void);

// Leave the game and go back to the launcher.
__attribute__((noreturn)) void shock_tanmatsu_quit(void);

// Feed a relative mouse movement / button from a USB mouse (any task).
void shock_input_mouse_move(int dx, int dy);
void shock_input_mouse_button(int button, bool pressed);  // 0 left, 1 right, 2 middle
void shock_input_mouse_wheel(int steps);

// Shows or hides the frame rate in the corner of the picture (sdl_video.c).
void shock_video_toggle_fps(void);

#ifdef __cplusplus
}
#endif
