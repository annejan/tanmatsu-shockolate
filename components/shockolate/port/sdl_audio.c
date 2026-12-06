// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Sound for Shockolate on the Tanmatsu: the SDL2 audio calls and the part of
// SDL_mixer that MacSrc/SDLSound.c uses, on one software mixer.
//
// The game has three sound sources, which SDL mixes on a desktop:
//   - sound effects: Creative VOC files from the resource files, played on
//     12 channels with SDL_mixer (Mix_PlayChannel);
//   - music: the MIDI synthesizer (libADLMIDI, an OPL3 emulator), hooked into
//     SDL_mixer with Mix_HookMusic;
//   - movie and audio log speech: 8 bit mono pushed into an SDL_AudioStream,
//     which the callback of a second audio device (SDL_OpenAudioDevice) reads.
// Here one task on core 1 (port/audio.c) asks mixer_fill() for 48000 Hz
// stereo and adds all three together.

#include "SDL.h"
#include "SDL_mixer.h"

#include <stdlib.h>
#include <string.h>

#include "audio.h"
#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

static char const TAG[] = "sdl_audio";

#define MIX_RATE     AUDIO_SAMPLE_RATE
#define MAX_CHANNELS 16
#define MAX_FRAMES   1024  // largest block port/audio.c asks for

typedef struct {
    Mix_Chunk* chunk;
    uint32_t   pos;   // in samples, 16.16 fixed point
    uint32_t   step;  // per output frame, 16.16 fixed point
    int        loops; // -1 forever, else how many more times to play
    int        volume;
    int        left, right; // 0-255
} channel_t;

static SemaphoreHandle_t lock;
static channel_t         channels[MAX_CHANNELS];
static int               num_channels = 8;
static bool              mixer_open   = false;

static void (*music_hook)(void* udata, Uint8* stream, int len);
static void* music_arg;
static int   music_volume = MIX_MAX_VOLUME;

static SDL_AudioCallback device_callback;
static void*             device_userdata;
static bool              device_paused = true;

// Mix buffers, in internal RAM: the audio task must not wait on PSRAM
// behind the renderer.
static int32_t DRAM_ATTR acc[MAX_FRAMES * 2];
static int16_t DRAM_ATTR side[MAX_FRAMES * 2];

static void ensure_lock(void) {
    if (lock == NULL) {
        lock = xSemaphoreCreateMutex();
    }
}

#define LOCK()   (ensure_lock(), xSemaphoreTake(lock, portMAX_DELAY))
#define UNLOCK() xSemaphoreGive(lock)

static void mix_channels(int frames) {
    for (int c = 0; c < num_channels; c++) {
        channel_t* ch = &channels[c];
        Mix_Chunk* chunk = ch->chunk;
        if (chunk == NULL) {
            continue;
        }
        uint32_t len   = chunk->bits == 16 ? chunk->alen / 2 : chunk->alen;
        int      gl    = ch->volume * ch->left;  // up to 128 * 255
        int      gr    = ch->volume * ch->right;
        uint32_t pos   = ch->pos;
        uint32_t step  = ch->step;
        for (int i = 0; i < frames; i++) {
            uint32_t idx = pos >> 16;
            if (idx >= len) {
                if (ch->loops != 0) {
                    if (ch->loops > 0) {
                        ch->loops--;
                    }
                    pos -= len << 16;
                    idx = pos >> 16;
                    if (idx >= len) {
                        pos = idx = 0;
                    }
                } else {
                    ch->chunk = NULL;
                    break;
                }
            }
            int s;
            if (chunk->bits == 16) {
                s = ((const int16_t*)chunk->abuf)[idx];
            } else {
                s = ((int)chunk->abuf[idx] - 128) << 8;
            }
            acc[i * 2]     += (s * gl) >> 15;
            acc[i * 2 + 1] += (s * gr) >> 15;
            pos += step;
        }
        ch->pos = pos;
    }
}

static void IRAM_ATTR add_side(int frames, int volume) {
    for (int i = 0; i < frames * 2; i++) {
        acc[i] += (side[i] * volume) >> 7;
    }
}

