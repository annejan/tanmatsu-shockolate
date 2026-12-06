// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Video for Shockolate on the Tanmatsu: the SDL2 window, renderer, surface
// and palette calls that MacSrc/Shock.c and MacSrc/ShockBitmap.c make.
//
// The game draws 8 bit pixels into an SDL_Surface (drawSurface) and once per
// frame does SDL_CreateTextureFromSurface, SDL_RenderCopy, SDL_DestroyTexture
// and SDL_RenderPresent. Here SDL_RenderCopy notes which surface to show, and
// SDL_RenderPresent turns it into RGB565 with the surface's palette and hands
// it to port/display.c, which scales it onto the panel on core 1. The game
// draws its own mouse cursor, so there is none to add.
//
// The window has no size of its own: it is always the size of the game's
// picture (320x200 or 640x480), so mouse coordinates are picture coordinates.

#include "SDL.h"

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "crashlog.h"
#include "display.h"
#include "driver/ppa.h"
#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "shock_tanmatsu.h"

static char const TAG[] = "sdl_video";

struct SDL_Window {
    int w, h;
};

struct SDL_Renderer {
    int          logical_w, logical_h;
    SDL_Surface* source;  // from SDL_RenderCopy, for SDL_RenderPresent
};

struct SDL_Texture {
    SDL_Surface* surface;
};

static struct SDL_Window   the_window;
static struct SDL_Renderer the_renderer;

// Two pictures: one being converted while the PPA reads the other.
static uint16_t* pictures[2];
static int       picture_index;
static int       picture_w, picture_h;

static uint16_t DRAM_ATTR lut[256];
// The same palette as ARGB8888, for the PPA (blend_convert())
static uint32_t           clut[256];
// The PPA's blending engine turns the 8-bit picture into RGB565 through
// clut[] (L8 input, components/esp_driver_ppa from the Descent port), in
// about half the time of convert(). convert() stays as the fallback.
static ppa_client_handle_t blend_client;
static bool                blend_failed;
static SDL_Palette*       lut_palette;
static Uint32             lut_version = ~0u;

SDL_Window* SDL_CreateWindow(const char* title, int x, int y, int w, int h, Uint32 flags) {
    (void)x;
    (void)y;
    (void)flags;
    ESP_LOGI(TAG, "Window \"%s\", %dx%d", title, w, h);
    the_window.w = w;
    the_window.h = h;
    return &the_window;
}

void SDL_ShowWindow(SDL_Window* window) {
    (void)window;
}

void SDL_RaiseWindow(SDL_Window* window) {
    (void)window;
}

void SDL_GetWindowSize(SDL_Window* window, int* w, int* h) {
    (void)window;
    if (w) *w = the_renderer.logical_w ? the_renderer.logical_w : the_window.w;
    if (h) *h = the_renderer.logical_h ? the_renderer.logical_h : the_window.h;
}

void SDL_SetWindowSize(SDL_Window* window, int w, int h) {
    (void)window;
    the_window.w = w;
    the_window.h = h;
}

void SDL_SetWindowPosition(SDL_Window* window, int x, int y) {
    (void)window;
    (void)x;
    (void)y;
}

int SDL_SetWindowFullscreen(SDL_Window* window, Uint32 flags) {
    (void)window;
    (void)flags;
    return 0;
}

Uint32 SDL_GetWindowFlags(SDL_Window* window) {
    (void)window;
    return SDL_WINDOW_FULLSCREEN_DESKTOP | SDL_WINDOW_INPUT_FOCUS;
}

SDL_Renderer* SDL_CreateRenderer(SDL_Window* window, int index, Uint32 flags) {
    (void)index;
    (void)flags;
    the_renderer.logical_w = window ? window->w : 0;
    the_renderer.logical_h = window ? window->h : 0;
    return &the_renderer;
}

int SDL_RenderSetLogicalSize(SDL_Renderer* renderer, int w, int h) {
    renderer->logical_w = w;
    renderer->logical_h = h;
    return 0;
}

void SDL_RenderGetLogicalSize(SDL_Renderer* renderer, int* w, int* h) {
    if (w) *w = renderer->logical_w;
    if (h) *h = renderer->logical_h;
}

int SDL_GetRendererOutputSize(SDL_Renderer* renderer, int* w, int* h) {
    SDL_RenderGetLogicalSize(renderer, w, h);
    return 0;
}

int SDL_RenderClear(SDL_Renderer* renderer) {
    (void)renderer;
    return 0;
}

