// SPDX-FileCopyrightText: 1997-2024 Sam Lantinga <slouken@libsdl.org>
// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: Zlib
//
// SDL.h stand-in for the Tanmatsu build of Shockolate.
//
// Shockolate is written against SDL2. The badge has no SDL, so this header
// declares the part of SDL2 that the engine uses, with SDL2's names, types
// and constant values. port/sdl_*.c implement it on the badge: the video
// calls draw on the panel, the events come from the keyboard and a USB
// mouse, and the audio calls feed a software mixer. Calls that only matter
// on a desktop (windows, OpenGL attributes, hints) do nothing.
#pragma once

#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "SDL_scancode.h"

#ifdef __cplusplus
extern "C" {
#endif

// Types

typedef uint8_t  Uint8;
typedef int8_t   Sint8;
typedef uint16_t Uint16;
typedef int16_t  Sint16;
typedef uint32_t Uint32;
typedef int32_t  Sint32;
typedef uint64_t Uint64;
typedef int64_t  Sint64;

typedef enum { SDL_FALSE = 0, SDL_TRUE = 1 } SDL_bool;

// Init

#define SDL_INIT_TIMER 0x00000001u
#define SDL_INIT_AUDIO 0x00000010u
#define SDL_INIT_VIDEO 0x00000020u

int  SDL_Init(Uint32 flags);
void SDL_Quit(void);
const char* SDL_GetError(void);

#define SDL_HINT_NO_SIGNAL_HANDLERS "SDL_NO_SIGNAL_HANDLERS"
#define SDL_HINT_RENDER_DRIVER      "SDL_RENDER_DRIVER"
SDL_bool SDL_SetHint(const char* name, const char* value);

#define SDL_MESSAGEBOX_ERROR 0x10
int SDL_ShowSimpleMessageBox(Uint32 flags, const char* title, const char* message, void* window);

// Memory

#define SDL_memset  memset
#define SDL_memcpy  memcpy
#define SDL_memmove memmove
#define SDL_free    free
#define SDL_malloc  malloc

// Time

Uint32 SDL_GetTicks(void);
void   SDL_Delay(Uint32 ms);

// Threads, mutexes and atomics

typedef struct SDL_Thread SDL_Thread;
typedef int (*SDL_ThreadFunction)(void* data);
SDL_Thread* SDL_CreateThread(SDL_ThreadFunction fn, const char* name, void* data);
void        SDL_DetachThread(SDL_Thread* thread);

typedef struct SDL_mutex SDL_mutex;
SDL_mutex* SDL_CreateMutex(void);
int        SDL_LockMutex(SDL_mutex* mutex);
int        SDL_UnlockMutex(SDL_mutex* mutex);
void       SDL_DestroyMutex(SDL_mutex* mutex);

typedef struct {
    int value;
} SDL_atomic_t;
static inline int SDL_AtomicSet(SDL_atomic_t* a, int v) {
    return __atomic_exchange_n(&a->value, v, __ATOMIC_SEQ_CST);
}
static inline int SDL_AtomicGet(SDL_atomic_t* a) {
    return __atomic_load_n(&a->value, __ATOMIC_SEQ_CST);
}

// Paths: both are the game folder on the SD card, with a trailing slash.

char* SDL_GetBasePath(void);
char* SDL_GetPrefPath(const char* org, const char* app);

// Video

typedef struct SDL_Color {
    Uint8 r, g, b, a;
} SDL_Color;

typedef struct SDL_Palette {
    int        ncolors;
    SDL_Color* colors;
    Uint32     version;
    int        refcount;
} SDL_Palette;

typedef struct SDL_PixelFormat {
    Uint32       format;
    SDL_Palette* palette;
    Uint8        BitsPerPixel;
    Uint8        BytesPerPixel;
} SDL_PixelFormat;

typedef struct SDL_Surface {
    Uint32           flags;
    SDL_PixelFormat* format;
    int              w, h;
    int              pitch;
    void*            pixels;
    void*            userdata;
} SDL_Surface;

typedef struct SDL_Rect {
    int x, y, w, h;
} SDL_Rect;

typedef struct SDL_Window   SDL_Window;
typedef struct SDL_Renderer SDL_Renderer;
typedef struct SDL_Texture  SDL_Texture;
typedef void*               SDL_GLContext;

#define SDL_PIXELFORMAT_RGBA32 0x16762004u

#define SDL_WINDOWPOS_CENTERED        0x2FFF0000u
#define SDL_WINDOW_FULLSCREEN         0x00000001u
#define SDL_WINDOW_OPENGL             0x00000002u
#define SDL_WINDOW_HIDDEN             0x00000008u
#define SDL_WINDOW_RESIZABLE          0x00000020u
#define SDL_WINDOW_MAXIMIZED          0x00000080u
#define SDL_WINDOW_INPUT_FOCUS        0x00000200u
#define SDL_WINDOW_FULLSCREEN_DESKTOP (SDL_WINDOW_FULLSCREEN | 0x00001000u)
#define SDL_WINDOW_ALLOW_HIGHDPI      0x00002000u

#define SDL_RENDERER_PRESENTVSYNC 0x00000004u

// OpenGL: Shock.c sets the attributes even without the OpenGL renderer.
typedef enum {
    SDL_GL_RED_SIZE,
    SDL_GL_GREEN_SIZE,
    SDL_GL_BLUE_SIZE,
    SDL_GL_ALPHA_SIZE,
    SDL_GL_BUFFER_SIZE,
    SDL_GL_DOUBLEBUFFER,
    SDL_GL_DEPTH_SIZE,
    SDL_GL_STENCIL_SIZE,
    SDL_GL_CONTEXT_MAJOR_VERSION = 17,
    SDL_GL_CONTEXT_MINOR_VERSION,
    SDL_GL_CONTEXT_PROFILE_MASK = 21,
    SDL_GL_SHARE_WITH_CURRENT_CONTEXT,
} SDL_GLattr;
#define SDL_GL_CONTEXT_PROFILE_CORE 0x0001
static inline int SDL_GL_SetAttribute(SDL_GLattr attr, int value) {
    (void)attr;
    (void)value;
    return 0;
}

typedef enum { SDL_BLENDMODE_NONE = 0, SDL_BLENDMODE_BLEND = 1 } SDL_BlendMode;

SDL_Window* SDL_CreateWindow(const char* title, int x, int y, int w, int h, Uint32 flags);
void        SDL_ShowWindow(SDL_Window* window);
void        SDL_RaiseWindow(SDL_Window* window);
void        SDL_GetWindowSize(SDL_Window* window, int* w, int* h);
void        SDL_SetWindowSize(SDL_Window* window, int w, int h);
void        SDL_SetWindowPosition(SDL_Window* window, int x, int y);
int         SDL_SetWindowFullscreen(SDL_Window* window, Uint32 flags);
Uint32      SDL_GetWindowFlags(SDL_Window* window);

SDL_Renderer* SDL_CreateRenderer(SDL_Window* window, int index, Uint32 flags);
int           SDL_RenderSetLogicalSize(SDL_Renderer* renderer, int w, int h);
void          SDL_RenderGetLogicalSize(SDL_Renderer* renderer, int* w, int* h);
int           SDL_GetRendererOutputSize(SDL_Renderer* renderer, int* w, int* h);
int           SDL_RenderClear(SDL_Renderer* renderer);
int           SDL_RenderCopy(SDL_Renderer* renderer, SDL_Texture* texture, const SDL_Rect* src, const SDL_Rect* dst);
void          SDL_RenderPresent(SDL_Renderer* renderer);

SDL_Texture* SDL_CreateTextureFromSurface(SDL_Renderer* renderer, SDL_Surface* surface);
int          SDL_SetTextureBlendMode(SDL_Texture* texture, SDL_BlendMode mode);
void         SDL_DestroyTexture(SDL_Texture* texture);

SDL_Palette* SDL_AllocPalette(int ncolors);
int          SDL_SetPaletteColors(SDL_Palette* palette, const SDL_Color* colors, int first, int ncolors);

SDL_Surface* SDL_CreateRGBSurface(Uint32 flags, int w, int h, int depth, Uint32 rmask, Uint32 gmask, Uint32 bmask,
                                  Uint32 amask);
SDL_Surface* SDL_CreateRGBSurfaceFrom(void* pixels, int w, int h, int depth, int pitch, Uint32 rmask, Uint32 gmask,
                                      Uint32 bmask, Uint32 amask);
void         SDL_FreeSurface(SDL_Surface* surface);
int          SDL_SetSurfacePalette(SDL_Surface* surface, SDL_Palette* palette);

// Keyboard

typedef Sint32 SDL_Keycode;

#define SDLK_SCANCODE_MASK            (1 << 30)
#define SDL_SCANCODE_TO_KEYCODE(X)    ((X) | SDLK_SCANCODE_MASK)

enum {
    SDLK_UNKNOWN      = 0,
    SDLK_RETURN       = '\r',
    SDLK_ESCAPE       = '\x1B',
    SDLK_BACKSPACE    = '\b',
    SDLK_TAB          = '\t',
    SDLK_SPACE        = ' ',
    SDLK_QUOTE        = '\'',
    SDLK_COMMA        = ',',
    SDLK_MINUS        = '-',
    SDLK_PERIOD       = '.',
    SDLK_SLASH        = '/',
    SDLK_0            = '0',
    SDLK_1            = '1',
    SDLK_2            = '2',
    SDLK_3            = '3',
    SDLK_4            = '4',
    SDLK_5            = '5',
    SDLK_6            = '6',
    SDLK_7            = '7',
    SDLK_8            = '8',
    SDLK_9            = '9',
    SDLK_SEMICOLON    = ';',
    SDLK_EQUALS       = '=',
    SDLK_LEFTBRACKET  = '[',
    SDLK_BACKSLASH    = '\\',
    SDLK_RIGHTBRACKET = ']',
    SDLK_BACKQUOTE    = '`',
    SDLK_a            = 'a',
    SDLK_b            = 'b',
    SDLK_c            = 'c',
    SDLK_d            = 'd',
    SDLK_e            = 'e',
    SDLK_f            = 'f',
    SDLK_g            = 'g',
    SDLK_h            = 'h',
    SDLK_i            = 'i',
    SDLK_j            = 'j',
    SDLK_k            = 'k',
    SDLK_l            = 'l',
    SDLK_m            = 'm',
    SDLK_n            = 'n',
    SDLK_o            = 'o',
    SDLK_p            = 'p',
    SDLK_q            = 'q',
    SDLK_r            = 'r',
    SDLK_s            = 's',
    SDLK_t            = 't',
    SDLK_u            = 'u',
    SDLK_v            = 'v',
    SDLK_w            = 'w',
    SDLK_x            = 'x',
    SDLK_y            = 'y',
    SDLK_z            = 'z',
    SDLK_DELETE       = '\x7F',

    SDLK_CAPSLOCK    = SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_CAPSLOCK),
    SDLK_F1          = SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_F1),
    SDLK_F2          = SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_F2),
    SDLK_F3          = SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_F3),
    SDLK_F4          = SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_F4),
    SDLK_F5          = SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_F5),
    SDLK_F6          = SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_F6),
    SDLK_F7          = SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_F7),
    SDLK_F8          = SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_F8),
    SDLK_F9          = SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_F9),
    SDLK_F10         = SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_F10),
    SDLK_F11         = SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_F11),
    SDLK_F12         = SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_F12),
    SDLK_INSERT      = SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_INSERT),
    SDLK_HOME        = SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_HOME),
    SDLK_PAGEUP      = SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_PAGEUP),
    SDLK_END         = SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_END),
    SDLK_PAGEDOWN    = SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_PAGEDOWN),
    SDLK_RIGHT       = SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_RIGHT),
    SDLK_LEFT        = SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_LEFT),
    SDLK_DOWN        = SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_DOWN),
    SDLK_UP          = SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_UP),
    SDLK_KP_DIVIDE   = SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_KP_DIVIDE),
    SDLK_KP_MULTIPLY = SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_KP_MULTIPLY),
    SDLK_KP_MINUS    = SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_KP_MINUS),
    SDLK_KP_PLUS     = SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_KP_PLUS),
    SDLK_KP_ENTER    = SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_KP_ENTER),
    SDLK_KP_1        = SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_KP_1),
    SDLK_KP_2        = SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_KP_2),
    SDLK_KP_3        = SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_KP_3),
    SDLK_KP_4        = SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_KP_4),
    SDLK_KP_5        = SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_KP_5),
    SDLK_KP_6        = SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_KP_6),
    SDLK_KP_7        = SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_KP_7),
    SDLK_KP_8        = SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_KP_8),
    SDLK_KP_9        = SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_KP_9),
    SDLK_KP_0        = SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_KP_0),
    SDLK_KP_PERIOD   = SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_KP_PERIOD),
    SDLK_KP_EQUALS   = SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_KP_EQUALS),
    SDLK_KP_CLEAR    = SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_KP_CLEAR),
    SDLK_F13         = SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_F13),
    SDLK_F14         = SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_F14),
    SDLK_F15         = SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_F15),
    SDLK_F16         = SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_F16),
    SDLK_F17         = SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_F17),
    SDLK_F18         = SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_F18),
    SDLK_F19         = SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_F19),
    SDLK_F20         = SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_F20),
    SDLK_HELP        = SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_HELP),
    SDLK_MUTE        = SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_MUTE),
    SDLK_VOLUMEUP    = SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_VOLUMEUP),
    SDLK_VOLUMEDOWN  = SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_VOLUMEDOWN),
    SDLK_LCTRL       = SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_LCTRL),
    SDLK_LSHIFT      = SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_LSHIFT),
    SDLK_LALT        = SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_LALT),
    SDLK_LGUI        = SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_LGUI),
    SDLK_RCTRL       = SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_RCTRL),
    SDLK_RSHIFT      = SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_RSHIFT),
    SDLK_RALT        = SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_RALT),
    SDLK_RGUI        = SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_RGUI),
};