// Called by port/audio.c on its own task.
void mixer_fill(int16_t* out, int frames) {
    if (frames > MAX_FRAMES) {
        frames = MAX_FRAMES;
    }
    memset(acc, 0, frames * 2 * sizeof(int32_t));

    if (lock != NULL) {
        LOCK();
        mix_channels(frames);
        UNLOCK();
    }

    if (music_hook != NULL) {
        memset(side, 0, frames * 4);
        music_hook(music_arg, (Uint8*)side, frames * 4);
        add_side(frames, music_volume);
    }

    if (device_callback != NULL && !device_paused) {
        memset(side, 0, frames * 4);
        device_callback(device_userdata, (Uint8*)side, frames * 4);
        add_side(frames, MIX_MAX_VOLUME);
    }

    for (int i = 0; i < frames * 2; i++) {
        int32_t v = acc[i];
        out[i]    = v > 32767 ? 32767 : (v < -32768 ? -32768 : v);
    }
}

static void start_output(void) {
    static bool started = false;
    if (!started) {
        started = true;
        audio_start(mixer_fill);
    }
}

// SDL audio device: only the callback, which the mixer calls.

SDL_AudioDeviceID SDL_OpenAudioDevice(const char* device, int iscapture, const SDL_AudioSpec* desired,
                                      SDL_AudioSpec* obtained, int allowed_changes) {
    (void)device;
    (void)iscapture;
    (void)allowed_changes;
    ensure_lock();
    device_userdata = desired->userdata;
    device_callback = desired->callback;
    device_paused   = true;
    if (obtained != NULL) {
        *obtained          = *desired;
        obtained->freq     = MIX_RATE;
        obtained->format   = AUDIO_S16SYS;
        obtained->channels = 2;
        obtained->size     = desired->samples * 4;
    }
    start_output();
    return 2;
}

void SDL_PauseAudioDevice(SDL_AudioDeviceID dev, int pause_on) {
    (void)dev;
    device_paused = pause_on != 0;
}

void SDL_CloseAudio(void) {
    device_callback = NULL;
}

// SDL_AudioStream: 8 bit unsigned mono in, 16 bit stereo at the mixer rate
// out. The game pushes whole 8 KB blocks, far ahead of playback, so the
// input is kept in a buffer that grows.

struct SDL_AudioStream {
    uint8_t* data;
    size_t   size;  // allocated
    size_t   head;  // next byte to play
    size_t   tail;  // end of the data
    uint32_t frac;  // position between data[head] and data[head + 1], 16.16
    uint32_t step;  // input samples per output frame, 16.16
};

SDL_AudioStream* SDL_NewAudioStream(SDL_AudioFormat src_format, Uint8 src_channels, int src_rate,
                                    SDL_AudioFormat dst_format, Uint8 dst_channels, int dst_rate) {
    (void)dst_format;
    (void)dst_channels;
    (void)dst_rate;
    if (src_format != AUDIO_U8 || src_channels != 1 || src_rate <= 0) {
        ESP_LOGE(TAG, "Audio stream format %x/%d/%d is not supported", src_format, src_channels, src_rate);
        return NULL;
    }
    SDL_AudioStream* s = calloc(1, sizeof(*s));
    if (s != NULL) {
        s->step = (uint32_t)(((uint64_t)src_rate << 16) / MIX_RATE);
    }
    return s;
}