SDL_Texture* SDL_CreateTextureFromSurface(SDL_Renderer* renderer, SDL_Surface* surface) {
    (void)renderer;
    // The game makes one per frame and destroys it before presenting: hand
    // out the same one every time instead of allocating.
    static SDL_Texture texture;
    texture.surface = surface;
    return &texture;
}

int SDL_SetTextureBlendMode(SDL_Texture* texture, SDL_BlendMode mode) {
    (void)texture;
    (void)mode;
    return 0;
}

void SDL_DestroyTexture(SDL_Texture* texture) {
    (void)texture;
}

int SDL_RenderCopy(SDL_Renderer* renderer, SDL_Texture* texture, const SDL_Rect* src, const SDL_Rect* dst) {
    (void)src;
    (void)dst;
    renderer->source = texture ? texture->surface : NULL;
    return 0;
}

static bool set_picture_size(int w, int h) {
    if (pictures[0] != NULL && w == picture_w && h == picture_h) {
        return true;
    }
    if (picture_w != 0) {
        display_present_wait();
    }
    for (int i = 0; i < 2; i++) {
        heap_caps_free(pictures[i]);
        pictures[i] = display_alloc_buffer(w, h);
        if (pictures[i] == NULL) {
            ESP_LOGE(TAG, "No memory for a %dx%d picture", w, h);
            return false;
        }
    }
    esp_err_t res = picture_w == 0 ? display_init(w, h) : display_set_picture_size(w, h);
    if (res != ESP_OK) {
        ESP_LOGE(TAG, "Display setup for %dx%d failed: %s", w, h, esp_err_to_name(res));
        return false;
    }
    picture_w = w;
    picture_h = h;
    ESP_LOGI(TAG, "Picture size %dx%d", w, h);
    return true;
}

static void update_lut(SDL_Palette* palette) {
    if (palette == lut_palette && palette->version == lut_version) {
        return;
    }
    for (int i = 0; i < 256; i++) {
        SDL_Color c = palette->colors[i];
        lut[i]      = (uint16_t)(((c.r >> 3) << 11) | ((c.g >> 2) << 5) | (c.b >> 3));
        clut[i]     = 0xFF000000u | ((uint32_t)c.r << 16) | ((uint32_t)c.g << 8) | c.b;
    }
    lut_palette = palette;
    lut_version = palette->version;
}

static void IRAM_ATTR convert(uint16_t* out, const uint8_t* in, int w, int h, int pitch) {
    for (int y = 0; y < h; y++) {
        const uint32_t* src = (const uint32_t*)(in + y * pitch);
        uint32_t*       dst = (uint32_t*)(out + y * w);
        for (int x = 0; x < w / 4; x++) {
            uint32_t p = src[x];
            dst[0]     = lut[p & 0xFF] | ((uint32_t)lut[(p >> 8) & 0xFF] << 16);
            dst[1]     = lut[(p >> 16) & 0xFF] | ((uint32_t)lut[p >> 24] << 16);
            dst += 2;
        }
    }
}

// The 8-bit picture to RGB565 by the PPA. The blend reads the picture as
// both background and foreground, through clut[], with the foreground
// opaque, so the output is the picture itself. The driver writes back the
// input and invalidates the output in the cache. Returns false if the PPA
// cannot do it, and then it is not tried again.
static bool blend_convert(uint16_t* out, const SDL_Surface* s) {
    if (blend_failed) {
        return false;
    }
    if (blend_client == NULL) {
        const ppa_client_config_t config = {
            .oper_type             = PPA_OPERATION_BLEND,
            .max_pending_trans_num = 1,
        };
        if (ppa_register_client(&config, &blend_client) != ESP_OK) {
            ESP_LOGW(TAG, "No PPA blend client, converting with the CPU");
            blend_failed = true;
            return false;
        }
    }
    const ppa_in_pic_blk_config_t in = {
        .buffer   = s->pixels,
        .pic_w    = (uint32_t)s->pitch,  // one byte per pixel: the row length in memory
        .pic_h    = (uint32_t)s->h,
        .block_w  = (uint32_t)s->w,
        .block_h  = (uint32_t)s->h,
        .blend_cm = PPA_BLEND_COLOR_MODE_A8,  // read as L8 through clut[]
    };
    const ppa_blend_oper_config_t op = {
        .in_bg = in,
        .in_fg = in,
        .out =
            {
                .buffer      = out,
                .buffer_size = ((size_t)s->w * s->h * 2 + 63) & ~(size_t)63,  // as display_alloc_buffer()
                .pic_w       = (uint32_t)s->w,
                .pic_h       = (uint32_t)s->h,
                .blend_cm    = PPA_BLEND_COLOR_MODE_RGB565,
            },
        .bg_alpha_update_mode = PPA_ALPHA_FIX_VALUE,
        .bg_alpha_fix_val     = 255,
        .fg_alpha_update_mode = PPA_ALPHA_FIX_VALUE,
        .fg_alpha_fix_val     = 255,
        .mode                 = PPA_TRANS_MODE_BLOCKING,
    };
    ppa_blend_set_l8_clut(clut);
    esp_err_t res = ppa_do_blend(blend_client, &op);
    ppa_blend_set_l8_clut(NULL);
    if (res != ESP_OK) {
        ESP_LOGW(TAG, "PPA blend failed (%s), converting with the CPU", esp_err_to_name(res));
        ppa_unregister_client(blend_client);
        blend_client = NULL;
        blend_failed = true;
        return false;
    }
    return true;
}

