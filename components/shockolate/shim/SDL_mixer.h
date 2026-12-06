// SPDX-FileCopyrightText: 1997-2024 Sam Lantinga <slouken@libsdl.org>
// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: Zlib
//
// SDL_mixer.h stand-in for the Tanmatsu build of Shockolate: the part of
// SDL_mixer 2 that MacSrc/SDLSound.c uses, with SDL_mixer's names and values.
// port/mixer_tanmatsu.c implements it.
#pragma once

#include "SDL.h"

#ifdef __cplusplus
extern "C" {
#endif

#define MIX_INIT_MP3       0x00000008
#define MIX_MAX_VOLUME     128
#define MIX_DEFAULT_FORMAT AUDIO_S16SYS

// A decoded sound: 8 or 16 bit mono at its own rate. The mixer resamples
// while it plays.
typedef struct Mix_Chunk {
    int     allocated;
    Uint8*  abuf;   // samples
    Uint32  alen;   // length in bytes
    Uint8   volume; // 0-128
    Uint8   bits;   // 8 (unsigned) or 16 (signed)
    Uint32  rate;   // samples per second
} Mix_Chunk;

int        Mix_Init(int flags);
int        Mix_OpenAudio(int frequency, Uint16 format, int channels, int chunksize);
void       Mix_CloseAudio(void);
int        Mix_AllocateChannels(int numchans);
void       Mix_HookMusic(void (*mix_func)(void* udata, Uint8* stream, int len), void* arg);
int        Mix_VolumeMusic(int volume);
Mix_Chunk* Mix_LoadWAV_RW(SDL_RWops* src, int freesrc);
void       Mix_FreeChunk(Mix_Chunk* chunk);
int        Mix_PlayChannel(int channel, Mix_Chunk* chunk, int loops);
int        Mix_HaltChannel(int channel);
int        Mix_Playing(int channel);
int        Mix_Volume(int channel, int volume);
int        Mix_SetPanning(int channel, Uint8 left, Uint8 right);

#ifdef __cplusplus
}
#endif
