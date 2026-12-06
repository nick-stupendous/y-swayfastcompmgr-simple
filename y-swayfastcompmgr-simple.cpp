#define _POSIX_C_SOURCE 200809L
#include <SDL2/SDL.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <linux/input-event-codes.h>
#include <signal.h>
#include <string>
#include <vector>

extern "C" {
#include <wayland-server-core.h>
#include <wayland-server-protocol.h>
#include "xdg-shell-protocol.h"
}

/* ===== 1. Pure Gaussian Shadow Generator (from ysw-core-shadow) ===== */
struct Conv { int size; std::vector<double> data; };
static Conv g_gauss;
static constexpr int SHADOW_RADIUS = 12;
static constexpr int SHADOW_OX = -10;
static constexpr int SHADOW_OY = -8;

static void init_gaussian(double r) {
    int size = ((int)std::ceil(r * 3.0) + 1) & ~1;
    int center = size / 2;
    g_gauss.size = size;
    g_gauss.data.resize(size * size);
    double sum = 0.0;
    for (int y = 0; y < size; y++) {
        for (int x = 0; x < size; x++) {
            double dx = x - center, dy = y - center;
            double g = std::exp(-(dx * dx + dy * dy) / (2.0 * r * r));
            g_gauss.data[y * size + x] = g;
            sum += g;
        }
    }
    for (double &v : g_gauss.data) v /= sum;
}

static uint8_t sample_gaussian(double opacity, int x, int y, int w, int h) {
    int gs = g_gauss.size, c = gs / 2;
    int fx0 = std::max(0, c - x), fx1 = std::min(gs, w + c - x);
    int fy0 = std::max(0, c - y), fy1 = std::min(gs, h + c - y);
    double v = 0.0;
    for (int fy = fy0; fy < fy1; fy++)
        for (int fx = fx0; fx < fx1; fx++)
            v += g_gauss.data[fy * gs + fx];
    return (uint8_t)(std::min(1.0, v) * opacity * 255.0);
}

static SDL_Texture *build_shadow_tex(SDL_Renderer *ren, int w, int h) {
    int gs = g_gauss.size, sw = w + gs, sh = h + gs, c = gs / 2;
    std::vector<uint32_t> argb(sw * sh, 0);
    for (int y = 0; y < sh; y++) {
        for (int x = 0; x < sw; x++) {
            uint8_t a = sample_gaussian(0.55, x - c, y - c, w, h);
            argb[y * sw + x] = ((uint32_t)a << 24);
        }
    }
    SDL_Texture *t = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, sw, sh);
    if (t) {
        SDL_SetTextureBlendMode(t, SDL_BLENDMODE_BLEND);
        SDL_UpdateTexture(t, nullptr, argb.data(), sw * 4);
    }
    return t;
}

/* ===== 2. Client Window & Compositor Scene ===== */
static constexpr int TITLE_H = 26;

struct Client {
    wl_resource *surface = nullptr;
    wl_resource *buffer = nullptr;
    wl_resource *frame_cb = nullptr;
    wl_resource *pointer = nullptr;
    wl_resource *keyboard = nullptr;
    wl_resource *xdg_surface = nullptr;
    wl_resource *xdg_toplevel = nullptr;
    SDL_Texture *tex = nullptr;
    SDL_Texture *shadow = nullptr;
    std::string title = "Wayland App";
    int x = 60, y = 50, w = 0, h = 0;
    bool configured = false;
    bool decorated = true;
    bool minimized = false;
    bool maximized = false;
    Client *parent = nullptr;
    int saved_x = 60, saved_y = 50, saved_w = 800, saved_h = 520;
};

struct Compositor {
    wl_display *display = nullptr;
    wl_event_loop *loop = nullptr;
    wl_event_source *timer = nullptr;
    SDL_Window *win = nullptr;
    SDL_Renderer *ren = nullptr;
    std::vector<Client *> clients; /* back-to-front Z-order */
    Client *focused = nullptr;
    Client *dragging = nullptr;
    int drag_ox = 0, drag_oy = 0;
    wl_resource *pointer = nullptr;
    wl_resource *keyboard = nullptr;
};

static Compositor g_comp;

