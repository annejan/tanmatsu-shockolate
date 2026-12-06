// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Input for Shockolate on the Tanmatsu: SDL2 keyboard and mouse events for
// Libraries/INPUT/Source/sdl_events.c, made from the badge's keyboard and a
// USB mouse.
//
// The BSP reports PC set 1 scancodes; they become SDL key events. Printable
// characters also come as SDL_TEXTINPUT, which is where the game takes them
// from (it ignores the key-down of a printable key without Ctrl or Alt).
//
// System Shock needs a mouse. Without one plugged in, the badge's own keys
// stand in for it:
//   arrow keys    move the cursor, faster the longer they are held. In
//                 mouselook mode (F) they turn the view instead.
//   left space    left mouse button
//   right space   right mouse button
//   middle space  the space bar (jump)
// A USB mouse feeds in through shock_input_mouse_*() at the same time.

#include "SDL.h"

#include <ctype.h>
#include <string.h>

#include "audio.h"
#include "bsp/input.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "shock_tanmatsu.h"

typedef struct {
    uint16_t pc;
    uint16_t sdl;
} scancode_map_t;

// PC set 1 (BSP) to SDL scancode (USB HID usage).
static const scancode_map_t scancode_map[] = {
    {BSP_INPUT_SCANCODE_ESC, SDL_SCANCODE_ESCAPE},
    {BSP_INPUT_SCANCODE_1, SDL_SCANCODE_1},
    {BSP_INPUT_SCANCODE_2, SDL_SCANCODE_2},
    {BSP_INPUT_SCANCODE_3, SDL_SCANCODE_3},
    {BSP_INPUT_SCANCODE_4, SDL_SCANCODE_4},
    {BSP_INPUT_SCANCODE_5, SDL_SCANCODE_5},
    {BSP_INPUT_SCANCODE_6, SDL_SCANCODE_6},
    {BSP_INPUT_SCANCODE_7, SDL_SCANCODE_7},
    {BSP_INPUT_SCANCODE_8, SDL_SCANCODE_8},
    {BSP_INPUT_SCANCODE_9, SDL_SCANCODE_9},
    {BSP_INPUT_SCANCODE_0, SDL_SCANCODE_0},
    {BSP_INPUT_SCANCODE_MINUS, SDL_SCANCODE_MINUS},
    {BSP_INPUT_SCANCODE_EQUAL, SDL_SCANCODE_EQUALS},
    {BSP_INPUT_SCANCODE_BACKSPACE, SDL_SCANCODE_BACKSPACE},
    {BSP_INPUT_SCANCODE_TAB, SDL_SCANCODE_TAB},
    {BSP_INPUT_SCANCODE_Q, SDL_SCANCODE_Q},
    {BSP_INPUT_SCANCODE_W, SDL_SCANCODE_W},
    {BSP_INPUT_SCANCODE_E, SDL_SCANCODE_E},
    {BSP_INPUT_SCANCODE_R, SDL_SCANCODE_R},
    {BSP_INPUT_SCANCODE_T, SDL_SCANCODE_T},
    {BSP_INPUT_SCANCODE_Y, SDL_SCANCODE_Y},
    {BSP_INPUT_SCANCODE_U, SDL_SCANCODE_U},
    {BSP_INPUT_SCANCODE_I, SDL_SCANCODE_I},
    {BSP_INPUT_SCANCODE_O, SDL_SCANCODE_O},
    {BSP_INPUT_SCANCODE_P, SDL_SCANCODE_P},
    {BSP_INPUT_SCANCODE_LEFTBRACE, SDL_SCANCODE_LEFTBRACKET},
    {BSP_INPUT_SCANCODE_RIGHTBRACE, SDL_SCANCODE_RIGHTBRACKET},
    {BSP_INPUT_SCANCODE_ENTER, SDL_SCANCODE_RETURN},
    {BSP_INPUT_SCANCODE_LEFTCTRL, SDL_SCANCODE_LCTRL},
    {BSP_INPUT_SCANCODE_A, SDL_SCANCODE_A},
    {BSP_INPUT_SCANCODE_S, SDL_SCANCODE_S},
    {BSP_INPUT_SCANCODE_D, SDL_SCANCODE_D},
    {BSP_INPUT_SCANCODE_F, SDL_SCANCODE_F},
    {BSP_INPUT_SCANCODE_G, SDL_SCANCODE_G},
    {BSP_INPUT_SCANCODE_H, SDL_SCANCODE_H},
    {BSP_INPUT_SCANCODE_J, SDL_SCANCODE_J},
    {BSP_INPUT_SCANCODE_K, SDL_SCANCODE_K},
    {BSP_INPUT_SCANCODE_L, SDL_SCANCODE_L},
    {BSP_INPUT_SCANCODE_SEMICOLON, SDL_SCANCODE_SEMICOLON},
    {BSP_INPUT_SCANCODE_APOSTROPHE, SDL_SCANCODE_APOSTROPHE},
    {BSP_INPUT_SCANCODE_GRAVE, SDL_SCANCODE_GRAVE},
    {BSP_INPUT_SCANCODE_LEFTSHIFT, SDL_SCANCODE_LSHIFT},
    {BSP_INPUT_SCANCODE_BACKSLASH, SDL_SCANCODE_BACKSLASH},
    {BSP_INPUT_SCANCODE_Z, SDL_SCANCODE_Z},
    {BSP_INPUT_SCANCODE_X, SDL_SCANCODE_X},
    {BSP_INPUT_SCANCODE_C, SDL_SCANCODE_C},
    {BSP_INPUT_SCANCODE_V, SDL_SCANCODE_V},
    {BSP_INPUT_SCANCODE_B, SDL_SCANCODE_B},
    {BSP_INPUT_SCANCODE_N, SDL_SCANCODE_N},
    {BSP_INPUT_SCANCODE_M, SDL_SCANCODE_M},
    {BSP_INPUT_SCANCODE_COMMA, SDL_SCANCODE_COMMA},
    {BSP_INPUT_SCANCODE_DOT, SDL_SCANCODE_PERIOD},
    {BSP_INPUT_SCANCODE_SLASH, SDL_SCANCODE_SLASH},
    {BSP_INPUT_SCANCODE_RIGHTSHIFT, SDL_SCANCODE_RSHIFT},
    {BSP_INPUT_SCANCODE_KPASTERISK, SDL_SCANCODE_KP_MULTIPLY},
    {BSP_INPUT_SCANCODE_LEFTALT, SDL_SCANCODE_LALT},
    {BSP_INPUT_SCANCODE_CAPSLOCK, SDL_SCANCODE_CAPSLOCK},
    {BSP_INPUT_SCANCODE_F1, SDL_SCANCODE_F1},
    {BSP_INPUT_SCANCODE_F2, SDL_SCANCODE_F2},
    {BSP_INPUT_SCANCODE_F3, SDL_SCANCODE_F3},
    {BSP_INPUT_SCANCODE_F4, SDL_SCANCODE_F4},
    {BSP_INPUT_SCANCODE_F5, SDL_SCANCODE_F5},
    {BSP_INPUT_SCANCODE_F6, SDL_SCANCODE_F6},
    {BSP_INPUT_SCANCODE_F7, SDL_SCANCODE_F7},
    {BSP_INPUT_SCANCODE_F8, SDL_SCANCODE_F8},
    {BSP_INPUT_SCANCODE_F9, SDL_SCANCODE_F9},
    {BSP_INPUT_SCANCODE_F10, SDL_SCANCODE_F10},
    {BSP_INPUT_SCANCODE_NUMLOCK, SDL_SCANCODE_NUMLOCKCLEAR},
    {BSP_INPUT_SCANCODE_SCROLLLOCK, SDL_SCANCODE_SCROLLLOCK},
    {BSP_INPUT_SCANCODE_KP7, SDL_SCANCODE_KP_7},
    {BSP_INPUT_SCANCODE_KP8, SDL_SCANCODE_KP_8},
    {BSP_INPUT_SCANCODE_KP9, SDL_SCANCODE_KP_9},
    {BSP_INPUT_SCANCODE_KPMINUS, SDL_SCANCODE_KP_MINUS},
    {BSP_INPUT_SCANCODE_KP4, SDL_SCANCODE_KP_4},
    {BSP_INPUT_SCANCODE_KP5, SDL_SCANCODE_KP_5},
    {BSP_INPUT_SCANCODE_KP6, SDL_SCANCODE_KP_6},
    {BSP_INPUT_SCANCODE_KPPLUS, SDL_SCANCODE_KP_PLUS},
    {BSP_INPUT_SCANCODE_KP1, SDL_SCANCODE_KP_1},
    {BSP_INPUT_SCANCODE_KP2, SDL_SCANCODE_KP_2},
    {BSP_INPUT_SCANCODE_KP3, SDL_SCANCODE_KP_3},
    {BSP_INPUT_SCANCODE_KP0, SDL_SCANCODE_KP_0},
    {BSP_INPUT_SCANCODE_KPDOT, SDL_SCANCODE_KP_PERIOD},
    {BSP_INPUT_SCANCODE_F11, SDL_SCANCODE_F11},
    {BSP_INPUT_SCANCODE_F12, SDL_SCANCODE_F12},
    {BSP_INPUT_SCANCODE_ESCAPED_KPENTER, SDL_SCANCODE_KP_ENTER},
    {BSP_INPUT_SCANCODE_ESCAPED_RCTRL, SDL_SCANCODE_RCTRL},
    {BSP_INPUT_SCANCODE_ESCAPED_GREY_KPSLASH, SDL_SCANCODE_KP_DIVIDE},
    {BSP_INPUT_SCANCODE_ESCAPED_RALT, SDL_SCANCODE_RALT},
    {BSP_INPUT_SCANCODE_ESCAPED_GREY_HOME, SDL_SCANCODE_HOME},
    {BSP_INPUT_SCANCODE_ESCAPED_GREY_PGUP, SDL_SCANCODE_PAGEUP},
    {BSP_INPUT_SCANCODE_ESCAPED_GREY_END, SDL_SCANCODE_END},
    {BSP_INPUT_SCANCODE_ESCAPED_GREY_PGDN, SDL_SCANCODE_PAGEDOWN},
    {BSP_INPUT_SCANCODE_ESCAPED_GREY_INSERT, SDL_SCANCODE_INSERT},
    {BSP_INPUT_SCANCODE_ESCAPED_GREY_DEL, SDL_SCANCODE_DELETE},
};