typedef enum {
    KMOD_NONE   = 0x0000,
    KMOD_LSHIFT = 0x0001,
    KMOD_RSHIFT = 0x0002,
    KMOD_LCTRL  = 0x0040,
    KMOD_RCTRL  = 0x0080,
    KMOD_LALT   = 0x0100,
    KMOD_RALT   = 0x0200,
    KMOD_LGUI   = 0x0400,
    KMOD_RGUI   = 0x0800,
    KMOD_NUM    = 0x1000,
    KMOD_CAPS   = 0x2000,
} SDL_Keymod;
#define KMOD_CTRL  (KMOD_LCTRL | KMOD_RCTRL)
#define KMOD_SHIFT (KMOD_LSHIFT | KMOD_RSHIFT)
#define KMOD_ALT   (KMOD_LALT | KMOD_RALT)
#define KMOD_GUI   (KMOD_LGUI | KMOD_RGUI)

SDL_Keymod SDL_GetModState(void);

typedef struct SDL_Keysym {
    SDL_Scancode scancode;
    SDL_Keycode  sym;
    Uint16       mod;
    Uint32       unused;
} SDL_Keysym;

// Mouse

#define SDL_BUTTON(X)     (1u << ((X) - 1))
#define SDL_BUTTON_LEFT   1
#define SDL_BUTTON_MIDDLE 2
#define SDL_BUTTON_RIGHT  3
#define SDL_BUTTON_LMASK  SDL_BUTTON(SDL_BUTTON_LEFT)
#define SDL_BUTTON_MMASK  SDL_BUTTON(SDL_BUTTON_MIDDLE)
#define SDL_BUTTON_RMASK  SDL_BUTTON(SDL_BUTTON_RIGHT)