static Client *active_client() {
    if (!g_comp.focused && !g_comp.clients.empty()) g_comp.focused = g_comp.clients.back();
    return g_comp.focused;
}
static wl_resource *client_ptr(Client *cl) {
    if (!cl) cl = active_client();
    if (!cl || !cl->surface) return nullptr;
    if (cl->pointer) return cl->pointer;
    wl_client *wc = wl_resource_get_client(cl->surface);
    if (g_comp.pointer && wl_resource_get_client(g_comp.pointer) == wc) return g_comp.pointer;
    return nullptr;
}
static wl_resource *client_kbd(Client *cl) {
    if (!cl) cl = active_client();
    if (!cl || !cl->surface) return nullptr;
    if (cl->keyboard) return cl->keyboard;
    wl_client *wc = wl_resource_get_client(cl->surface);
    if (g_comp.keyboard && wl_resource_get_client(g_comp.keyboard) == wc) return g_comp.keyboard;
    return nullptr;
}
static void toggle_maximize(Client *c) {
    if (!c || !c->xdg_toplevel) return;
    int sw = 1920, sh = 1080; SDL_GetWindowSize(g_comp.win, &sw, &sh);
    struct wl_array st; wl_array_init(&st);
    uint32_t *a = (uint32_t *)wl_array_add(&st, sizeof(uint32_t)); if (a) *a = XDG_TOPLEVEL_STATE_ACTIVATED;
    if (!c->maximized) {
        c->saved_x = c->x; c->saved_y = c->y; c->saved_w = c->w; c->saved_h = c->h;
        c->maximized = true;
        c->x = 0; c->y = c->decorated ? TITLE_H : 0;
        uint32_t *m = (uint32_t *)wl_array_add(&st, sizeof(uint32_t)); if (m) *m = XDG_TOPLEVEL_STATE_MAXIMIZED;
        xdg_toplevel_send_configure(c->xdg_toplevel, sw, sh - (c->decorated ? TITLE_H : 0) - 36, &st);
    } else {
        c->maximized = false;
        c->x = c->saved_x; c->y = c->saved_y;
        xdg_toplevel_send_configure(c->xdg_toplevel, c->saved_w, c->saved_h, &st);
    }
    wl_array_release(&st);
    if (c->xdg_surface) xdg_surface_send_configure(c->xdg_surface, wl_display_next_serial(g_comp.display));
}
static void focus_client(Client *c) {
    if (g_comp.focused == c) return;
    g_comp.focused = c;
    if (!c) return;
    Client *root = c->parent ? c->parent : c;
    bool is_desktop = (root->title.find("Desktop") != std::string::npos);
    auto it = std::find(g_comp.clients.begin(), g_comp.clients.end(), root);
    if (it != g_comp.clients.end()) {
        g_comp.clients.erase(it);
        if (is_desktop) g_comp.clients.insert(g_comp.clients.begin(), root);
        else g_comp.clients.push_back(root);
    }
    for (size_t i = 0; i < g_comp.clients.size(); ) {
        Client *sub = g_comp.clients[i];
        if (sub->parent == root) {
            g_comp.clients.erase(g_comp.clients.begin() + i);
            auto pit = std::find(g_comp.clients.begin(), g_comp.clients.end(), root);
            g_comp.clients.insert(pit + 1, sub);
            i = std::find(g_comp.clients.begin(), g_comp.clients.end(), sub) - g_comp.clients.begin() + 1;
        } else ++i;
    }
    uint32_t ser = wl_display_next_serial(g_comp.display);
    if (client_ptr(g_comp.focused)) wl_pointer_send_enter(client_ptr(g_comp.focused), ser, c->surface, 0, 0);
    if (client_kbd(g_comp.focused)) {
        wl_array keys; wl_array_init(&keys);
        wl_keyboard_send_enter(client_kbd(g_comp.focused), ser, c->surface, &keys);
        wl_array_release(&keys);
    }
}