static SDL_Scancode to_sdl_scancode(uint32_t pc) {
    for (size_t i = 0; i < sizeof(scancode_map) / sizeof(scancode_map[0]); i++) {
        if (scancode_map[i].pc == pc) {
            return (SDL_Scancode)scancode_map[i].sdl;
        }
    }
    return SDL_SCANCODE_UNKNOWN;
}

// SDL keycode of a scancode on a US layout: the unshifted character for
// keys that have one, else the scancode with SDLK_SCANCODE_MASK.
static SDL_Keycode to_keycode(SDL_Scancode sc) {
    if (sc >= SDL_SCANCODE_A && sc <= SDL_SCANCODE_Z) {
        return 'a' + (sc - SDL_SCANCODE_A);
    }
    if (sc >= SDL_SCANCODE_1 && sc <= SDL_SCANCODE_9) {
        return '1' + (sc - SDL_SCANCODE_1);
    }
    switch (sc) {
        case SDL_SCANCODE_0: return '0';
        case SDL_SCANCODE_RETURN: return SDLK_RETURN;
        case SDL_SCANCODE_ESCAPE: return SDLK_ESCAPE;
        case SDL_SCANCODE_BACKSPACE: return SDLK_BACKSPACE;
        case SDL_SCANCODE_TAB: return SDLK_TAB;
        case SDL_SCANCODE_SPACE: return SDLK_SPACE;
        case SDL_SCANCODE_MINUS: return '-';
        case SDL_SCANCODE_EQUALS: return '=';
        case SDL_SCANCODE_LEFTBRACKET: return '[';
        case SDL_SCANCODE_RIGHTBRACKET: return ']';
        case SDL_SCANCODE_BACKSLASH: return '\\';
        case SDL_SCANCODE_SEMICOLON: return ';';
        case SDL_SCANCODE_APOSTROPHE: return '\'';
        case SDL_SCANCODE_GRAVE: return '`';
        case SDL_SCANCODE_COMMA: return ',';
        case SDL_SCANCODE_PERIOD: return '.';
        case SDL_SCANCODE_SLASH: return '/';
        case SDL_SCANCODE_DELETE: return SDLK_DELETE;
        default: return SDL_SCANCODE_TO_KEYCODE(sc);
    }
}