#define SDL_QUERY   -1
#define SDL_DISABLE 0
#define SDL_ENABLE  1

int      SDL_ShowCursor(int toggle);
int      SDL_SetRelativeMouseMode(SDL_bool enabled);
SDL_bool SDL_GetRelativeMouseMode(void);
Uint32   SDL_GetMouseState(int* x, int* y);
Uint32   SDL_GetRelativeMouseState(int* x, int* y);
void     SDL_WarpMouseInWindow(SDL_Window* window, int x, int y);

// Events

typedef enum {
    SDL_FIRSTEVENT      = 0,
    SDL_QUIT            = 0x100,
    SDL_WINDOWEVENT     = 0x200,
    SDL_KEYDOWN         = 0x300,
    SDL_KEYUP           = 0x301,
    SDL_TEXTEDITING     = 0x302,
    SDL_TEXTINPUT       = 0x303,
    SDL_MOUSEMOTION     = 0x400,
    SDL_MOUSEBUTTONDOWN = 0x401,
    SDL_MOUSEBUTTONUP   = 0x402,
    SDL_MOUSEWHEEL      = 0x403,
    SDL_LASTEVENT       = 0xFFFF,
} SDL_EventType;

#define SDL_RELEASED 0
#define SDL_PRESSED  1

typedef enum {
    SDL_WINDOWEVENT_NONE = 0,
    SDL_WINDOWEVENT_MOVED = 4,
    SDL_WINDOWEVENT_RESIZED = 5,
    SDL_WINDOWEVENT_SIZE_CHANGED = 6,
    SDL_WINDOWEVENT_FOCUS_GAINED = 12,
    SDL_WINDOWEVENT_FOCUS_LOST = 13,
} SDL_WindowEventID;

