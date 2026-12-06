// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: MIT
//
// Included first in the libADLMIDI files that create the emulated chips
// (see CMakeLists.txt). Their operator new goes to adlmidi_internal_new()
// (adlmidi_alloc.cpp), which allocates from internal RAM: the chip state is
// read for every sample, and from PSRAM that is slow while the game keeps
// the cache busy. Placement new and the rest of the program are unaffected.

#pragma once

#ifdef __cplusplus
#include <cstddef>
void* operator new(std::size_t size) __asm__("adlmidi_internal_new");
#endif