int SDL_AudioStreamPut(SDL_AudioStream* s, const void* buf, int len) {
    if (s == NULL || len <= 0) {
        return -1;
    }
    LOCK();
    if (s->head > 0 && s->tail + len > s->size) {
        memmove(s->data, s->data + s->head, s->tail - s->head);
        s->tail -= s->head;
        s->head = 0;
    }
    if (s->tail + len > s->size) {
        size_t   size = (s->tail + len) * 2;
        uint8_t* data = heap_caps_realloc(s->data, size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (data == NULL) {
            UNLOCK();
            return -1;
        }
        s->data = data;
        s->size = size;
    }
    memcpy(s->data + s->tail, buf, len);
    s->tail += len;
    UNLOCK();
    return 0;
}

int SDL_AudioStreamAvailable(SDL_AudioStream* s) {
    if (s == NULL) {
        return 0;
    }
    size_t left = s->tail - s->head;
    if (left == 0) {
        return 0;
    }
    uint64_t frames = (((uint64_t)left << 16) - s->frac) / s->step;
    return frames > 0 ? (int)(frames * 4) : 4;
}

int SDL_AudioStreamGet(SDL_AudioStream* s, void* buf, int len) {
    if (s == NULL) {
        return -1;
    }
    int16_t* out    = buf;
    int      frames = len / 4;
    int      done   = 0;
    LOCK();
    while (done < frames && s->head < s->tail) {
        int v = ((int)s->data[s->head] - 128) << 8;
        out[done * 2] = out[done * 2 + 1] = v;
        done++;
        s->frac += s->step;
        s->head += s->frac >> 16;
        s->frac &= 0xFFFF;
    }
    if (s->head > s->tail) {
        s->head = s->tail;
    }
    UNLOCK();
    return done * 4;
}

void SDL_AudioStreamClear(SDL_AudioStream* s) {
    if (s == NULL) {
        return;
    }
    LOCK();
    s->head = s->tail = 0;
    s->frac = 0;
    UNLOCK();
}

void SDL_FreeAudioStream(SDL_AudioStream* s) {
    if (s == NULL) {
        return;
    }
    LOCK();
    free(s->data);
    free(s);
    UNLOCK();
}

SDL_RWops* SDL_RWFromConstMem(const void* mem, int size) {
    SDL_RWops* rw = malloc(sizeof(*rw));
    if (rw != NULL) {
        rw->base = mem;
        rw->size = size;
    }
    return rw;
}

// SDL_mixer

int Mix_Init(int flags) {
    return flags;
}

int Mix_OpenAudio(int frequency, Uint16 format, int nchannels, int chunksize) {
    (void)frequency;
    (void)format;
    (void)nchannels;
    (void)chunksize;
    ensure_lock();
    mixer_open = true;
    start_output();
    return 0;
}

void Mix_CloseAudio(void) {
    mixer_open = false;
    music_hook = NULL;
}

int Mix_AllocateChannels(int numchans) {
    if (numchans > MAX_CHANNELS) {
        numchans = MAX_CHANNELS;
    }
    if (numchans > 0) {
        LOCK();
        num_channels = numchans;
        UNLOCK();
    }
    return num_channels;
}

void Mix_HookMusic(void (*mix_func)(void* udata, Uint8* stream, int len), void* arg) {
    music_arg  = arg;
    music_hook = mix_func;
}

int Mix_VolumeMusic(int volume) {
    int old = music_volume;
    if (volume >= 0) {
        music_volume = volume > MIX_MAX_VOLUME ? MIX_MAX_VOLUME : volume;
    }
    return old;
}

static uint32_t rd24(const uint8_t* p) {
    return p[0] | (p[1] << 8) | (p[2] << 16);
}
static uint32_t rd32(const uint8_t* p) {
    return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24);
}
static uint16_t rd16(const uint8_t* p) {
    return p[0] | (p[1] << 8);
}