// Event queue

#define QUEUE_SIZE 128
static SDL_Event queue[QUEUE_SIZE];
static int       queue_head, queue_count;

static void push(const SDL_Event* ev) {
    if (queue_count == QUEUE_SIZE) {
        return;
    }
    queue[(queue_head + queue_count) % QUEUE_SIZE] = *ev;
    queue_count++;
}

// Keyboard state

static Uint16 mod_state;

SDL_Keymod SDL_GetModState(void) {
    return (SDL_Keymod)mod_state;
}

static Uint16 mod_of(SDL_Scancode sc) {
    switch (sc) {
        case SDL_SCANCODE_LSHIFT: return KMOD_LSHIFT;
        case SDL_SCANCODE_RSHIFT: return KMOD_RSHIFT;
        case SDL_SCANCODE_LCTRL: return KMOD_LCTRL;
        case SDL_SCANCODE_RCTRL: return KMOD_RCTRL;
        case SDL_SCANCODE_LALT: return KMOD_LALT;
        case SDL_SCANCODE_RALT: return KMOD_RALT;
        default: return 0;
    }
}

static void push_key(SDL_Scancode sc, bool pressed) {
    Uint16 mod = mod_of(sc);
    if (mod) {
        mod_state = pressed ? (mod_state | mod) : (mod_state & ~mod);
    }
    SDL_Event ev;
    memset(&ev, 0, sizeof(ev));
    ev.type                = pressed ? SDL_KEYDOWN : SDL_KEYUP;
    ev.key.state           = pressed ? SDL_PRESSED : SDL_RELEASED;
    ev.key.keysym.scancode = sc;
    ev.key.keysym.sym      = to_keycode(sc);
    ev.key.keysym.mod      = mod_state;
    push(&ev);
}

