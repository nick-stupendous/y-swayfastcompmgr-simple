#define _POSIX_C_SOURCE 200809L
#include <SDL2/SDL.h>
#include <linux/input-event-codes.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <wayland-server-core.h>
#include <wayland-server-protocol.h>
#include "xdg-shell-protocol.h"

struct srv_surface {
    struct wl_resource *resource;
    struct wl_resource *buffer_res;
    struct wl_resource *frame_cb;
    struct wl_resource *xdg_surface;
    struct wl_resource *xdg_toplevel;
    bool configured;
};

struct srv_state {
    struct wl_display *display;
    struct wl_event_loop *loop;
    struct wl_event_source *sdl_timer;
    SDL_Window *win;
    SDL_Renderer *ren;
    SDL_Texture *tex;
    int tex_w;
    int tex_h;
    struct srv_surface *active_surf;
    struct wl_resource *pointer_res;
    struct wl_resource *keyboard_res;
};

static void blit_shm_to_sdl(struct srv_state *st, struct srv_surface *surf) {
    if (!surf->buffer_res || !st->ren) return;
    struct wl_shm_buffer *shm = wl_shm_buffer_get(surf->buffer_res);
    if (!shm) return;

    int32_t w = wl_shm_buffer_get_width(shm);
    int32_t h = wl_shm_buffer_get_height(shm);
    int32_t stride = wl_shm_buffer_get_stride(shm);
    uint32_t fmt = wl_shm_buffer_get_format(shm);
    Uint32 sdl_fmt = (fmt == WL_SHM_FORMAT_XRGB8888)
                         ? SDL_PIXELFORMAT_XRGB8888
                         : SDL_PIXELFORMAT_ARGB8888;

    if (!st->tex || st->tex_w != w || st->tex_h != h) {
        if (st->tex) SDL_DestroyTexture(st->tex);
        st->tex = SDL_CreateTexture(st->ren, sdl_fmt, SDL_TEXTUREACCESS_STREAMING, w, h);
        if (st->tex) SDL_SetTextureBlendMode(st->tex, SDL_BLENDMODE_NONE);
        st->tex_w = w;
        st->tex_h = h;
        if (st->win) SDL_SetWindowSize(st->win, w, h);
    }
    if (!st->tex) return;

    wl_shm_buffer_begin_access(shm);
    const void *src = wl_shm_buffer_get_data(shm);
    if (src) SDL_UpdateTexture(st->tex, NULL, src, stride);
    wl_shm_buffer_end_access(shm);

    SDL_SetRenderDrawColor(st->ren, 24, 24, 28, 255);
    SDL_RenderClear(st->ren);
    SDL_RenderCopy(st->ren, st->tex, NULL, NULL);
    SDL_RenderPresent(st->ren);
}

static void noop_reg(struct wl_client *c, struct wl_resource *r, struct wl_resource *g) { (void)c;(void)r;(void)g; }
static void noop_int(struct wl_client *c, struct wl_resource *r, int32_t v) { (void)c;(void)r;(void)v; }
static void noop_rect(struct wl_client *c, struct wl_resource *r, int32_t x, int32_t y, int32_t w, int32_t h) { (void)c;(void)r;(void)x;(void)y;(void)w;(void)h; }
static void noop_str(struct wl_client *c, struct wl_resource *r, const char *s) { (void)c;(void)r;(void)s; }
static void noop_void(struct wl_client *c, struct wl_resource *r) { (void)c;(void)r; }
static void noop_size(struct wl_client *c, struct wl_resource *r, int32_t w, int32_t h) { (void)c;(void)r;(void)w;(void)h; }
static void noop_move(struct wl_client *c, struct wl_resource *r, struct wl_resource *s, uint32_t ser) { (void)c;(void)r;(void)s;(void)ser; }
static void noop_resize(struct wl_client *c, struct wl_resource *r, struct wl_resource *s, uint32_t ser, uint32_t e) { (void)c;(void)r;(void)s;(void)ser;(void)e; }
static void noop_menu(struct wl_client *c, struct wl_resource *r, struct wl_resource *s, uint32_t ser, int32_t x, int32_t y) { (void)c;(void)r;(void)s;(void)ser;(void)x;(void)y; }
static void destroy_res(struct wl_client *c, struct wl_resource *r) { (void)c; wl_resource_destroy(r); }

static void create_region(struct wl_client *c, struct wl_resource *r, uint32_t id) {
    (void)r;
    if (!wl_resource_create(c, &wl_region_interface, 1, id)) wl_client_post_no_memory(c);
}