static void render_scene() {
    int ww = 1280, wh = 760;
    SDL_GetWindowSize(g_comp.win, &ww, &wh);

    /* Smooth KDE-style gradient backdrop */
    for (int y = 0; y < wh; y += 4) {
        uint8_t r = 24 + (y * 26) / wh, g = 34 + (y * 50) / wh, b = 56 + (y * 80) / wh;
        SDL_SetRenderDrawColor(g_comp.ren, r, g, b, 255);
        SDL_Rect band = { 0, y, ww, 4 };
        SDL_RenderFillRect(g_comp.ren, &band);
    }

    for (Client *c : g_comp.clients) {
        if (c->parent) { c->x = c->parent->x; c->y = c->parent->y; c->minimized = c->parent->minimized; }
        if (c->minimized || !c->tex || c->w <= 0 || c->h <= 0) continue;
        int top_h = c->decorated ? TITLE_H : 0;
        int total_h = c->h + top_h;

        /* 1. Gaussian drop shadow */
        if (c->shadow) {
            SDL_Rect sr = { c->x + SHADOW_OX, c->y - top_h + SHADOW_OY,
                            c->w + g_gauss.size, total_h + g_gauss.size };
            SDL_RenderCopy(g_comp.ren, c->shadow, nullptr, &sr);
        }

        /* 2. KDE Breeze window frame & titlebar */
        if (c->decorated) {
            bool act = (c == g_comp.focused);
            SDL_SetRenderDrawColor(g_comp.ren, act ? 49 : 38, act ? 54 : 42, act ? 59 : 46, 255);
            SDL_Rect bar = { c->x, c->y - TITLE_H, c->w, TITLE_H };
            SDL_RenderFillRect(g_comp.ren, &bar);

            /* Accent bottom line & close button */
            SDL_SetRenderDrawColor(g_comp.ren, act ? 61 : 80, act ? 174 : 90, act ? 233 : 100, 255);
            SDL_Rect line = { c->x, c->y - 2, c->w, 2 };
            SDL_RenderFillRect(g_comp.ren, &line);

            /* Minimize (-), Maximize (□), Close (×) buttons */
            SDL_SetRenderDrawColor(g_comp.ren, 245, 158, 11, 255);
            SDL_Rect min_btn = { c->x + c->w - 66, c->y - TITLE_H + 5, 16, 16 };
            SDL_RenderFillRect(g_comp.ren, &min_btn);
            SDL_SetRenderDrawColor(g_comp.ren, 255, 255, 255, 255);
            SDL_Rect min_glyph = { c->x + c->w - 62, c->y - TITLE_H + 12, 8, 2 };
            SDL_RenderFillRect(g_comp.ren, &min_glyph);

            SDL_SetRenderDrawColor(g_comp.ren, 16, 185, 129, 255);
            SDL_Rect max_btn = { c->x + c->w - 44, c->y - TITLE_H + 5, 16, 16 };
            SDL_RenderFillRect(g_comp.ren, &max_btn);
            SDL_SetRenderDrawColor(g_comp.ren, 255, 255, 255, 255);
            SDL_Rect max_glyph = { c->x + c->w - 40, c->y - TITLE_H + 9, 8, 8 };
            SDL_RenderDrawRect(g_comp.ren, &max_glyph);

            SDL_SetRenderDrawColor(g_comp.ren, 218, 68, 83, 255);
            SDL_Rect close_btn = { c->x + c->w - 22, c->y - TITLE_H + 5, 16, 16 };
            SDL_RenderFillRect(g_comp.ren, &close_btn);
            SDL_SetRenderDrawColor(g_comp.ren, 255, 255, 255, 255);
            SDL_RenderDrawLine(g_comp.ren, c->x + c->w - 18, c->y - TITLE_H + 9, c->x + c->w - 10, c->y - TITLE_H + 17);
            SDL_RenderDrawLine(g_comp.ren, c->x + c->w - 10, c->y - TITLE_H + 9, c->x + c->w - 18, c->y - TITLE_H + 17);
        }

        /* 3. Client surface pixels */
        SDL_Rect dst = { c->x, c->y, c->w, c->h };
        SDL_RenderCopy(g_comp.ren, c->tex, nullptr, &dst);
    }
    SDL_RenderPresent(g_comp.ren);
}
/* ===== 3. Wayland Surface, Seat & xdg-shell Handlers ===== */
static void noop_reg(wl_client *, wl_resource *, wl_resource *) {}
static void noop_int(wl_client *, wl_resource *, int32_t) {}
static void noop_rect(wl_client *, wl_resource *, int32_t, int32_t, int32_t, int32_t) {}
static void noop_void(wl_client *, wl_resource *) {}
static void noop_size(wl_client *, wl_resource *, int32_t, int32_t) {}
static void top_move(wl_client *, wl_resource *r, wl_resource *, uint32_t) { Client *c = (Client *)wl_resource_get_user_data(r); if (c) { g_comp.dragging = c; int mx=0,my=0; SDL_GetMouseState(&mx,&my); g_comp.drag_ox = mx - c->x; g_comp.drag_oy = my - c->y; } }
static void noop_resize(wl_client *, wl_resource *, wl_resource *, uint32_t, uint32_t) {}
static void noop_menu(wl_client *, wl_resource *, wl_resource *, uint32_t, int32_t, int32_t) {}
static void destroy_res(wl_client *, wl_resource *r) { wl_resource_destroy(r); }