static void push_text(char c) {
    SDL_Event ev;
    memset(&ev, 0, sizeof(ev));
    ev.type         = SDL_TEXTINPUT;
    ev.text.text[0] = c;
    push(&ev);
}

// Mouse state

static int      mouse_x, mouse_y;
static Uint32   mouse_buttons;
static bool     relative_mode;
static int      rel_x, rel_y;  // for SDL_GetRelativeMouseState
static float    frac_x, frac_y;
static int      cursor_visible = SDL_ENABLE;

static void window_size(int* w, int* h) {
    SDL_GetWindowSize(NULL, w, h);
    if (*w <= 0) *w = 320;
    if (*h <= 0) *h = 200;
}

static void move_mouse(int dx, int dy) {
    if (dx == 0 && dy == 0) {
        return;
    }
    int w, h;
    window_size(&w, &h);
    if (!relative_mode) {
        mouse_x += dx;
        mouse_y += dy;
        if (mouse_x < 0) mouse_x = 0;
        if (mouse_y < 0) mouse_y = 0;
        if (mouse_x >= w) mouse_x = w - 1;
        if (mouse_y >= h) mouse_y = h - 1;
    }
    rel_x += dx;
    rel_y += dy;

    SDL_Event ev;
    memset(&ev, 0, sizeof(ev));
    ev.type         = SDL_MOUSEMOTION;
    ev.motion.state = mouse_buttons;
    ev.motion.x     = mouse_x;
    ev.motion.y     = mouse_y;
    ev.motion.xrel  = dx;
    ev.motion.yrel  = dy;
    push(&ev);
}

static void mouse_button(int sdl_button, bool pressed) {
    Uint32 mask = SDL_BUTTON(sdl_button);
    if (pressed == ((mouse_buttons & mask) != 0)) {
        return;
    }
    mouse_buttons = pressed ? (mouse_buttons | mask) : (mouse_buttons & ~mask);
    SDL_Event ev;
    memset(&ev, 0, sizeof(ev));
    ev.type          = pressed ? SDL_MOUSEBUTTONDOWN : SDL_MOUSEBUTTONUP;
    ev.button.button = sdl_button;
    ev.button.state  = pressed ? SDL_PRESSED : SDL_RELEASED;
    ev.button.clicks = 1;
    ev.button.x      = mouse_x;
    ev.button.y      = mouse_y;
    push(&ev);
}

int SDL_ShowCursor(int toggle) {
    if (toggle == SDL_ENABLE || toggle == SDL_DISABLE) {
        cursor_visible = toggle;
    }
    return cursor_visible;
}

int SDL_SetRelativeMouseMode(SDL_bool enabled) {
    relative_mode = enabled == SDL_TRUE;
    rel_x = rel_y = 0;
    return 0;
}

SDL_bool SDL_GetRelativeMouseMode(void) {
    return relative_mode ? SDL_TRUE : SDL_FALSE;
}

Uint32 SDL_GetMouseState(int* x, int* y) {
    if (x) *x = mouse_x;
    if (y) *y = mouse_y;
    return mouse_buttons;
}

Uint32 SDL_GetRelativeMouseState(int* x, int* y) {
    if (x) *x = rel_x;
    if (y) *y = rel_y;
    rel_x = rel_y = 0;
    return mouse_buttons;
}