static uint32_t sdl_key_to_linux(SDL_Keycode sym) {
    if (sym >= SDLK_a && sym <= SDLK_z) {
        static const uint32_t map[26] = {
            KEY_A, KEY_B, KEY_C, KEY_D, KEY_E, KEY_F, KEY_G, KEY_H, KEY_I,
            KEY_J, KEY_K, KEY_L, KEY_M, KEY_N, KEY_O, KEY_P, KEY_Q, KEY_R,
            KEY_S, KEY_T, KEY_U, KEY_V, KEY_W, KEY_X, KEY_Y, KEY_Z
        };
        return map[sym - SDLK_a];
    }
    if (sym >= SDLK_1 && sym <= SDLK_9) return KEY_1 + (uint32_t)(sym - SDLK_1);
    if (sym == SDLK_0) return KEY_0;
    switch (sym) {
        case SDLK_RETURN: case SDLK_KP_ENTER: return KEY_ENTER;
        case SDLK_BACKSPACE: return KEY_BACKSPACE;
        case SDLK_TAB: return KEY_TAB;
        case SDLK_SPACE: return KEY_SPACE;
        case SDLK_MINUS: return KEY_MINUS;
        case SDLK_EQUALS: return KEY_EQUAL;
        case SDLK_LEFTBRACKET: return KEY_LEFTBRACE;
        case SDLK_RIGHTBRACKET: return KEY_RIGHTBRACE;
        case SDLK_BACKSLASH: return KEY_BACKSLASH;
        case SDLK_SEMICOLON: return KEY_SEMICOLON;
        case SDLK_QUOTE: return KEY_APOSTROPHE;
        case SDLK_COMMA: return KEY_COMMA;
        case SDLK_PERIOD: return KEY_DOT;
        case SDLK_SLASH: return KEY_SLASH;
        case SDLK_LSHIFT: return KEY_LEFTSHIFT;
        case SDLK_RSHIFT: return KEY_RIGHTSHIFT;
        case SDLK_LCTRL: return KEY_LEFTCTRL;
        case SDLK_RCTRL: return KEY_RIGHTCTRL;
        case SDLK_LALT: return KEY_LEFTALT;
        case SDLK_RALT: return KEY_RIGHTALT;
        case SDLK_LEFT: return KEY_LEFT;
        case SDLK_RIGHT: return KEY_RIGHT;
        case SDLK_UP: return KEY_UP;
        case SDLK_DOWN: return KEY_DOWN;
        default: return 0;
    }
}

static void scale_coords(struct srv_state *st, int sx, int sy, wl_fixed_t *fx, wl_fixed_t *fy) {
    int ww = 0, wh = 0;
    SDL_GetWindowSize(st->win, &ww, &wh);
    double x = (ww > 0 && st->tex_w > 0) ? (double)sx * st->tex_w / ww : (double)sx;
    double y = (wh > 0 && st->tex_h > 0) ? (double)sy * st->tex_h / wh : (double)sy;
    *fx = wl_fixed_from_double(x);
    *fy = wl_fixed_from_double(y);
}

static int on_sigint(int s, void *d) { (void)s; wl_display_terminate(((struct srv_state *)d)->display); return 0; }
static int on_sdl_tick(void *d) {
    struct srv_state *st = d;
    SDL_Event ev;
    while (SDL_PollEvent(&ev)) {
        if (ev.type == SDL_QUIT) { wl_display_terminate(st->display); return 0; }
        uint32_t t = SDL_GetTicks();
        if (ev.type == SDL_MOUSEMOTION && st->pointer_res && st->active_surf) {
            wl_fixed_t fx, fy;
            scale_coords(st, ev.motion.x, ev.motion.y, &fx, &fy);
            wl_pointer_send_motion(st->pointer_res, t, fx, fy);
        } else if ((ev.type == SDL_MOUSEBUTTONDOWN || ev.type == SDL_MOUSEBUTTONUP) && st->pointer_res && st->active_surf) {
            uint32_t btn = 0;
            if (ev.button.button == SDL_BUTTON_LEFT) btn = BTN_LEFT;
            else if (ev.button.button == SDL_BUTTON_RIGHT) btn = BTN_RIGHT;
            else if (ev.button.button == SDL_BUTTON_MIDDLE) btn = BTN_MIDDLE;
            if (btn) {
                uint32_t state = (ev.type == SDL_MOUSEBUTTONDOWN)
                    ? WL_POINTER_BUTTON_STATE_PRESSED : WL_POINTER_BUTTON_STATE_RELEASED;
                wl_pointer_send_button(st->pointer_res, wl_display_next_serial(st->display), t, btn, state);
            }
        } else if (ev.type == SDL_MOUSEWHEEL && st->pointer_res && st->active_surf) {
            wl_pointer_send_axis(st->pointer_res, t, WL_POINTER_AXIS_VERTICAL_SCROLL,
                                 wl_fixed_from_double(-ev.wheel.y * 15.0));
        } else if ((ev.type == SDL_KEYDOWN || ev.type == SDL_KEYUP) && st->keyboard_res && st->active_surf) {
            uint32_t k = sdl_key_to_linux(ev.key.keysym.sym);
            if (k) {
                uint32_t state = (ev.type == SDL_KEYDOWN)
                    ? WL_KEYBOARD_KEY_STATE_PRESSED : WL_KEYBOARD_KEY_STATE_RELEASED;
                wl_keyboard_send_key(st->keyboard_res, wl_display_next_serial(st->display), t, k, state);
            }
        }
    }
    wl_display_flush_clients(st->display);
    wl_event_source_timer_update(st->sdl_timer, 8);
    return 0;
}