typedef struct SDL_KeyboardEvent {
    Uint32     type;
    Uint32     timestamp;
    Uint32     windowID;
    Uint8      state;
    Uint8      repeat;
    Uint8      padding2;
    Uint8      padding3;
    SDL_Keysym keysym;
} SDL_KeyboardEvent;

#define SDL_TEXTINPUTEVENT_TEXT_SIZE 32
typedef struct SDL_TextInputEvent {
    Uint32 type;
    Uint32 timestamp;
    Uint32 windowID;
    char   text[SDL_TEXTINPUTEVENT_TEXT_SIZE];
} SDL_TextInputEvent;

typedef struct SDL_MouseMotionEvent {
    Uint32 type;
    Uint32 timestamp;
    Uint32 windowID;
    Uint32 which;
    Uint32 state;
    Sint32 x, y;
    Sint32 xrel, yrel;
} SDL_MouseMotionEvent;

typedef struct SDL_MouseButtonEvent {
    Uint32 type;
    Uint32 timestamp;
    Uint32 windowID;
    Uint32 which;
    Uint8  button;
    Uint8  state;
    Uint8  clicks;
    Uint8  padding1;
    Sint32 x, y;
} SDL_MouseButtonEvent;

typedef struct SDL_MouseWheelEvent {
    Uint32 type;
    Uint32 timestamp;
    Uint32 windowID;
    Uint32 which;
    Sint32 x, y;
    Uint32 direction;
} SDL_MouseWheelEvent;