// Creative Voice File: a header, then blocks of a type byte and a 24 bit
// length. The game's sounds are 8 bit unsigned mono in type 1 blocks.
static Mix_Chunk* load_voc(const uint8_t* p, size_t size) {
    if (size < 26) {
        return NULL;
    }
    size_t   off  = rd16(p + 20);
    uint32_t rate = 11025;
    int      bits = 8;

    // First pass: how much sample data is there.
    size_t total = 0;
    for (size_t o = off; o + 4 <= size && p[o] != 0;) {
        uint32_t blen = rd24(p + o + 1);
        uint8_t  type = p[o];
        if (o + 4 + blen > size) {
            blen = size - o - 4;
        }
        if (type == 1 && blen >= 2) {
            total += blen - 2;
        } else if (type == 2) {
            total += blen;
        } else if (type == 9 && blen >= 12) {
            total += blen - 12;
        }
        o += 4 + blen;
    }
    if (total == 0) {
        return NULL;
    }

    Mix_Chunk* chunk = calloc(1, sizeof(*chunk));
    uint8_t*   buf   = heap_caps_malloc(total, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (chunk == NULL || buf == NULL) {
        free(chunk);
        free(buf);
        return NULL;
    }
    size_t n = 0;
    for (size_t o = off; o + 4 <= size && p[o] != 0;) {
        uint32_t blen = rd24(p + o + 1);
        uint8_t  type = p[o];
        if (o + 4 + blen > size) {
            blen = size - o - 4;
        }
        const uint8_t* d = p + o + 4;
        if (type == 1 && blen >= 2) {
            rate = 1000000 / (256 - d[0]);
            memcpy(buf + n, d + 2, blen - 2);
            n += blen - 2;
        } else if (type == 2) {
            memcpy(buf + n, d, blen);
            n += blen;
        } else if (type == 9 && blen >= 12) {
            rate = rd32(d);
            bits = d[4];
            memcpy(buf + n, d + 12, blen - 12);
            n += blen - 12;
        }
        o += 4 + blen;
    }
    chunk->allocated = 1;
    chunk->abuf      = buf;
    chunk->alen      = n;
    chunk->volume    = MIX_MAX_VOLUME;
    chunk->bits      = bits == 16 ? 16 : 8;
    chunk->rate      = rate;
    return chunk;
}

// RIFF WAVE with PCM samples, mono.
static Mix_Chunk* load_wav(const uint8_t* p, size_t size) {
    uint32_t rate = 0;
    int      bits = 0;
    for (size_t o = 12; o + 8 <= size;) {
        uint32_t clen = rd32(p + o + 4);
        if (memcmp(p + o, "fmt ", 4) == 0 && clen >= 16) {
            rate = rd32(p + o + 12);
            bits = rd16(p + o + 22);
        } else if (memcmp(p + o, "data", 4) == 0 && rate != 0) {
            if (o + 8 + clen > size) {
                clen = size - o - 8;
            }
            Mix_Chunk* chunk = calloc(1, sizeof(*chunk));
            uint8_t*   buf   = heap_caps_malloc(clen ? clen : 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
            if (chunk == NULL || buf == NULL) {
                free(chunk);
                free(buf);
                return NULL;
            }
            memcpy(buf, p + o + 8, clen);
            chunk->allocated = 1;
            chunk->abuf      = buf;
            chunk->alen      = clen;
            chunk->volume    = MIX_MAX_VOLUME;
            chunk->bits      = bits == 16 ? 16 : 8;
            chunk->rate      = rate;
            return chunk;
        }
        o += 8 + clen + (clen & 1);
    }
    return NULL;
}

Mix_Chunk* Mix_LoadWAV_RW(SDL_RWops* src, int freesrc) {
    if (src == NULL) {
        return NULL;
    }
    Mix_Chunk* chunk = NULL;
    if (src->size >= 20 && memcmp(src->base, "Creative Voice File", 19) == 0) {
        chunk = load_voc(src->base, src->size);
    } else if (src->size >= 12 && memcmp(src->base, "RIFF", 4) == 0 && memcmp(src->base + 8, "WAVE", 4) == 0) {
        chunk = load_wav(src->base, src->size);
    } else {
        ESP_LOGW(TAG, "Unknown sound format (%u bytes)", (unsigned)src->size);
    }
    if (freesrc) {
        free(src);
    }
    return chunk;
}

void Mix_FreeChunk(Mix_Chunk* chunk) {
    if (chunk == NULL) {
        return;
    }
    // Make sure no channel still plays it.
    LOCK();
    for (int c = 0; c < MAX_CHANNELS; c++) {
        if (channels[c].chunk == chunk) {
            channels[c].chunk = NULL;
        }
    }
    UNLOCK();
    free(chunk->abuf);
    free(chunk);
}

int Mix_PlayChannel(int channel, Mix_Chunk* chunk, int loops) {
    if (chunk == NULL || !mixer_open) {
        return -1;
    }
    LOCK();
    if (channel < 0) {
        for (int c = 0; c < num_channels; c++) {
            if (channels[c].chunk == NULL) {
                channel = c;
                break;
            }
        }
    }
    if (channel < 0 || channel >= num_channels) {
        UNLOCK();
        return -1;
    }
    channel_t* ch = &channels[channel];
    ch->chunk     = chunk;
    ch->pos       = 0;
    ch->step      = (uint32_t)(((uint64_t)chunk->rate << 16) / MIX_RATE);
    ch->loops     = loops;
    ch->volume    = MIX_MAX_VOLUME;
    ch->left      = 255;
    ch->right     = 255;
    UNLOCK();
    return channel;
}

int Mix_HaltChannel(int channel) {
    LOCK();
    if (channel < 0) {
        for (int c = 0; c < MAX_CHANNELS; c++) {
            channels[c].chunk = NULL;
        }
    } else if (channel < MAX_CHANNELS) {
        channels[channel].chunk = NULL;
    }
    UNLOCK();
    return 0;
}

int Mix_Playing(int channel) {
    if (channel < 0) {
        int n = 0;
        for (int c = 0; c < num_channels; c++) {
            n += channels[c].chunk != NULL;
        }
        return n;
    }
    return channel < MAX_CHANNELS && channels[channel].chunk != NULL;
}

int Mix_Volume(int channel, int volume) {
    if (channel < 0 || channel >= MAX_CHANNELS) {
        return MIX_MAX_VOLUME;
    }
    int old = channels[channel].volume;
    if (volume >= 0) {
        channels[channel].volume = volume > MIX_MAX_VOLUME ? MIX_MAX_VOLUME : volume;
    }
    return old;
}

int Mix_SetPanning(int channel, Uint8 left, Uint8 right) {
    if (channel < 0 || channel >= MAX_CHANNELS) {
        return 0;
    }
    channels[channel].left  = left;
    channels[channel].right = right;
    return 1;
}