struct surf_bind_data { struct srv_state *srv; struct srv_surface *surf; };

static void destroy_surf_bind(struct wl_resource *r) {
    struct surf_bind_data *bd = wl_resource_get_user_data(r);
    if (!bd) return;
    if (bd->srv->active_surf == bd->surf) bd->srv->active_surf = NULL;
    if (bd->surf) {
        if (bd->surf->frame_cb) wl_resource_destroy(bd->surf->frame_cb);
        free(bd->surf);
    }
    free(bd);
}

static void surf_attach(struct wl_client *c, struct wl_resource *r, struct wl_resource *buf, int32_t x, int32_t y) {
    (void)c;(void)x;(void)y;
    ((struct surf_bind_data *)wl_resource_get_user_data(r))->surf->buffer_res = buf;
}

static void surf_frame(struct wl_client *c, struct wl_resource *r, uint32_t id) {
    struct surf_bind_data *bd = wl_resource_get_user_data(r);
    if (bd->surf->frame_cb) wl_resource_destroy(bd->surf->frame_cb);
    bd->surf->frame_cb = wl_resource_create(c, &wl_callback_interface, 1, id);
}

static void send_xdg_configure(struct srv_state *srv, struct srv_surface *surf) {
    if (!surf->xdg_surface) return;
    if (surf->xdg_toplevel) {
        struct wl_array states;
        wl_array_init(&states);
        uint32_t *s = wl_array_add(&states, sizeof(*s));
        if (s) *s = XDG_TOPLEVEL_STATE_ACTIVATED;
        xdg_toplevel_send_configure(surf->xdg_toplevel, 0, 0, &states);
        wl_array_release(&states);
    }
    xdg_surface_send_configure(surf->xdg_surface, wl_display_next_serial(srv->display));
    surf->configured = true;
}