static void surf_attach(wl_client *, wl_resource *r, wl_resource *buf, int32_t, int32_t) {
    ((Client *)wl_resource_get_user_data(r))->buffer = buf;
}
static void surf_frame(wl_client *c, wl_resource *r, uint32_t id) {
    Client *cl = (Client *)wl_resource_get_user_data(r);
    if (cl->frame_cb) wl_resource_destroy(cl->frame_cb);
    cl->frame_cb = wl_resource_create(c, &wl_callback_interface, 1, id);
}
static void surf_commit(wl_client *, wl_resource *r) {
    Client *cl = (Client *)wl_resource_get_user_data(r);
    if (cl->xdg_surface && !cl->configured) {
        if (cl->xdg_toplevel) {
            wl_array st; wl_array_init(&st);
            uint32_t *s = (uint32_t *)wl_array_add(&st, sizeof(*s));
            if (s) *s = XDG_TOPLEVEL_STATE_ACTIVATED;
            int sw = 1920, sh = 1080; SDL_GetWindowSize(g_comp.win, &sw, &sh);
            xdg_toplevel_send_configure(cl->xdg_toplevel, sw, sh, &st);
            wl_array_release(&st);
        }
        xdg_surface_send_configure(cl->xdg_surface, wl_display_next_serial(g_comp.display));
        cl->configured = true;
    }
    if (cl->buffer) {
        wl_shm_buffer *shm = wl_shm_buffer_get(cl->buffer);
        if (shm) {
            int w = wl_shm_buffer_get_width(shm), h = wl_shm_buffer_get_height(shm);
            int stride = wl_shm_buffer_get_stride(shm);
            uint32_t fmt = wl_shm_buffer_get_format(shm);
            Uint32 sfmt = (fmt == WL_SHM_FORMAT_XRGB8888) ? SDL_PIXELFORMAT_XRGB8888 : SDL_PIXELFORMAT_ARGB8888;
            if (!cl->tex || cl->w != w || cl->h != h) {
                if (cl->tex) SDL_DestroyTexture(cl->tex);
                if (cl->shadow) SDL_DestroyTexture(cl->shadow);
                cl->tex = SDL_CreateTexture(g_comp.ren, sfmt, SDL_TEXTUREACCESS_STREAMING, w, h);
                SDL_SetTextureBlendMode(cl->tex, fmt == WL_SHM_FORMAT_XRGB8888 ? SDL_BLENDMODE_NONE : SDL_BLENDMODE_BLEND);
                cl->shadow = build_shadow_tex(g_comp.ren, w, h + (cl->decorated ? TITLE_H : 0));
                cl->w = w; cl->h = h;
            }
            wl_shm_buffer_begin_access(shm);
            SDL_UpdateTexture(cl->tex, nullptr, wl_shm_buffer_get_data(shm), stride);
            wl_shm_buffer_end_access(shm);
        }
        wl_buffer_send_release(cl->buffer);
    }
    if (cl->frame_cb) {
        wl_callback_send_done(cl->frame_cb, SDL_GetTicks());
        wl_resource_destroy(cl->frame_cb);
        cl->frame_cb = nullptr;
    }
}

static const struct wl_surface_interface surf_impl = {
    destroy_res, surf_attach, noop_rect, surf_frame, noop_reg, noop_reg, surf_commit, noop_int, noop_int, noop_rect
};

static void destroy_client(wl_resource *r) {
    Client *cl = (Client *)wl_resource_get_user_data(r);
    if (!cl) return;
    auto it = std::find(g_comp.clients.begin(), g_comp.clients.end(), cl);
    if (it != g_comp.clients.end()) g_comp.clients.erase(it);
    if (g_comp.focused == cl) {
        g_comp.focused = nullptr;
        for (int i = (int)g_comp.clients.size() - 1; i >= 0; --i) {
            if (g_comp.clients[i]->buffer && g_comp.clients[i]->w > 0) { focus_client(g_comp.clients[i]); break; }
        }
    }
    if (g_comp.dragging == cl) g_comp.dragging = nullptr;
    if (cl->tex) SDL_DestroyTexture(cl->tex);
    if (cl->shadow) SDL_DestroyTexture(cl->shadow);
    delete cl;
}