void SDL_WarpMouseInWindow(SDL_Window* window, int x, int y) {
    (void)window;
    mouse_x = x;
    mouse_y = y;
}

// USB mouse, from another task.

typedef struct {
    enum { MOUSE_MOVE, MOUSE_BUTTON, MOUSE_WHEEL } type;
    bool    pressed;
    int16_t a, b;
} usb_mouse_event_t;

static QueueHandle_t usb_queue;

static QueueHandle_t usb_mouse_queue(void) {
    if (usb_queue == NULL) {
        usb_queue = xQueueCreate(64, sizeof(usb_mouse_event_t));
    }
    return usb_queue;
}

static void usb_post(usb_mouse_event_t ev) {
    QueueHandle_t q = usb_mouse_queue();
    if (q != NULL) {
        xQueueSend(q, &ev, 0);
    }
}

void shock_input_mouse_move(int dx, int dy) {
    usb_post((usb_mouse_event_t){MOUSE_MOVE, false, (int16_t)dx, (int16_t)dy});
}

void shock_input_mouse_button(int button, bool pressed) {
    usb_post((usb_mouse_event_t){MOUSE_BUTTON, pressed, (int16_t)button, 0});
}

void shock_input_mouse_wheel(int steps) {
    usb_post((usb_mouse_event_t){MOUSE_WHEEL, false, (int16_t)steps, 0});
}

// Arrow keys as a mouse.

static bool    cursor_key[4];  // left, right, up, down
static int64_t cursor_held_since, cursor_last_update;

static void move_cursor_with_keys(void) {
    if (!(cursor_key[0] || cursor_key[1] || cursor_key[2] || cursor_key[3])) {
        return;
    }
    int64_t now  = esp_timer_get_time();
    float   dt   = (now - cursor_last_update) / 1000000.0f;
    float   held = (now - cursor_held_since) / 1000000.0f;
    cursor_last_update = now;
    if (dt > 0.1f) {
        dt = 0.1f;
    }

    // A quarter of the screen width per second at first, up to a whole
    // width per second after holding for a second. Turning in mouselook
    // uses the same speeds.
    int w, h;
    window_size(&w, &h);
    float speed = w * (0.25f + 0.75f * (held > 1.0f ? 1.0f : held));
    frac_x += ((cursor_key[1] ? 1.0f : 0.0f) - (cursor_key[0] ? 1.0f : 0.0f)) * speed * dt;
    frac_y += ((cursor_key[3] ? 1.0f : 0.0f) - (cursor_key[2] ? 1.0f : 0.0f)) * speed * dt;
    int dx = (int)frac_x;
    int dy = (int)frac_y;
    frac_x -= dx;
    frac_y -= dy;
    move_mouse(dx, dy);
}

static void handle_scancode(uint32_t code) {
    bool release = (code & BSP_INPUT_SCANCODE_RELEASE_MODIFIER) != 0;
    code &= ~(uint32_t)BSP_INPUT_SCANCODE_RELEASE_MODIFIER;

    int key = -1;
    switch (code) {
        case BSP_INPUT_SCANCODE_ESCAPED_GREY_LEFT: key = 0; break;
        case BSP_INPUT_SCANCODE_ESCAPED_GREY_RIGHT: key = 1; break;
        case BSP_INPUT_SCANCODE_ESCAPED_GREY_UP: key = 2; break;
        case BSP_INPUT_SCANCODE_ESCAPED_GREY_DOWN: key = 3; break;
        case BSP_INPUT_SCANCODE_SPACE: return;  // the space keys come as navigation events
        case BSP_INPUT_SCANCODE_F2:
            // Alt+F2 shows the frame rate (port/sdl_video.c). F2 alone is an
            // MFD button, so only the combination is kept from the game.
            if (mod_state & KMOD_ALT) {
                if (!release) {
                    shock_video_toggle_fps();
                }
                return;
            }
            break;
        default: break;
    }
    if (key >= 0) {
        bool any_before = cursor_key[0] || cursor_key[1] || cursor_key[2] || cursor_key[3];
        cursor_key[key] = !release;
        if (!any_before && !release) {
            cursor_held_since = cursor_last_update = esp_timer_get_time();
            frac_x = frac_y = 0;
        }
        return;
    }

    SDL_Scancode sc = to_sdl_scancode(code);
    if (sc != SDL_SCANCODE_UNKNOWN) {
        push_key(sc, !release);
    }
}