// Frame rate: Alt+F2 shows it in the corner (port/sdl_input.c), and a debug
// build logs it every 5 seconds. As in tanmatsu-lara.

static bool    show_fps;
static char    fps_text[16];
static int64_t shown_time, logged_time;
static int     shown_frames, logged_frames;
// Where a frame's time goes on the game's core, summed over the log period:
// the game itself (from one present to the next), the colour conversion, and
// waiting for the previous picture to be on the panel.
static int64_t last_present_end, time_game, time_convert, time_wait;

void shock_video_toggle_fps(void) {
    show_fps = !show_fps;
}

// 3x5 glyphs, one row per entry, most significant of 3 bits on the left
static const uint8_t fps_font[][5] = {
    {7, 5, 5, 5, 7}, {2, 6, 2, 2, 7}, {7, 1, 7, 4, 7}, {7, 1, 3, 1, 7}, {5, 5, 7, 1, 1},  // 0-4
    {7, 4, 7, 1, 7}, {7, 4, 7, 5, 7}, {7, 1, 1, 1, 1}, {7, 5, 7, 5, 7}, {7, 5, 7, 1, 7},  // 5-9
    {0, 0, 0, 0, 2},                                                                      // .
    {0, 0, 0, 0, 0},                                                                      // space
};

// Yellow digits on black in the bottom left corner, into the RGB565 picture,
// so the game's palette does not matter.
static void draw_fps(uint16_t* picture, int w, int h, const char* text) {
    int scale = w / 160;  // the same size on the panel at 320x200 and 640x480
    if (scale < 1) scale = 1;
    int cell = 4 * scale;
    int len  = (int)strlen(text);
    int x0   = 2 * scale;
    int y0   = h - 7 * scale;
    for (int y = y0 - scale; y < y0 + 6 * scale && y < h; y++) {
        for (int x = x0 - scale; x < x0 + len * cell && x < w; x++) {
            picture[y * w + x] = 0;
        }
    }
    for (int i = 0; i < len; i++) {
        char c     = text[i];
        int  glyph = (c >= '0' && c <= '9') ? c - '0' : (c == '.' ? 10 : 11);
        for (int row = 0; row < 5; row++) {
            for (int col = 0; col < 3; col++) {
                if (!(fps_font[glyph][row] & (4 >> col))) continue;
                for (int dy = 0; dy < scale; dy++) {
                    uint16_t* out = picture + (y0 + row * scale + dy) * w + x0 + i * cell + col * scale;
                    for (int dx = 0; dx < scale; dx++) {
                        out[dx] = 0xFFE0;
                    }
                }
            }
        }
    }
}

static void count_frame(void) {
    int64_t now = esp_timer_get_time();
    if (shown_time == 0) {
        shown_time = logged_time = now;
    }
    shown_frames++;
    logged_frames++;
    if (now - shown_time >= 1000000) {
        snprintf(fps_text, sizeof(fps_text), "%.1f", shown_frames * 1000000.0 / (double)(now - shown_time));
        shown_time   = now;
        shown_frames = 0;
    }
#ifndef SHOCK_RELEASE
    if (now - logged_time >= 5000000) {
        double n = logged_frames > 0 ? logged_frames : 1;
        ESP_LOGI(TAG, "%.1f fps at %dx%d; ms/frame: game %.2f convert %.2f wait %.2f",
                 logged_frames * 1000000.0 / (double)(now - logged_time), picture_w, picture_h,
                 time_game / 1000.0 / n, time_convert / 1000.0 / n, time_wait / 1000.0 / n);
        logged_time   = now;
        logged_frames = 0;
        time_game = time_convert = time_wait = 0;
    }
#endif
}