#include <unistd.h>
#include "kbd_keymap.inc"
#include "wl_extra.inc"
static void comp_create_surface(wl_client *c, wl_resource *, uint32_t id) {
    Client *cl = new Client();
    int offset = (int)g_comp.clients.size() * 36;
    cl->x = 40 + offset; cl->y = 54 + offset;
    cl->surface = wl_resource_create(c, &wl_surface_interface, 4, id);
    wl_resource_set_implementation(cl->surface, &surf_impl, cl, destroy_client);
    g_comp.clients.push_back(cl);
    focus_client(cl);
}
static void comp_create_region(wl_client *c, wl_resource *, uint32_t id) { wl_resource *r = wl_resource_create(c, &wl_region_interface, 1, id); wl_resource_set_implementation(r, &reg_impl, nullptr, nullptr); }
static const struct wl_compositor_interface comp_impl = { comp_create_surface, comp_create_region };
static void bind_comp(wl_client *c, void *, uint32_t v, uint32_t id) {
    wl_resource *r = wl_resource_create(c, &wl_compositor_interface, std::min(v, 4u), id);
    wl_resource_set_implementation(r, &comp_impl, nullptr, nullptr);
}
static void top_set_title(wl_client *, wl_resource *r, const char *t) {
    Client *cl = (Client *)wl_resource_get_user_data(r);
    cl->title = t ? t : "";
    if (cl->title.find("Desktop") != std::string::npos) { cl->decorated = false; cl->x = 0; cl->y = 0; /* layer */ }
}
static void top_max(wl_client *, wl_resource *r) {
    Client *c = (Client *)wl_resource_get_user_data(r);
    if (!c || !c->xdg_toplevel) return;
    int sw = 1920, sh = 1080; SDL_GetWindowSize(g_comp.win, &sw, &sh);
    c->x = 0; c->y = c->decorated ? TITLE_H : 0;
    struct wl_array st; wl_array_init(&st);
    uint32_t *a = (uint32_t *)wl_array_add(&st, sizeof(uint32_t)); if (a) *a = XDG_TOPLEVEL_STATE_MAXIMIZED;
    uint32_t *b = (uint32_t *)wl_array_add(&st, sizeof(uint32_t)); if (b) *b = XDG_TOPLEVEL_STATE_ACTIVATED;
    xdg_toplevel_send_configure(c->xdg_toplevel, sw, sh - (c->decorated ? TITLE_H : 0) - 36, &st);
    wl_array_release(&st);
    if (c->xdg_surface) xdg_surface_send_configure(c->xdg_surface, wl_display_next_serial(g_comp.display));
}
static const struct xdg_toplevel_interface top_impl = {
    destroy_res, noop_reg, top_set_title, (void(*)(wl_client*,wl_resource*,const char*))noop_void,
    noop_menu, top_move, noop_resize, noop_size, noop_size, top_max, noop_void, noop_reg, noop_void, noop_void
};
static void xdg_get_top(wl_client *c, wl_resource *r, uint32_t id) {
    Client *cl = (Client *)wl_resource_get_user_data(r);
    cl->xdg_toplevel = wl_resource_create(c, &xdg_toplevel_interface, 1, id);
    wl_resource_set_implementation(cl->xdg_toplevel, &top_impl, cl, nullptr);
}
static void xdg_get_popup(wl_client *c, wl_resource *, uint32_t id, wl_resource *, wl_resource *) { wl_resource_create(c, &xdg_popup_interface, 1, id); }
static void xdg_ack(wl_client *, wl_resource *, uint32_t) {}
static const struct xdg_surface_interface xdg_surf_impl = { destroy_res, xdg_get_top, xdg_get_popup, noop_rect, xdg_ack };
static void xdg_get_surf(wl_client *c, wl_resource *, uint32_t id, wl_resource *sres) {
    Client *cl = (Client *)wl_resource_get_user_data(sres);
    cl->xdg_surface = wl_resource_create(c, &xdg_surface_interface, 1, id);
    wl_resource_set_implementation(cl->xdg_surface, &xdg_surf_impl, cl, nullptr);
}
static void xdg_pos(wl_client *c, wl_resource *, uint32_t id) { wl_resource_create(c, &xdg_positioner_interface, 1, id); }
static void xdg_pong(wl_client *, wl_resource *, uint32_t) {}
static const struct xdg_wm_base_interface wm_impl = { destroy_res, xdg_pos, xdg_get_surf, xdg_pong };
static void bind_wm(wl_client *c, void *, uint32_t v, uint32_t id) {
    wl_resource *r = wl_resource_create(c, &xdg_wm_base_interface, std::min(v, 1u), id);
    wl_resource_set_implementation(r, &wm_impl, nullptr, nullptr);
}

