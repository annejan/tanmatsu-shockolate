// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: MIT
//
// See adlmidi_internal_new.h.

#include <cstddef>
#include <new>

#include "esp_heap_caps.h"

void* adlmidi_internal_new(std::size_t size) __asm__("adlmidi_internal_new");

void* adlmidi_internal_new(std::size_t size)
{
    void* p = heap_caps_malloc(size, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (p == nullptr) {
        p = heap_caps_malloc(size, MALLOC_CAP_DEFAULT);  // slower, but it works
    }
    if (p == nullptr) {
        throw std::bad_alloc();
    }
    return p;  // operator delete frees it with free(), which takes any heap
}
