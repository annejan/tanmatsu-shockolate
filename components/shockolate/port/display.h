// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: MIT

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/// Set up presenting a landscape RGB565 picture of width x height on the panel.
/// The picture is scaled up by the largest factor that fits (in steps of 1/16
/// with the PPA, whole steps without), rotated to match the panel and centred.
esp_err_t display_init(size_t width, size_t height);

/// Change the size of the pictures display_present() gets, between frames.
esp_err_t display_set_picture_size(size_t width, size_t height);

/// Allocate a picture buffer that display_present() can hand to the PPA as-is.
uint16_t* display_alloc_buffer(size_t width, size_t height);

/// Put a picture on the panel. Blocks until the PPA has finished reading it.
void display_present(const uint16_t* picture);

/// Start putting a picture on the panel and return at once. A task on core 1
/// scales and flips it. Do not write the picture until display_present_wait()
/// returns or the next display_present_async() call has returned.
void display_present_async(const uint16_t* picture);

/// Makes the picture on the present task, before it goes to the panel.
typedef void (*display_render_fn)(uint16_t* picture, void* arg);
/// As display_present_async(), but render(picture, arg) first fills the
/// picture on the present task (core 1).
void display_present_render_async(uint16_t* picture, display_render_fn render, void* arg);
/// Wait until the picture from display_present_async() is on the panel.
void display_present_wait(void);

#ifdef __cplusplus
}
#endif