static void ptr_cursor(wl_client *, wl_resource *, uint32_t, wl_resource *, int32_t, int32_t) {}
static const struct wl_pointer_interface ptr_impl = { ptr_cursor, destroy_res };
static const struct wl_keyboard_interface kbd_impl = { destroy_res };
static void destroy_ptr_res(wl_resource *r) {
    if (g_comp.pointer == r) g_comp.pointer = nullptr;
    for (Client *cl : g_comp.clients) if (cl->pointer == r) cl->pointer = nullptr;
}
static void destroy_kbd_res(wl_resource *r) {
    if (g_comp.keyboard == r) g_comp.keyboard = nullptr;
    for (Client *cl : g_comp.clients) if (cl->keyboard == r) cl->keyboard = nullptr;
}
static void seat_ptr(wl_client *c, wl_resource *r, uint32_t id) {
    wl_resource *pr = wl_resource_create(c, &wl_pointer_interface, wl_resource_get_version(r), id);
    wl_resource_set_implementation(pr, &ptr_impl, nullptr, destroy_ptr_res);
    g_comp.pointer = pr;
    for (Client *cl : g_comp.clients) if (cl->surface && wl_resource_get_client(cl->surface) == c) cl->pointer = pr;
}
static void seat_kbd(wl_client *c, wl_resource *r, uint32_t id) {
    wl_resource *kr = wl_resource_create(c, &wl_keyboard_interface, wl_resource_get_version(r), id);
    wl_resource_set_implementation(kr, &kbd_impl, nullptr, destroy_kbd_res);
    send_default_keymap(kr);
    g_comp.keyboard = kr;
    for (Client *cl : g_comp.clients) if (cl->surface && wl_resource_get_client(cl->surface) == c) cl->keyboard = kr;
}
static void seat_touch(wl_client *c, wl_resource *, uint32_t id) { wl_resource_create(c, &wl_touch_interface, 1, id); }
static const struct wl_seat_interface seat_impl = { seat_ptr, seat_kbd, seat_touch, destroy_res };
static void bind_seat(wl_client *c, void *, uint32_t v, uint32_t id) {
    uint32_t ver = std::min(v, 5u);
    wl_resource *r = wl_resource_create(c, &wl_seat_interface, ver, id);
    wl_resource_set_implementation(r, &seat_impl, nullptr, nullptr);
    wl_seat_send_capabilities(r, WL_SEAT_CAPABILITY_POINTER | WL_SEAT_CAPABILITY_KEYBOARD);
    if (ver >= 2) wl_seat_send_name(r, "seat0");
}
#include "layer_shell.inc"
#include "xdg_deco.inc"
static uint32_t sdl_scancode_to_evdev(SDL_Scancode sc) {
    static const uint32_t letters[26] = {30,48,46,32,18,33,34,35,23,36,37,38,50,49,24,25,16,19,31,20,22,47,17,45,21,44};
    if (sc >= SDL_SCANCODE_A && sc <= SDL_SCANCODE_Z) return letters[sc - SDL_SCANCODE_A];
    if (sc >= SDL_SCANCODE_1 && sc <= SDL_SCANCODE_9) return 2 + (sc - SDL_SCANCODE_1);
    if (sc == SDL_SCANCODE_0) return 11;
    switch (sc) {
        case SDL_SCANCODE_RETURN: return 28; case SDL_SCANCODE_ESCAPE: return 1;
        case SDL_SCANCODE_BACKSPACE: return 14; case SDL_SCANCODE_TAB: return 15;
        case SDL_SCANCODE_SPACE: return 57; case SDL_SCANCODE_MINUS: return 12;
        case SDL_SCANCODE_EQUALS: return 13; case SDL_SCANCODE_LEFTBRACKET: return 26;
        case SDL_SCANCODE_RIGHTBRACKET: return 27; case SDL_SCANCODE_BACKSLASH: return 43;
        case SDL_SCANCODE_SEMICOLON: return 39; case SDL_SCANCODE_APOSTROPHE: return 40;
        case SDL_SCANCODE_GRAVE: return 41; case SDL_SCANCODE_COMMA: return 51;
        case SDL_SCANCODE_PERIOD: return 52; case SDL_SCANCODE_SLASH: return 53;
        case SDL_SCANCODE_LSHIFT: return 42; case SDL_SCANCODE_RSHIFT: return 54;
        case SDL_SCANCODE_LCTRL: return 29; case SDL_SCANCODE_RCTRL: return 97;
        case SDL_SCANCODE_LALT: return 56; case SDL_SCANCODE_RALT: return 100;
        case SDL_SCANCODE_UP: return 103; case SDL_SCANCODE_DOWN: return 108;
        case SDL_SCANCODE_LEFT: return 105; case SDL_SCANCODE_RIGHT: return 106;
        default: return 0;
    }
}
static int on_tick(void *) {
    SDL_Event ev;
    while (SDL_PollEvent(&ev)) {
        if (ev.type == SDL_QUIT) { wl_display_terminate(g_comp.display); return 0; }
        uint32_t t = SDL_GetTicks();
        if (ev.type == SDL_MOUSEMOTION) {
            if (g_comp.dragging) {
                g_comp.dragging->x = ev.motion.x - g_comp.drag_ox;
                g_comp.dragging->y = ev.motion.y - g_comp.drag_oy;
            } else if (active_client() && client_ptr(g_comp.focused)) {
                wl_pointer_send_motion(client_ptr(g_comp.focused), t,
                    wl_fixed_from_int(ev.motion.x - g_comp.focused->x),
                    wl_fixed_from_int(ev.motion.y - g_comp.focused->y));
            }
        } else if (ev.type == SDL_MOUSEBUTTONDOWN) {
            uint32_t wbtn = (ev.button.button == SDL_BUTTON_RIGHT) ? BTN_RIGHT : (ev.button.button == SDL_BUTTON_MIDDLE) ? BTN_MIDDLE : BTN_LEFT;
            int mx = ev.button.x, my = ev.button.y;
            for (int i = (int)g_comp.clients.size() - 1; i >= 0; i--) {
                Client *c = g_comp.clients[i];
                if (c->minimized || !c->buffer || c->w <= 0 || c->h <= 0) continue;
                if (c->parent) { c->x = c->parent->x; c->y = c->parent->y; }
                int top = c->decorated ? (c->y - TITLE_H) : c->y;
                if (mx >= c->x && mx < c->x + c->w && my >= top && my < c->y + c->h) {
                    focus_client(c);
                    if (c->decorated && my < c->y && wbtn == BTN_LEFT) {
                        if (mx >= c->x + c->w - 22 && c->xdg_toplevel) {
                            xdg_toplevel_send_close(c->xdg_toplevel);
                        } else if (mx >= c->x + c->w - 44) {
                            toggle_maximize(c);
                        } else if (mx >= c->x + c->w - 66) {
                            c->minimized = true;
                            g_comp.focused = nullptr;
                        } else {
                            g_comp.dragging = c;
                            g_comp.drag_ox = mx - c->x;
                            g_comp.drag_oy = my - c->y;
                        }
                    } else if (client_ptr(c)) {
                        wl_resource *pr = client_ptr(c);
                        uint32_t ser = wl_display_next_serial(g_comp.display);
                        wl_pointer_send_enter(pr, ser, c->surface, wl_fixed_from_int(mx - c->x), wl_fixed_from_int(my - c->y));
                        wl_pointer_send_motion(pr, t, wl_fixed_from_int(mx - c->x), wl_fixed_from_int(my - c->y));
                        fprintf(stderr, "[CLICK] title=%s sub=%d local=(%d,%d)\n", c->title.c_str(), c->parent!=nullptr, mx-c->x, my-c->y);
                        wl_pointer_send_button(pr, ser, t, wbtn, WL_POINTER_BUTTON_STATE_PRESSED);
                        if (wl_resource_get_version(pr) >= 5) wl_pointer_send_frame(pr);
                    }
                    break;
                }
            }
        } else if (ev.type == SDL_MOUSEBUTTONUP) {
            uint32_t wbtn = (ev.button.button == SDL_BUTTON_RIGHT) ? BTN_RIGHT : (ev.button.button == SDL_BUTTON_MIDDLE) ? BTN_MIDDLE : BTN_LEFT;
            if (wbtn == BTN_LEFT) g_comp.dragging = nullptr;
            if (active_client() && client_ptr(g_comp.focused)) {
                wl_resource *pr = client_ptr(g_comp.focused);
                wl_pointer_send_button(pr, wl_display_next_serial(g_comp.display), t, wbtn, WL_POINTER_BUTTON_STATE_RELEASED);
                if (wl_resource_get_version(pr) >= 5) wl_pointer_send_frame(pr);
            }
        } else if (ev.type == SDL_MOUSEWHEEL && active_client() && client_ptr(g_comp.focused)) {
            wl_pointer_send_axis(client_ptr(g_comp.focused), t, WL_POINTER_AXIS_VERTICAL_SCROLL, wl_fixed_from_double(-ev.wheel.y * 15.0));
        } else if (ev.type == SDL_KEYDOWN || ev.type == SDL_KEYUP) {
            uint32_t state = (ev.type == SDL_KEYDOWN) ? WL_KEYBOARD_KEY_STATE_PRESSED : WL_KEYBOARD_KEY_STATE_RELEASED;
            if (ev.type == SDL_KEYDOWN && (SDL_GetModState() & KMOD_ALT) && ev.key.keysym.scancode == SDL_SCANCODE_TAB) {
                for (Client *c : g_comp.clients) {
                    if (c->decorated && c->buffer) { c->minimized = false; focus_client(c); break; }
                }
                continue;
            }
            uint32_t code = sdl_scancode_to_evdev(ev.key.keysym.scancode);
            Client *fc = active_client();
            wl_resource *kr = client_kbd(fc);
            if (fc && kr && code) {
                uint32_t serial = wl_display_next_serial(g_comp.display);
                wl_array empty; wl_array_init(&empty);
                wl_keyboard_send_enter(kr, serial, fc->surface, &empty);
                wl_array_release(&empty);
                uint32_t mods = 0;
                SDL_Keymod km = SDL_GetModState();
                if (km & KMOD_SHIFT) mods |= 1;
                if (km & KMOD_CTRL)  mods |= 4;
                if (km & KMOD_ALT)   mods |= 8;
                wl_keyboard_send_modifiers(kr, serial, mods, 0, 0, 0);
                wl_keyboard_send_key(kr, serial, t, code, state);
            }
        }
    }
    render_scene();
    wl_display_flush_clients(g_comp.display);
    wl_event_source_timer_update(g_comp.timer, 16);
    return 0;
}