typedef struct SDL_WindowEvent {
    Uint32 type;
    Uint32 timestamp;
    Uint32 windowID;
    Uint8  event;
    Uint8  padding1, padding2, padding3;
    Sint32 data1, data2;
} SDL_WindowEvent;

typedef union SDL_Event {
    Uint32               type;
    SDL_KeyboardEvent    key;
    SDL_TextInputEvent   text;
    SDL_MouseMotionEvent motion;
    SDL_MouseButtonEvent button;
    SDL_MouseWheelEvent  wheel;
    SDL_WindowEvent      window;
    Uint8                padding[56];
} SDL_Event;

int  SDL_PollEvent(SDL_Event* event);
void SDL_FlushEvents(Uint32 min_type, Uint32 max_type);

// Audio

typedef Uint16 SDL_AudioFormat;
#define AUDIO_U8     0x0008
#define AUDIO_S8     0x8008
#define AUDIO_S16LSB 0x8010
#define AUDIO_S16SYS AUDIO_S16LSB

typedef void (*SDL_AudioCallback)(void* userdata, Uint8* stream, int len);

typedef struct SDL_AudioSpec {
    int               freq;
    SDL_AudioFormat   format;
    Uint8             channels;
    Uint8             silence;
    Uint16            samples;
    Uint16            padding;
    Uint32            size;
    SDL_AudioCallback callback;
    void*             userdata;
} SDL_AudioSpec;

typedef Uint32 SDL_AudioDeviceID;

SDL_AudioDeviceID SDL_OpenAudioDevice(const char* device, int iscapture, const SDL_AudioSpec* desired,
                                      SDL_AudioSpec* obtained, int allowed_changes);
void              SDL_PauseAudioDevice(SDL_AudioDeviceID dev, int pause_on);
void              SDL_CloseAudio(void);

// Converts 8 bit unsigned mono (the movies and audio logs) to the mixer's
// 16 bit stereo, at the mixer's rate.
typedef struct SDL_AudioStream SDL_AudioStream;
SDL_AudioStream* SDL_NewAudioStream(SDL_AudioFormat src_format, Uint8 src_channels, int src_rate,
                                    SDL_AudioFormat dst_format, Uint8 dst_channels, int dst_rate);
int              SDL_AudioStreamPut(SDL_AudioStream* stream, const void* buf, int len);
int              SDL_AudioStreamGet(SDL_AudioStream* stream, void* buf, int len);
int              SDL_AudioStreamAvailable(SDL_AudioStream* stream);
void             SDL_AudioStreamClear(SDL_AudioStream* stream);
void             SDL_FreeAudioStream(SDL_AudioStream* stream);

// RWops: only reading from memory, for Mix_LoadWAV_RW.
typedef struct SDL_RWops {
    const Uint8* base;
    size_t       size;
} SDL_RWops;
SDL_RWops* SDL_RWFromConstMem(const void* mem, int size);

#ifdef __cplusplus
}
#endif