void SDL_RenderPresent(SDL_Renderer* renderer) {
    SDL_Surface* s = renderer->source;
    if (s == NULL || s->format->palette == NULL) {
        return;
    }
    if (!set_picture_size(s->w, s->h)) {
        return;
    }
    update_lut(s->format->palette);
    uint16_t* picture = pictures[picture_index];
    int64_t   t0      = esp_timer_get_time();
    if (!blend_convert(picture, s)) {
        convert(picture, s->pixels, s->w, s->h, s->pitch);
    }
    count_frame();
    if (show_fps && fps_text[0]) {
        draw_fps(picture, s->w, s->h, fps_text);
    }
    int64_t t1 = esp_timer_get_time();
    display_present_async(picture);
    int64_t t2 = esp_timer_get_time();
    if (last_present_end != 0) {
        time_game += t0 - last_present_end;
    }
    time_convert += t1 - t0;
    time_wait += t2 - t1;
    last_present_end = t2;
    picture_index ^= 1;
    crashlog_progress();
}

SDL_Palette* SDL_AllocPalette(int ncolors) {
    SDL_Palette* p = calloc(1, sizeof(*p));
    if (p == NULL) {
        return NULL;
    }
    p->colors = calloc(ncolors, sizeof(SDL_Color));
    if (p->colors == NULL) {
        free(p);
        return NULL;
    }
    for (int i = 0; i < ncolors; i++) {
        p->colors[i].r = p->colors[i].g = p->colors[i].b = p->colors[i].a = 0xFF;
    }
    p->ncolors  = ncolors;
    p->version  = 1;
    p->refcount = 1;
    return p;
}

int SDL_SetPaletteColors(SDL_Palette* palette, const SDL_Color* colors, int first, int ncolors) {
    if (palette == NULL || first < 0 || first + ncolors > palette->ncolors) {
        return -1;
    }
    memcpy(palette->colors + first, colors, ncolors * sizeof(SDL_Color));
    palette->version++;
    return 0;
}

static SDL_Surface* new_surface(void* pixels, int w, int h, int depth, int pitch) {
    if (depth != 8) {
        ESP_LOGE(TAG, "Only 8 bit surfaces, not %d", depth);
        return NULL;
    }
    SDL_Surface*     s = calloc(1, sizeof(*s));
    SDL_PixelFormat* f = calloc(1, sizeof(*f));
    if (s == NULL || f == NULL) {
        free(s);
        free(f);
        return NULL;
    }
    f->BitsPerPixel  = 8;
    f->BytesPerPixel = 1;
    s->format        = f;
    s->w             = w;
    s->h             = h;
    s->pitch         = pitch;
    if (pixels == NULL) {
        // Rows of a multiple of 4 bytes, for convert().
        s->pitch  = (w + 3) & ~3;
        s->pixels = heap_caps_calloc(1, s->pitch * h, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        s->flags  = 1;  // we own the pixels
        if (s->pixels == NULL) {
            free(f);
            free(s);
            return NULL;
        }
    } else {
        s->pixels = pixels;
    }
    return s;
}

SDL_Surface* SDL_CreateRGBSurface(Uint32 flags, int w, int h, int depth, Uint32 rmask, Uint32 gmask, Uint32 bmask,
                                  Uint32 amask) {
    (void)flags;
    (void)rmask;
    (void)gmask;
    (void)bmask;
    (void)amask;
    return new_surface(NULL, w, h, depth, 0);
}

SDL_Surface* SDL_CreateRGBSurfaceFrom(void* pixels, int w, int h, int depth, int pitch, Uint32 rmask, Uint32 gmask,
                                      Uint32 bmask, Uint32 amask) {
    (void)rmask;
    (void)gmask;
    (void)bmask;
    (void)amask;
    return new_surface(pixels, w, h, depth, pitch);
}

void SDL_FreeSurface(SDL_Surface* surface) {
    if (surface == NULL) {
        return;
    }
    if (the_renderer.source == surface) {
        // The PPA may still read a picture made from it, but not the surface
        // itself: pictures are copies.
        the_renderer.source = NULL;
    }
    if (surface->flags & 1) {
        heap_caps_free(surface->pixels);
    }
    free(surface->format);
    free(surface);
}

int SDL_SetSurfacePalette(SDL_Surface* surface, SDL_Palette* palette) {
    if (surface == NULL) {
        return -1;
    }
    surface->format->palette = palette;
    return 0;
}