int main() {
    init_gaussian(SHADOW_RADIUS);
    if (SDL_Init(SDL_INIT_VIDEO) != 0) return 1;
    g_comp.win = SDL_CreateWindow("Y-SWAY Wayland Compositor (Pure C++)", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                                  0, 0, SDL_WINDOW_FULLSCREEN_DESKTOP | SDL_WINDOW_SHOWN);
    SDL_RaiseWindow(g_comp.win);
    g_comp.ren = SDL_CreateRenderer(g_comp.win, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
    if (!g_comp.ren) g_comp.ren = SDL_CreateRenderer(g_comp.win, -1, SDL_RENDERER_SOFTWARE);

    g_comp.display = wl_display_create();
    g_comp.loop = wl_display_get_event_loop(g_comp.display);
    g_comp.timer = wl_event_loop_add_timer(g_comp.loop, on_tick, nullptr);
    wl_event_source_timer_update(g_comp.timer, 16);

    wl_display_init_shm(g_comp.display);
    wl_global_create(g_comp.display, &wl_compositor_interface, 4, nullptr, bind_comp);
    wl_global_create(g_comp.display, &xdg_wm_base_interface, 1, nullptr, bind_wm);
    wl_global_create(g_comp.display, &wl_seat_interface, 5, nullptr, bind_seat);
    wl_global_create(g_comp.display, &wl_output_interface, 3, nullptr, bind_output);
    wl_global_create(g_comp.display, &wl_subcompositor_interface, 1, nullptr, bind_subcomp);
    wl_global_create(g_comp.display, &wl_data_device_manager_interface, 3, nullptr, bind_ddm);
    wl_global_create(g_comp.display, &zwlr_layer_shell_v1_interface, 4, nullptr, bind_lshell);
    wl_global_create(g_comp.display, &zxdg_decoration_manager_v1_interface, 1, nullptr, bind_deco);

    const char *sock = wl_display_add_socket_auto(g_comp.display);
    printf("Y-SWAY Wayland Compositor listening on WAYLAND_DISPLAY=%s\n", sock);
    fflush(stdout);
    wl_display_run(g_comp.display);
    return 0;
}