static void send_focus_if_ready(struct srv_state *st, struct srv_surface *surf) {
    uint32_t ser = wl_display_next_serial(st->display);
    if (st->pointer_res && surf) {
        wl_pointer_send_enter(st->pointer_res, ser, surf->resource, 0, 0);
    }
    if (st->keyboard_res && surf) {
        struct wl_array keys;
        wl_array_init(&keys);
        wl_keyboard_send_enter(st->keyboard_res, ser, surf->resource, &keys);
wl_array_release(&keys);
}
}
static void surf_commit(struct wl_client *c, struct wl_resource *r) {
(void)c;
struct surf_bind_data *bd = wl_resource_get_user_data(r);
if (bd->srv->active_surf != bd->surf) {
bd->srv->active_surf = bd->surf;
send_focus_if_ready(bd->srv, bd->surf);
}
if (bd->surf->xdg_surface && !bd->surf->configured) {
send_xdg_configure(bd->srv, bd->surf);
}
if (bd->surf->buffer_res) {
blit_shm_to_sdl(bd->srv, bd->surf);
}
if (bd->surf->frame_cb) {
wl_callback_send_done(bd->surf->frame_cb, SDL_GetTicks());
wl_resource_destroy(bd->surf->frame_cb);
bd->surf->frame_cb = NULL;
}
if (bd->surf->buffer_res) {
wl_buffer_send_release(bd->surf->buffer_res);
}
}
static const struct wl_surface_interface surface_impl = {
.destroy = destroy_res, .attach = surf_attach, .damage = noop_rect,
.frame = surf_frame, .set_opaque_region = noop_reg, .set_input_region = noop_reg,
.commit = surf_commit, .set_buffer_transform = noop_int,
.set_buffer_scale = noop_int, .damage_buffer = noop_rect,
};
static void create_surface(struct wl_client *c, struct wl_resource *r, uint32_t id) {
struct srv_state *srv = wl_resource_get_user_data(r);
struct surf_bind_data *bd = calloc(1, sizeof(*bd));
struct srv_surface *surf = calloc(1, sizeof(*surf));
if (!bd || !surf) { free(bd); free(surf); wl_client_post_no_memory(c); return; }
bd->srv = srv; bd->surf = surf;
surf->resource = wl_resource_create(c, &wl_surface_interface, 4, id);
if (!surf->resource) { free(bd); free(surf); wl_client_post_no_memory(c); return; }
wl_resource_set_implementation(surf->resource, &surface_impl, bd, destroy_surf_bind);
}
static const struct wl_compositor_interface compositor_impl = {
.create_surface = create_surface, .create_region = create_region,
};
static void bind_compositor(struct wl_client *c, void *d, uint32_t v, uint32_t id) {
struct wl_resource *r = wl_resource_create(c, &wl_compositor_interface, v < 4 ? v : 4, id);
if (!r) { wl_client_post_no_memory(c); return; }
wl_resource_set_implementation(r, &compositor_impl, d, NULL);
}
/* --- wl_seat / pointer / keyboard --- */
static void pointer_set_cursor(struct wl_client *c, struct wl_resource *r, uint32_t s, struct wl_resource *surf, int32_t hx, int32_t hy) {
(void)c;(void)r;(void)s;(void)surf;(void)hx;(void)hy;
}
static const struct wl_pointer_interface pointer_impl = {
.set_cursor = pointer_set_cursor, .release = destroy_res,
};
static void destroy_pointer(struct wl_resource *r) {
struct srv_state *st = wl_resource_get_user_data(r);
if (st && st->pointer_res == r) st->pointer_res = NULL;
}
static void seat_get_pointer(struct wl_client *c, struct wl_resource *r, uint32_t id) {
struct srv_state *st = wl_resource_get_user_data(r);
struct wl_resource *pr = wl_resource_create(c, &wl_pointer_interface, 1, id);
if (!pr) { wl_client_post_no_memory(c); return; }
wl_resource_set_implementation(pr, &pointer_impl, st, destroy_pointer);
st->pointer_res = pr;
if (st->active_surf) send_focus_if_ready(st, st->active_surf);
}
static const struct wl_keyboard_interface keyboard_impl = { .release = destroy_res };
static void destroy_keyboard(struct wl_resource *r) {
struct srv_state *st = wl_resource_get_user_data(r);
if (st && st->keyboard_res == r) st->keyboard_res = NULL;
}
static void seat_get_keyboard(struct wl_client *c, struct wl_resource *r, uint32_t id) {
struct srv_state *st = wl_resource_get_user_data(r);
struct wl_resource *kr = wl_resource_create(c, &wl_keyboard_interface, 1, id);
if (!kr) { wl_client_post_no_memory(c); return; }
wl_resource_set_implementation(kr, &keyboard_impl, st, destroy_keyboard);
st->keyboard_res = kr;
if (st->active_surf) send_focus_if_ready(st, st->active_surf);
}
static void seat_get_touch(struct wl_client *c, struct wl_resource *r, uint32_t id) {
(void)r; wl_resource_create(c, &wl_touch_interface, 1, id);
}
static const struct wl_seat_interface seat_impl = {
.get_pointer = seat_get_pointer, .get_keyboard = seat_get_keyboard,
.get_touch = seat_get_touch, .release = destroy_res,
};
static void bind_seat(struct wl_client *c, void *d, uint32_t v, uint32_t id) {
uint32_t ver = v < 5 ? v : 5;
struct wl_resource *r = wl_resource_create(c, &wl_seat_interface, ver, id);
if (!r) { wl_client_post_no_memory(c); return; }
wl_resource_set_implementation(r, &seat_impl, d, NULL);
wl_seat_send_capabilities(r, WL_SEAT_CAPABILITY_POINTER | WL_SEAT_CAPABILITY_KEYBOARD);
if (ver >= 2) wl_seat_send_name(r, "seat0");
}
/* --- xdg-shell --- */
static const struct xdg_toplevel_interface toplevel_impl = {
.destroy = destroy_res, .set_parent = noop_reg, .set_title = noop_str,
.set_app_id = noop_str, .show_window_menu = noop_menu, .move = noop_move,
.resize = noop_resize, .set_max_size = noop_size, .set_min_size = noop_size,
.set_maximized = noop_void, .unset_maximized = noop_void,
.set_fullscreen = noop_reg, .unset_fullscreen = noop_void, .set_minimized = noop_void,
};
static void xdg_ack(struct wl_client *c, struct wl_resource *r, uint32_t s) { (void)c;(void)r;(void)s; }
static void xdg_get_toplevel(struct wl_client *c, struct wl_resource *r, uint32_t id) {
struct surf_bind_data *bd = wl_resource_get_user_data(r);
struct wl_resource *tl = wl_resource_create(c, &xdg_toplevel_interface, 1, id);
if (!tl) { wl_client_post_no_memory(c); return; }
bd->surf->xdg_toplevel = tl;
wl_resource_set_implementation(tl, &toplevel_impl, bd, NULL);
}
static void xdg_get_popup(struct wl_client *c, struct wl_resource *r, uint32_t id, struct wl_resource *p, struct wl_resource *pos) {
(void)r;(void)p;(void)pos; wl_resource_create(c, &xdg_popup_interface, 1, id);
}
static const struct xdg_surface_interface xdg_surface_impl = {
.destroy = destroy_res, .get_toplevel = xdg_get_toplevel, .get_popup = xdg_get_popup,
.set_window_geometry = noop_rect, .ack_configure = xdg_ack,
};
static void xdg_create_pos(struct wl_client *c, struct wl_resource *r, uint32_t id) {
(void)r; wl_resource_create(c, &xdg_positioner_interface, 1, id);
}
static void xdg_get_surface(struct wl_client *c, struct wl_resource *r, uint32_t id, struct wl_resource *surf_res) {
(void)r;
struct surf_bind_data *bd = wl_resource_get_user_data(surf_res);
struct wl_resource *xs = wl_resource_create(c, &xdg_surface_interface, 1, id);
if (!xs) { wl_client_post_no_memory(c); return; }
bd->surf->xdg_surface = xs;
wl_resource_set_implementation(xs, &xdg_surface_impl, bd, NULL);
}
static void xdg_pong(struct wl_client *c, struct wl_resource *r, uint32_t s) { (void)c;(void)r;(void)s; }
static const struct xdg_wm_base_interface wm_base_impl = {
.destroy = destroy_res, .create_positioner = xdg_create_pos,
.get_xdg_surface = xdg_get_surface, .pong = xdg_pong,
};
static void bind_wm_base(struct wl_client *c, void *d, uint32_t v, uint32_t id) {
struct wl_resource *r = wl_resource_create(c, &xdg_wm_base_interface, v < 1 ? v : 1, id);
if (!r) { wl_client_post_no_memory(c); return; }
wl_resource_set_implementation(r, &wm_base_impl, d, NULL);
}
int main(void) {
struct srv_state st = {0};
if (SDL_Init(SDL_INIT_VIDEO) != 0) return 1;
st.win = SDL_CreateWindow("Freeway Display", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
800, 600, SDL_WINDOW_SHOWN | SDL_WINDOW_RESIZABLE);
if (!st.win) return 1;
st.ren = SDL_CreateRenderer(st.win, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
if (!st.ren) st.ren = SDL_CreateRenderer(st.win, -1, SDL_RENDERER_SOFTWARE);
if (!st.ren) return 1;
SDL_SetRenderDrawColor(st.ren, 24, 24, 28, 255);
SDL_RenderClear(st.ren);
SDL_RenderPresent(st.ren);
st.display = wl_display_create();
if (!st.display) return 1;
st.loop = wl_display_get_event_loop(st.display);
wl_event_loop_add_signal(st.loop, SIGINT, on_sigint, &st);
st.sdl_timer = wl_event_loop_add_timer(st.loop, on_sdl_tick, &st);
wl_event_source_timer_update(st.sdl_timer, 8);
if (wl_display_init_shm(st.display) < 0) return 1;
if (!wl_global_create(st.display, &wl_compositor_interface, 4, &st, bind_compositor)) return 1;
if (!wl_global_create(st.display, &xdg_wm_base_interface, 1, &st, bind_wm_base)) return 1;
if (!wl_global_create(st.display, &wl_seat_interface, 2, &st, bind_seat)) return 1;
const char *sock = wl_display_add_socket_auto(st.display);
if (!sock) return 1;
printf("Freeway SDL2 display listening on WAYLAND_DISPLAY=%s\n", sock);
fflush(stdout);
wl_display_run(st.display);
if (st.tex) SDL_DestroyTexture(st.tex);
if (st.ren) SDL_DestroyRenderer(st.ren);
if (st.win) SDL_DestroyWindow(st.win);
SDL_Quit();
wl_display_destroy(st.display);
return 0;
}