static void handle_navigation(const bsp_input_event_args_navigation_t* nav) {
    switch (nav->key) {
        case BSP_INPUT_NAVIGATION_KEY_SPACE_L:
            mouse_button(SDL_BUTTON_LEFT, nav->state);
            break;
        case BSP_INPUT_NAVIGATION_KEY_SPACE_R:
            mouse_button(SDL_BUTTON_RIGHT, nav->state);
            break;
        case BSP_INPUT_NAVIGATION_KEY_SPACE_M:
            push_key(SDL_SCANCODE_SPACE, nav->state);
            if (nav->state && !(mod_state & (KMOD_CTRL | KMOD_ALT))) {
                push_text(' ');
            }
            break;
        case BSP_INPUT_NAVIGATION_KEY_VOLUME_UP:
        case BSP_INPUT_NAVIGATION_KEY_VOLUME_DOWN:
            if (nav->state) {
                audio_set_volume(audio_get_volume() + (nav->key == BSP_INPUT_NAVIGATION_KEY_VOLUME_UP ? 5 : -5));
            }
            break;
        default:
            break;  // everything else also arrives as a scancode
    }
}

static void handle_keyboard(const bsp_input_event_args_keyboard_t* kb) {
    // Printable ASCII only, and not with Ctrl or Alt: the game reads those
    // from the key-down event.
    char c = kb->utf8[0];
    if (kb->utf8[1] != '\0' || c == ' ' || !isprint((unsigned char)c)) {
        return;
    }
    if (mod_state & (KMOD_CTRL | KMOD_ALT)) {
        return;
    }
    push_text(c);
}

static void gather(void) {
    static QueueHandle_t input_queue;
    if (input_queue == NULL) {
        bsp_input_get_queue(&input_queue);
    }
    bsp_input_event_t event;
    while (input_queue != NULL && queue_count < QUEUE_SIZE - 4 && xQueueReceive(input_queue, &event, 0) == pdTRUE) {
        switch (event.type) {
            case INPUT_EVENT_TYPE_SCANCODE:
                handle_scancode(event.args_scancode.scancode);
                break;
            case INPUT_EVENT_TYPE_NAVIGATION:
                handle_navigation(&event.args_navigation);
                break;
            case INPUT_EVENT_TYPE_KEYBOARD:
                handle_keyboard(&event.args_keyboard);
                break;
            case INPUT_EVENT_TYPE_ACTION:
                if (event.args_action.type == BSP_INPUT_ACTION_TYPE_POWER_BUTTON && event.args_action.state) {
                    shock_tanmatsu_quit();
                }
                break;
            default:
                break;
        }
    }

    usb_mouse_event_t m;
    QueueHandle_t     q = usb_mouse_queue();
    while (q != NULL && queue_count < QUEUE_SIZE - 4 && xQueueReceive(q, &m, 0) == pdTRUE) {
        switch (m.type) {
            case MOUSE_MOVE:
                move_mouse(m.a, m.b);
                break;
            case MOUSE_BUTTON:
                mouse_button(m.a == 1 ? SDL_BUTTON_RIGHT : (m.a == 2 ? SDL_BUTTON_MIDDLE : SDL_BUTTON_LEFT), m.pressed);
                break;
            case MOUSE_WHEEL:
                if (m.a != 0) {
                    SDL_Event ev;
                    memset(&ev, 0, sizeof(ev));
                    ev.type    = SDL_MOUSEWHEEL;
                    ev.wheel.y = m.a;
                    push(&ev);
                }
                break;
        }
    }

    move_cursor_with_keys();
}

int SDL_PollEvent(SDL_Event* event) {
    if (queue_count == 0) {
        gather();
    }
    if (queue_count == 0) {
        return 0;
    }
    if (event != NULL) {
        *event     = queue[queue_head];
        queue_head = (queue_head + 1) % QUEUE_SIZE;
        queue_count--;
    }
    return 1;
}

void SDL_FlushEvents(Uint32 min_type, Uint32 max_type) {
    SDL_Event kept[QUEUE_SIZE];
    int       n = 0;
    for (int i = 0; i < queue_count; i++) {
        SDL_Event* ev = &queue[(queue_head + i) % QUEUE_SIZE];
        if (ev->type < min_type || ev->type > max_type) {
            kept[n++] = *ev;
        }
    }
    memcpy(queue, kept, n * sizeof(SDL_Event));
    queue_head  = 0;
    queue_count = n;
}
