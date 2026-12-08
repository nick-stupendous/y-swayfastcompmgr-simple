#include <SDL2/SDL.h>
#include <wayland-server-core.h>
#include <wayland-server-protocol.h>
#include <xkbcommon/xkbcommon.h>
#include <linux/input-event-codes.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <signal.h>
#include <fcntl.h>
#include <unistd.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cmath>
#include <string>
#include <vector>
#include <algorithm>
#include <unordered_map>
#include <ctime>
#include <dirent.h>
#include <fstream>
extern "C" {
#include "microui.h"
}
extern "C" {
enum { ATLAS_WHITE = MU_ICON_MAX, ATLAS_FONT };
enum { ATLAS_WIDTH = 128, ATLAS_HEIGHT = 128 };
extern const unsigned char atlas_texture[ATLAS_WIDTH * ATLAS_HEIGHT];
extern const mu_Rect atlas[];
}

extern "C" {
#define namespace ns_
#include "xdg-shell-protocol.h"
#include "wlr-layer-shell-protocol.h"
#include "xdg-decoration-protocol.h"
#undef namespace
}

static constexpr int DESKBAR_W = 0;
static constexpr int PANEL_H   = 38;
static constexpr int TITLE_H   = 26;

struct Client {
    wl_resource *surface = nullptr;
    wl_resource *xdg_surface = nullptr;
    wl_resource *xdg_toplevel = nullptr;
    wl_resource *xdg_popup = nullptr;
    wl_resource *layer_surface = nullptr;
    wl_resource *buffer = nullptr;
    wl_resource *frame_cb = nullptr;
    Client *parent = nullptr;
    SDL_Texture *tex = nullptr;
    int x = 96, y = 48, w = 0, h = 0;
    int rel_x = 0, rel_y = 0;
    int saved_x = 96, saved_y = 48, saved_w = 960, saved_h = 640;
    bool configured = false;
    bool decorated = false;
    bool ssd_negotiated = false;
    bool maximized = false;
    bool minimized = false;
    std::string title;
};

struct Compositor {
    wl_display *display = nullptr;
    wl_event_loop *loop = nullptr;
    wl_event_source *timer = nullptr;
    SDL_Window *win = nullptr;
    SDL_Renderer *ren = nullptr;
    std::vector<Client *> clients;
    Client *focused = nullptr;
    Client *hover = nullptr;
    Client *dragging = nullptr;
    Client *resizing = nullptr;
    int drag_ox = 0, drag_oy = 0;
    int resize_start_w = 0, resize_start_h = 0, resize_mx = 0, resize_my = 0;
    bool mod_drag = false;
    int cascade_idx = 0;
};

static Compositor g_comp;
static std::unordered_map<wl_client *, wl_resource *> g_ptrs;
static std::unordered_map<wl_client *, wl_resource *> g_kbds;

static wl_resource *get_ptr(Client *c) {
    if (!c || !c->surface) return nullptr;
    auto it = g_ptrs.find(wl_resource_get_client(c->surface));
    return (it != g_ptrs.end()) ? it->second : nullptr;
}
static wl_resource *get_kbd(Client *c) {
    if (!c || !c->surface) return nullptr;
    auto it = g_kbds.find(wl_resource_get_client(c->surface));
    return (it != g_kbds.end()) ? it->second : nullptr;
}

static void launch_app(const char *cmd) {
    char bg[1024];
    if (strstr(cmd, "brave")) {
        snprintf(bg, sizeof(bg),
            "env -u DISPLAY LD_LIBRARY_PATH=/home/nick/spulsenadio brave-browser-stable --no-sandbox --ozone-platform=wayland "
            "--disable-gpu --disable-gpu-sandbox --disable-features=AudioServiceOutOfProcess,GlobalShortcutsPortal "
            "--class=BraveYSW --user-data-dir=/tmp/brave-ysw-$$ --no-first-run >/tmp/ysw-app.log 2>&1 &");
    } else if (strstr(cmd, "firefox")) {
        snprintf(bg, sizeof(bg),
            "mkdir -p /tmp/ff-ysw-$$ && env -u DISPLAY LD_LIBRARY_PATH=/home/nick/spulsenadio MOZ_ENABLE_WAYLAND=1 %s "
            "--no-remote --profile /tmp/ff-ysw-$$ >/tmp/ysw-app.log 2>&1 &", cmd);
    } else {
        snprintf(bg, sizeof(bg),
            "env -u DISPLAY LD_LIBRARY_PATH=/home/nick/spulsenadio GDK_BACKEND=wayland QT_QPA_PLATFORM=wayland "
            "SDL_VIDEODRIVER=wayland WINIT_UNIX_BACKEND=wayland %s >/tmp/ysw-app.log 2>&1 &", cmd);
    }
    if (system(bg) < 0) {}
}

static void send_kbd_enter(Client *c) {
    wl_resource *kr = get_kbd(c);
    if (!c || !c->surface || !kr) return;
    wl_array keys; wl_array_init(&keys);
    wl_keyboard_send_enter(kr, wl_display_next_serial(g_comp.display), c->surface, &keys);
    wl_array_release(&keys);
}

static void focus_client(Client *c) {
    if (g_comp.focused == c) {
        if (c) send_kbd_enter(c);
        return;
    }
    if (g_comp.focused && g_comp.focused->surface) {
        wl_resource *old_kr = get_kbd(g_comp.focused);
        if (old_kr) wl_keyboard_send_leave(old_kr, wl_display_next_serial(g_comp.display), g_comp.focused->surface);
    }
    g_comp.focused = c;
    if (!c) return;
    Client *root = c->parent ? c->parent : c;
    bool is_desk = (root->title.find("Desktop") != std::string::npos);
    auto it = std::find(g_comp.clients.begin(), g_comp.clients.end(), root);
    if (it != g_comp.clients.end()) {
        g_comp.clients.erase(it);
        if (is_desk) g_comp.clients.insert(g_comp.clients.begin(), root);
        else g_comp.clients.push_back(root);
    }
    send_kbd_enter(c);
}

static void toggle_maximize(Client *c) {
    if (!c || !c->xdg_toplevel) return;
    int sw = 1920, sh = 1080;
    SDL_GetWindowSize(g_comp.win, &sw, &sh);
    struct wl_array st; wl_array_init(&st);
    uint32_t *act = (uint32_t *)wl_array_add(&st, sizeof(uint32_t));
    if (act) *act = XDG_TOPLEVEL_STATE_ACTIVATED;
    if (!c->maximized) {
        c->saved_x = c->x; c->saved_y = c->y; c->saved_w = c->w; c->saved_h = c->h;
        c->x = DESKBAR_W;
        c->y = c->decorated ? TITLE_H : 0;
        uint32_t *mx = (uint32_t *)wl_array_add(&st, sizeof(uint32_t));
        if (mx) *mx = XDG_TOPLEVEL_STATE_MAXIMIZED;
        xdg_toplevel_send_configure(c->xdg_toplevel, sw - DESKBAR_W, sh - c->y, &st);
        c->maximized = true;
    } else {
        c->x = c->saved_x; c->y = c->saved_y;
        xdg_toplevel_send_configure(c->xdg_toplevel, c->saved_w > 100 ? c->saved_w : 960, c->saved_h > 100 ? c->saved_h : 640, &st);
        c->maximized = false;
    }
    wl_array_release(&st);
    if (c->xdg_surface) xdg_surface_send_configure(c->xdg_surface, wl_display_next_serial(g_comp.display));
}
static uint32_t sdl_to_evdev(SDL_Scancode sc) {
    static uint32_t map[SDL_NUM_SCANCODES];
    static bool init = false;
    if (!init) {
        init = true;
        map[SDL_SCANCODE_ESCAPE]=KEY_ESC; map[SDL_SCANCODE_1]=KEY_1; map[SDL_SCANCODE_2]=KEY_2; map[SDL_SCANCODE_3]=KEY_3;
        map[SDL_SCANCODE_4]=KEY_4; map[SDL_SCANCODE_5]=KEY_5; map[SDL_SCANCODE_6]=KEY_6; map[SDL_SCANCODE_7]=KEY_7;
        map[SDL_SCANCODE_8]=KEY_8; map[SDL_SCANCODE_9]=KEY_9; map[SDL_SCANCODE_0]=KEY_0; map[SDL_SCANCODE_MINUS]=KEY_MINUS;
        map[SDL_SCANCODE_EQUALS]=KEY_EQUAL; map[SDL_SCANCODE_BACKSPACE]=KEY_BACKSPACE; map[SDL_SCANCODE_TAB]=KEY_TAB;
        map[SDL_SCANCODE_Q]=KEY_Q; map[SDL_SCANCODE_W]=KEY_W; map[SDL_SCANCODE_E]=KEY_E; map[SDL_SCANCODE_R]=KEY_R;
        map[SDL_SCANCODE_T]=KEY_T; map[SDL_SCANCODE_Y]=KEY_Y; map[SDL_SCANCODE_U]=KEY_U; map[SDL_SCANCODE_I]=KEY_I;
        map[SDL_SCANCODE_O]=KEY_O; map[SDL_SCANCODE_P]=KEY_P; map[SDL_SCANCODE_LEFTBRACKET]=KEY_LEFTBRACE;
        map[SDL_SCANCODE_RIGHTBRACKET]=KEY_RIGHTBRACE; map[SDL_SCANCODE_RETURN]=KEY_ENTER; map[SDL_SCANCODE_LCTRL]=KEY_LEFTCTRL;
        map[SDL_SCANCODE_A]=KEY_A; map[SDL_SCANCODE_S]=KEY_S; map[SDL_SCANCODE_D]=KEY_D; map[SDL_SCANCODE_F]=KEY_F;
        map[SDL_SCANCODE_G]=KEY_G; map[SDL_SCANCODE_H]=KEY_H; map[SDL_SCANCODE_J]=KEY_J; map[SDL_SCANCODE_K]=KEY_K;
        map[SDL_SCANCODE_L]=KEY_L; map[SDL_SCANCODE_SEMICOLON]=KEY_SEMICOLON; map[SDL_SCANCODE_APOSTROPHE]=KEY_APOSTROPHE;
        map[SDL_SCANCODE_GRAVE]=KEY_GRAVE; map[SDL_SCANCODE_LSHIFT]=KEY_LEFTSHIFT; map[SDL_SCANCODE_BACKSLASH]=KEY_BACKSLASH;
        map[SDL_SCANCODE_Z]=KEY_Z; map[SDL_SCANCODE_X]=KEY_X; map[SDL_SCANCODE_C]=KEY_C; map[SDL_SCANCODE_V]=KEY_V;
        map[SDL_SCANCODE_B]=KEY_B; map[SDL_SCANCODE_N]=KEY_N; map[SDL_SCANCODE_M]=KEY_M; map[SDL_SCANCODE_COMMA]=KEY_COMMA;
        map[SDL_SCANCODE_PERIOD]=KEY_DOT; map[SDL_SCANCODE_SLASH]=KEY_SLASH; map[SDL_SCANCODE_RSHIFT]=KEY_RIGHTSHIFT;
        map[SDL_SCANCODE_LALT]=KEY_LEFTALT; map[SDL_SCANCODE_SPACE]=KEY_SPACE; map[SDL_SCANCODE_CAPSLOCK]=KEY_CAPSLOCK;
        map[SDL_SCANCODE_F1]=KEY_F1; map[SDL_SCANCODE_F2]=KEY_F2; map[SDL_SCANCODE_F3]=KEY_F3; map[SDL_SCANCODE_F4]=KEY_F4;
        map[SDL_SCANCODE_F5]=KEY_F5; map[SDL_SCANCODE_F6]=KEY_F6; map[SDL_SCANCODE_F7]=KEY_F7; map[SDL_SCANCODE_F8]=KEY_F8;
        map[SDL_SCANCODE_F9]=KEY_F9; map[SDL_SCANCODE_F10]=KEY_F10; map[SDL_SCANCODE_F11]=KEY_F11; map[SDL_SCANCODE_F12]=KEY_F12;
        map[SDL_SCANCODE_RCTRL]=KEY_RIGHTCTRL; map[SDL_SCANCODE_RALT]=KEY_RIGHTALT; map[SDL_SCANCODE_HOME]=KEY_HOME;
        map[SDL_SCANCODE_UP]=KEY_UP; map[SDL_SCANCODE_PAGEUP]=KEY_PAGEUP; map[SDL_SCANCODE_LEFT]=KEY_LEFT;
        map[SDL_SCANCODE_RIGHT]=KEY_RIGHT; map[SDL_SCANCODE_END]=KEY_END; map[SDL_SCANCODE_DOWN]=KEY_DOWN;
        map[SDL_SCANCODE_PAGEDOWN]=KEY_PAGEDOWN; map[SDL_SCANCODE_INSERT]=KEY_INSERT; map[SDL_SCANCODE_DELETE]=KEY_DELETE;
        map[SDL_SCANCODE_LGUI]=KEY_LEFTMETA; map[SDL_SCANCODE_RGUI]=KEY_RIGHTMETA;
    }
    return (sc >= 0 && sc < SDL_NUM_SCANCODES) ? map[sc] : 0;
}

static void send_keymap(wl_resource *kr) {
    struct xkb_context *ctx = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
    struct xkb_keymap *km = xkb_keymap_new_from_names(ctx, nullptr, XKB_KEYMAP_COMPILE_NO_FLAGS);
    char *str = xkb_keymap_get_as_string(km, XKB_KEYMAP_FORMAT_TEXT_V1);
    size_t len = strlen(str) + 1;
    int fd = memfd_create("ysw-keymap", MFD_CLOEXEC);
    if (fd >= 0 && ftruncate(fd, len) == 0) {
        void *p = mmap(nullptr, len, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
        if (p != MAP_FAILED) { memcpy(p, str, len); munmap(p, len); }
        wl_keyboard_send_keymap(kr, WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1, fd, len);
        close(fd);
    }
    free(str); xkb_keymap_unref(km); xkb_context_unref(ctx);
}

static void noop_void(wl_client *, wl_resource *) {}
static void noop_reg(wl_client *, wl_resource *, wl_resource *) {}
static void noop_int(wl_client *, wl_resource *, int32_t) {}
static void noop_rect(wl_client *, wl_resource *, int32_t, int32_t, int32_t, int32_t) {}
static void noop_size(wl_client *, wl_resource *, int32_t, int32_t) {}
static void noop_menu(wl_client *, wl_resource *, wl_resource *, uint32_t, int32_t, int32_t) {}
static void destroy_res(wl_client *, wl_resource *r) { wl_resource_destroy(r); }

static void destroy_client(wl_resource *r) {
    Client *cl = (Client *)wl_resource_get_user_data(r);
    if (!cl) return;
    wl_resource_set_user_data(r, nullptr);
    if (cl->xdg_toplevel) wl_resource_set_user_data(cl->xdg_toplevel, nullptr);
    if (cl->xdg_surface) wl_resource_set_user_data(cl->xdg_surface, nullptr);
    if (cl->xdg_popup) wl_resource_set_user_data(cl->xdg_popup, nullptr);
    if (cl->layer_surface) wl_resource_set_user_data(cl->layer_surface, nullptr);
    for (Client *other : g_comp.clients) if (other->parent == cl) other->parent = nullptr;
    auto it = std::find(g_comp.clients.begin(), g_comp.clients.end(), cl);
    if (it != g_comp.clients.end()) g_comp.clients.erase(it);
    if (g_comp.hover == cl) g_comp.hover = nullptr;
    if (g_comp.dragging == cl) g_comp.dragging = nullptr;
    if (g_comp.resizing == cl) g_comp.resizing = nullptr;
    if (g_comp.focused == cl) {
        g_comp.focused = nullptr;
        for (int i = (int)g_comp.clients.size() - 1; i >= 0; --i) {
            if (g_comp.clients[i]->tex && g_comp.clients[i]->w > 0) {
                focus_client(g_comp.clients[i]);
                break;
            }
        }
    }
    if (cl->tex) SDL_DestroyTexture(cl->tex);
    delete cl;
}

static void surf_attach(wl_client *, wl_resource *r, wl_resource *buf, int32_t, int32_t) {
    Client *cl = (Client *)wl_resource_get_user_data(r);
    if (cl) { cl->buffer = buf; }
}
static void surf_frame(wl_client *c, wl_resource *r, uint32_t id) {
    Client *cl = (Client *)wl_resource_get_user_data(r);
    if (!cl) return;
    if (cl->frame_cb) wl_resource_destroy(cl->frame_cb);
    cl->frame_cb = wl_resource_create(c, &wl_callback_interface, 1, id);
    wl_resource_set_implementation(cl->frame_cb, nullptr, &cl->frame_cb, [](wl_resource *r){ auto **pp = (wl_resource**)wl_resource_get_user_data(r); if (pp) *pp = nullptr; });
}
static void surf_commit(wl_client *, wl_resource *r) {
    Client *cl = (Client *)wl_resource_get_user_data(r);
    if (!cl) return;
    if (cl->xdg_surface && !cl->configured) {
        if (cl->xdg_toplevel) {
            struct wl_array st; wl_array_init(&st);
            uint32_t *a = (uint32_t *)wl_array_add(&st, sizeof(uint32_t));
            if (a) *a = XDG_TOPLEVEL_STATE_ACTIVATED;
            if (cl->title.find("Desktop") != std::string::npos) {
                int sw = 1920, sh = 1080; SDL_GetWindowSize(g_comp.win, &sw, &sh);
                cl->x = 0; cl->y = 0; cl->decorated = false;
                xdg_toplevel_send_configure(cl->xdg_toplevel, sw, sh, &st);
            } else {
                int off = (g_comp.cascade_idx++ % 6) * 28;
                cl->x = DESKBAR_W + 28 + off;
                cl->y = TITLE_H + 34 + off;
                xdg_toplevel_send_configure(cl->xdg_toplevel, 960, 640, &st);
            }
            wl_array_release(&st);
            focus_client(cl);
        } else if (cl->xdg_popup) {
            xdg_popup_send_configure(cl->xdg_popup, cl->rel_x, cl->rel_y, cl->w > 0 ? cl->w : 240, cl->h > 0 ? cl->h : 200);
        }
        xdg_surface_send_configure(cl->xdg_surface, wl_display_next_serial(g_comp.display));
        cl->configured = true;
    }
    if (cl->buffer) {
        struct wl_shm_buffer *shm = wl_shm_buffer_get(cl->buffer);
        if (shm) {
            int bw = wl_shm_buffer_get_width(shm);
            int bh = wl_shm_buffer_get_height(shm);
            int stride = wl_shm_buffer_get_stride(shm);
            uint32_t fmt = wl_shm_buffer_get_format(shm);
            if (bw > 0 && bh > 0) {
                if (!cl->tex || cl->w != bw || cl->h != bh) {
                    if (cl->tex) SDL_DestroyTexture(cl->tex);
                    cl->tex = SDL_CreateTexture(g_comp.ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, bw, bh);
                    bool opaque_win = (cl->title.find("havoc") != std::string::npos || cl->title.find("jafff") != std::string::npos || cl->title == "st-wl");
                    SDL_SetTextureBlendMode(cl->tex, (!opaque_win && fmt == WL_SHM_FORMAT_ARGB8888) ? SDL_BLENDMODE_BLEND : SDL_BLENDMODE_NONE);
                    cl->w = bw; cl->h = bh;
                }
                wl_shm_buffer_begin_access(shm);
                SDL_UpdateTexture(cl->tex, nullptr, wl_shm_buffer_get_data(shm), stride);
                wl_shm_buffer_end_access(shm);
            }
        }
        wl_buffer_send_release(cl->buffer);
        cl->buffer = nullptr;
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
static void comp_create_surf(wl_client *c, wl_resource *, uint32_t id) {
    Client *cl = new Client();
    cl->surface = wl_resource_create(c, &wl_surface_interface, 4, id);
    wl_resource_set_implementation(cl->surface, &surf_impl, cl, destroy_client);
    g_comp.clients.push_back(cl);
}
static void comp_create_reg(wl_client *c, wl_resource *, uint32_t id) {
    wl_resource *r = wl_resource_create(c, &wl_region_interface, 1, id);
    wl_resource_set_implementation(r, (const void *const[]){ (void*)destroy_res, (void*)noop_rect, (void*)noop_rect }, nullptr, nullptr);
}
static const struct wl_compositor_interface comp_impl = { comp_create_surf, comp_create_reg };
static void bind_comp(wl_client *c, void *, uint32_t v, uint32_t id) {
    wl_resource *r = wl_resource_create(c, &wl_compositor_interface, std::min(v, 6u), id);
    wl_resource_set_implementation(r, &comp_impl, nullptr, nullptr);
}
static void top_set_title(wl_client *, wl_resource *r, const char *t) {
    Client *cl = (Client *)wl_resource_get_user_data(r);
    if (!cl) return;
    cl->title = t ? t : "";
    if (!cl->ssd_negotiated && (cl->title == "st-wl" || cl->title.find("SameBoy") != std::string::npos)) {
        cl->decorated = true;
        if (cl->y < TITLE_H + 8) cl->y = TITLE_H + 16;
    }
}
static void top_move(wl_client *, wl_resource *r, wl_resource *, uint32_t) {
    Client *cl = (Client *)wl_resource_get_user_data(r);
    if (!cl) return;
    int mx = 0, my = 0; SDL_GetMouseState(&mx, &my);
    g_comp.dragging = cl;
    g_comp.drag_ox = mx - cl->x;
    g_comp.drag_oy = my - cl->y;
}
static void top_resize(wl_client *, wl_resource *r, wl_resource *, uint32_t, uint32_t) {
    Client *cl = (Client *)wl_resource_get_user_data(r);
    if (!cl) return;
    int mx = 0, my = 0; SDL_GetMouseState(&mx, &my);
    g_comp.resizing = cl;
    g_comp.resize_start_w = cl->w; g_comp.resize_start_h = cl->h;
    g_comp.resize_mx = mx; g_comp.resize_my = my;
}
static void top_max(wl_client *, wl_resource *r) {
    Client *cl = (Client *)wl_resource_get_user_data(r);
    if (cl && !cl->maximized) toggle_maximize(cl);
}
static void top_unmax(wl_client *, wl_resource *r) {
    Client *cl = (Client *)wl_resource_get_user_data(r);
    if (cl && cl->maximized) toggle_maximize(cl);
}
static const struct xdg_toplevel_interface top_impl = {
    destroy_res, noop_reg, top_set_title, (void(*)(wl_client*,wl_resource*,const char*))noop_void,
    noop_menu, top_move, top_resize, noop_size, noop_size, top_max, top_unmax, noop_reg, noop_void, noop_void
};
static void xdg_get_top(wl_client *c, wl_resource *r, uint32_t id) {
    Client *cl = (Client *)wl_resource_get_user_data(r);
    if (!cl) return;
    cl->xdg_toplevel = wl_resource_create(c, &xdg_toplevel_interface, 1, id);
    wl_resource_set_implementation(cl->xdg_toplevel, &top_impl, cl, nullptr);
}
static const struct xdg_popup_interface popup_impl = { destroy_res, (void(*)(wl_client*,wl_resource*,wl_resource*,uint32_t))noop_void, nullptr };
static void xdg_get_popup(wl_client *c, wl_resource *r, uint32_t id, wl_resource *parent_xdg, wl_resource *) {
    Client *cl = (Client *)wl_resource_get_user_data(r);
    Client *pcl = parent_xdg ? (Client *)wl_resource_get_user_data(parent_xdg) : nullptr;
    if (!cl) return;
    cl->parent = pcl;
    cl->rel_x = 12; cl->rel_y = 28;
    cl->xdg_popup = wl_resource_create(c, &xdg_popup_interface, 1, id);
    wl_resource_set_implementation(cl->xdg_popup, &popup_impl, cl, nullptr);
}
static void xdg_ack(wl_client *, wl_resource *, uint32_t) {}
static const struct xdg_surface_interface xsurf_impl = { destroy_res, xdg_get_top, xdg_get_popup, noop_rect, xdg_ack };
static void wm_get_surf(wl_client *c, wl_resource *, uint32_t id, wl_resource *sres) {
    Client *cl = (Client *)wl_resource_get_user_data(sres);
    if (!cl) return;
    cl->xdg_surface = wl_resource_create(c, &xdg_surface_interface, 1, id);
    wl_resource_set_implementation(cl->xdg_surface, &xsurf_impl, cl, nullptr);
}
static void wm_pong(wl_client *, wl_resource *, uint32_t) {}
static const struct xdg_wm_base_interface wm_impl = { destroy_res, (void(*)(wl_client*,wl_resource*,uint32_t))noop_void, wm_get_surf, wm_pong };
static void bind_wm(wl_client *c, void *, uint32_t v, uint32_t id) {
    wl_resource *r = wl_resource_create(c, &xdg_wm_base_interface, std::min(v, 2u), id);
    wl_resource_set_implementation(r, &wm_impl, nullptr, nullptr);
}

static void lsurf_set_size(wl_client *, wl_resource *r, uint32_t w, uint32_t h) {
    Client *cl = (Client *)wl_resource_get_user_data(r);
    if (!cl) return;
    int sw = 1920, sh = 1080; SDL_GetWindowSize(g_comp.win, &sw, &sh);
    uint32_t cw = (w > 0 && w <= (uint32_t)(sw - DESKBAR_W)) ? w : (uint32_t)(sw - DESKBAR_W);
    uint32_t ch = (h > 0 && h <= (uint32_t)sh) ? h : 420;
    cl->x = DESKBAR_W; cl->y = 0;
    zwlr_layer_surface_v1_send_configure(r, wl_display_next_serial(g_comp.display), cw, ch);
    focus_client(cl);
}
static void lsurf_ack(wl_client *, wl_resource *r, uint32_t) {
    Client *cl = (Client *)wl_resource_get_user_data(r);
    if (cl) { cl->configured = true; focus_client(cl); }
}
static const struct zwlr_layer_surface_v1_interface lsurf_impl = {
    lsurf_set_size, (void(*)(wl_client*,wl_resource*,uint32_t))noop_void, noop_int, noop_rect,
    (void(*)(wl_client*,wl_resource*,uint32_t))noop_void, noop_reg, lsurf_ack, destroy_res
};
static void lshell_get_surf(wl_client *c, wl_resource *, uint32_t id, wl_resource *sres, wl_resource *, uint32_t, const char *) {
    Client *cl = (Client *)wl_resource_get_user_data(sres);
    if (!cl) return;
    int sw = 1920, sh = 1080; SDL_GetWindowSize(g_comp.win, &sw, &sh);
    cl->decorated = false; cl->x = DESKBAR_W; cl->y = 0;
    wl_resource *r = wl_resource_create(c, &zwlr_layer_surface_v1_interface, 1, id);
    cl->layer_surface = r;
    wl_resource_set_implementation(r, &lsurf_impl, cl, nullptr);
    zwlr_layer_surface_v1_send_configure(r, wl_display_next_serial(g_comp.display), sw - DESKBAR_W, 420);
    focus_client(cl);
}
static const struct zwlr_layer_shell_v1_interface lshell_impl = { lshell_get_surf };
static void bind_lshell(wl_client *c, void *, uint32_t v, uint32_t id) {
    wl_resource *r = wl_resource_create(c, &zwlr_layer_shell_v1_interface, std::min(v, 4u), id);
    wl_resource_set_implementation(r, &lshell_impl, nullptr, nullptr);
}

static void deco_set_mode(wl_client *, wl_resource *r, uint32_t mode) {
    Client *cl = (Client *)wl_resource_get_user_data(r);
    bool ssd = (mode == ZXDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE);
    if (cl) { cl->ssd_negotiated = true; cl->decorated = ssd; }
    zxdg_toplevel_decoration_v1_send_configure(r, ssd ? ZXDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE : ZXDG_TOPLEVEL_DECORATION_V1_MODE_CLIENT_SIDE);
}
static void deco_unset_mode(wl_client *, wl_resource *r) {
    zxdg_toplevel_decoration_v1_send_configure(r, ZXDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE);
}
static const struct zxdg_toplevel_decoration_v1_interface deco_impl = { destroy_res, deco_set_mode, deco_unset_mode };
static void deco_mgr_get(wl_client *c, wl_resource *, uint32_t id, wl_resource *top) {
    Client *cl = (Client *)wl_resource_get_user_data(top);
    if (cl) { cl->ssd_negotiated = true; cl->decorated = true; if (cl->y < TITLE_H + 8) cl->y = TITLE_H + 16; }
    wl_resource *r = wl_resource_create(c, &zxdg_toplevel_decoration_v1_interface, 1, id);
    wl_resource_set_implementation(r, &deco_impl, cl, nullptr);
    zxdg_toplevel_decoration_v1_send_configure(r, ZXDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE);
}
static const struct zxdg_decoration_manager_v1_interface deco_mgr_impl = { destroy_res, deco_mgr_get };
static void bind_deco(wl_client *c, void *, uint32_t v, uint32_t id) {
    wl_resource *r = wl_resource_create(c, &zxdg_decoration_manager_v1_interface, std::min(v, 1u), id);
    wl_resource_set_implementation(r, &deco_mgr_impl, nullptr, nullptr);
}

static void ptr_cursor(wl_client *, wl_resource *, uint32_t, wl_resource *, int32_t, int32_t) {}
static const struct wl_pointer_interface ptr_impl = { ptr_cursor, destroy_res };
static const struct wl_keyboard_interface kbd_impl = { destroy_res };
static void destroy_ptr(wl_resource *r) { g_ptrs.erase(wl_resource_get_client(r)); }
static void destroy_kbd(wl_resource *r) { g_kbds.erase(wl_resource_get_client(r)); }
static void seat_ptr(wl_client *c, wl_resource *r, uint32_t id) {
    wl_resource *pr = wl_resource_create(c, &wl_pointer_interface, wl_resource_get_version(r), id);
    wl_resource_set_implementation(pr, &ptr_impl, nullptr, destroy_ptr);
    g_ptrs[c] = pr;
}
static void seat_kbd(wl_client *c, wl_resource *r, uint32_t id) {
    wl_resource *kr = wl_resource_create(c, &wl_keyboard_interface, wl_resource_get_version(r), id);
    wl_resource_set_implementation(kr, &kbd_impl, nullptr, destroy_kbd);
    send_keymap(kr);
    if (wl_resource_get_version(kr) >= 4) wl_keyboard_send_repeat_info(kr, 25, 600);
    g_kbds[c] = kr;
    if (g_comp.focused && g_comp.focused->surface && wl_resource_get_client(g_comp.focused->surface) == c)
        send_kbd_enter(g_comp.focused);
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

static void dsrc_offer(wl_client *, wl_resource *, const char *) {}
static const struct wl_data_source_interface dsrc_impl = { dsrc_offer, destroy_res, (void(*)(wl_client*,wl_resource*,uint32_t))noop_void };
static void ddev_start_drag(wl_client *, wl_resource *, wl_resource *, wl_resource *, wl_resource *, uint32_t) {}
static void ddev_set_sel(wl_client *, wl_resource *, wl_resource *, uint32_t) {}
static const struct wl_data_device_interface ddev_impl = { ddev_start_drag, ddev_set_sel, destroy_res };
static void ddm_create_src(wl_client *c, wl_resource *, uint32_t id) {
    wl_resource *r = wl_resource_create(c, &wl_data_source_interface, 3, id);
    wl_resource_set_implementation(r, &dsrc_impl, nullptr, nullptr);
}
static void ddm_get_dev(wl_client *c, wl_resource *, uint32_t id, wl_resource *) {
    wl_resource *r = wl_resource_create(c, &wl_data_device_interface, 3, id);
    wl_resource_set_implementation(r, &ddev_impl, nullptr, nullptr);
}
static const struct wl_data_device_manager_interface ddm_impl = { ddm_create_src, ddm_get_dev };
static void bind_ddm(wl_client *c, void *, uint32_t v, uint32_t id) {
    wl_resource *r = wl_resource_create(c, &wl_data_device_manager_interface, std::min(v, 3u), id);
    wl_resource_set_implementation(r, &ddm_impl, nullptr, nullptr);
}

static void bind_output(wl_client *c, void *, uint32_t v, uint32_t id) {
    int sw = 1920, sh = 1080; SDL_GetWindowSize(g_comp.win, &sw, &sh);
    wl_resource *r = wl_resource_create(c, &wl_output_interface, std::min(v, 3u), id);
    wl_output_send_geometry(r, 0, 0, 520, 290, WL_OUTPUT_SUBPIXEL_UNKNOWN, "Y-SWAY", "Display", WL_OUTPUT_TRANSFORM_NORMAL);
    wl_output_send_mode(r, WL_OUTPUT_MODE_CURRENT | WL_OUTPUT_MODE_PREFERRED, sw, sh, 60000);
    if (wl_resource_get_version(r) >= 2) wl_output_send_done(r);
}


static mu_Context g_mu;
static SDL_Texture *g_ui_tex = nullptr;
static std::vector<uint32_t> g_ui_pix;
static int g_ui_w = 0, g_ui_h = 0;
static mu_Rect g_ui_clip = { 0, 0, 1920, 1080 };
static bool g_start_open = false;

struct AppEntry { std::string name; std::string exec; };
static std::vector<AppEntry> g_apps;
static bool g_apps_loaded = false;
static bool g_apps_open = false;
static char g_app_search[128] = "";

static void scan_desktop_apps() {
    if (g_apps_loaded) return;
    g_apps_loaded = true;
    g_apps.clear();
    const char *home = getenv("HOME");
    std::vector<std::string> dirs = {
        home ? std::string(home) + "/.local/share/applications" : "",
        "/usr/share/applications",
        "/usr/local/share/applications",
        "/var/lib/flatpak/exports/share/applications",
        "/var/lib/snapd/desktop/applications"
    };
    std::unordered_map<std::string, bool> seen;
    for (const auto &d : dirs) {
        if (d.empty()) continue;
        DIR *dp = opendir(d.c_str());
        if (!dp) continue;
        struct dirent *de;
        while ((de = readdir(dp)) != nullptr) {
            std::string fn = de->d_name;
            if (fn.size() < 9 || fn.substr(fn.size() - 8) != ".desktop") continue;
            std::ifstream in(d + "/" + fn);
            std::string line, name, exec;
            bool hidden = false;
            while (std::getline(in, line)) {
                if (line.rfind("Name=", 0) == 0 && name.empty()) name = line.substr(5);
                else if (line.rfind("Exec=", 0) == 0 && exec.empty()) {
                    exec = line.substr(5);
                    size_t pct = exec.find('%');
                    if (pct != std::string::npos) exec = exec.substr(0, pct);
                } else if (line == "NoDisplay=true" || line == "Hidden=true") hidden = true;
            }
            if (!hidden && !name.empty() && !exec.empty() && !seen[name]) {
                seen[name] = true;
                g_apps.push_back({ name, exec });
            }
        }
        closedir(dp);
    }
    std::sort(g_apps.begin(), g_apps.end(), [](const AppEntry &a, const AppEntry &b) {
        return strcasecmp(a.name.c_str(), b.name.c_str()) < 0;
    });
}

static bool icontains(const std::string &hay, const char *needle) {
    if (!needle || !needle[0]) return true;
    std::string h = hay, n = needle;
    for (char &c : h) c = (char)tolower((unsigned char)c);
    for (char &c : n) c = (char)tolower((unsigned char)c);
    return h.find(n) != std::string::npos;
}

static bool g_show_keys  = true;

static int mu_text_w(mu_Font, const char *text, int len) {
    if (len < 0) len = (int)strlen(text);
    int w = 0;
    for (int i = 0; i < len; ++i) {
        unsigned char c = (unsigned char)text[i];
        if (c < 32 || c > 126) c = '?';
        w += atlas[ATLAS_FONT + c].w;
    }
    return w;
}
static int mu_text_h(mu_Font) { return 18; }

static void ui_draw_rect(mu_Rect r, mu_Color col) {
    int x0 = std::max(r.x, g_ui_clip.x), y0 = std::max(r.y, g_ui_clip.y);
    int x1 = std::min(r.x + r.w, g_ui_clip.x + g_ui_clip.w);
    int y1 = std::min(r.y + r.h, g_ui_clip.y + g_ui_clip.h);
    if (x1 <= x0 || y1 <= y0 || col.a == 0) return;
    uint32_t px = ((uint32_t)col.a << 24) | ((uint32_t)col.r << 16) | ((uint32_t)col.g << 8) | (uint32_t)col.b;
    for (int y = y0; y < y1; ++y) {
        uint32_t *row = &g_ui_pix[y * g_ui_w];
        for (int x = x0; x < x1; ++x) row[x] = px;
    }
}

static void ui_draw_atlas(int id, mu_Rect dst, mu_Color col) {
    mu_Rect src = atlas[id];
    int x0 = std::max(dst.x, g_ui_clip.x), y0 = std::max(dst.y, g_ui_clip.y);
    int x1 = std::min(dst.x + src.w, g_ui_clip.x + g_ui_clip.w);
    int y1 = std::min(dst.y + src.h, g_ui_clip.y + g_ui_clip.h);
    for (int y = y0; y < y1; ++y) {
        int sy = src.y + (y - dst.y);
        uint32_t *row = &g_ui_pix[y * g_ui_w];
        for (int x = x0; x < x1; ++x) {
            int sx = src.x + (x - dst.x);
            uint8_t a = atlas_texture[sy * ATLAS_WIDTH + sx];
            if (!a) continue;
            uint8_t fa = (uint8_t)((a * col.a) / 255);
            uint32_t bg = row[x];
            uint8_t br = (bg >> 16) & 0xff, bgc = (bg >> 8) & 0xff, bb = bg & 0xff;
            uint8_t rr = (uint8_t)((col.r * fa + br * (255 - fa)) / 255);
            uint8_t rg = (uint8_t)((col.g * fa + bgc * (255 - fa)) / 255);
            uint8_t rb = (uint8_t)((col.b * fa + bb * (255 - fa)) / 255);
            row[x] = 0xFF000000u | ((uint32_t)rr << 16) | ((uint32_t)rg << 8) | (uint32_t)rb;
        }
    }
}

static void ui_draw_text(const char *str, mu_Vec2 pos, mu_Color col) {
    mu_Rect dst = { pos.x, pos.y, 0, 0 };
    for (const char *p = str; *p; ++p) {
        unsigned char c = (unsigned char)*p;
        if (c < 32 || c > 126) c = '?';
        int id = ATLAS_FONT + c;
        dst.w = atlas[id].w; dst.h = atlas[id].h;
        ui_draw_atlas(id, dst, col);
        dst.x += dst.w;
    }
}

static void ui_draw_icon(int id, mu_Rect r, mu_Color col) {
    mu_Rect src = atlas[id];
    int x = r.x + (r.w - src.w) / 2;
    int y = r.y + (r.h - src.h) / 2;
    ui_draw_atlas(id, mu_rect(x, y, src.w, src.h), col);
}

static void get_hw_status(char *out, size_t sz) {
    int bat = -1, wifi = -1;
    for (int b = 0; b < 4; ++b) {
        char bp[96]; snprintf(bp, sizeof(bp), "/sys/class/power_supply/BAT%d/capacity", b);
        if (FILE *fb = fopen(bp, "r")) { if (fscanf(fb, "%d", &bat) == 1) { fclose(fb); break; } fclose(fb); }
    }
    if (FILE *fw = fopen("/proc/net/wireless", "r")) {
        char line[256]; int ln = 0;
        while (fgets(line, sizeof(line), fw)) {
            if (++ln >= 3) {
                char iface[32]; int st; float link = 0;
                if (sscanf(line, " %31[^:]: %d %f", iface, &st, &link) == 3) {
                    wifi = std::clamp((int)(link * 100.0f / 70.0f), 0, 100);
                    break;
                }
            }
        }
        fclose(fw);
    }
    time_t now = time(nullptr); struct tm *lt = localtime(&now);
    char clk[24]; strftime(clk, sizeof(clk), "%a %H:%M", lt);
    snprintf(out, sz, "WiFi:%s | Bat:%s | %s",
             wifi >= 0 ? (std::to_string(wifi) + "%").c_str() : "N/A",
             bat >= 0 ? (std::to_string(bat) + "%").c_str() : "AC", clk);
}

static void update_microui_ui(int ww, int wh) {
    mu_begin(&g_mu);

    if (g_show_keys) {
        if (mu_begin_window_ex(&g_mu, "Shortcuts", mu_rect(0, 0, ww, 28),
                               MU_OPT_NOTITLE | MU_OPT_NORESIZE | MU_OPT_NOSCROLL)) {
            mu_bring_to_front(&g_mu, mu_get_current_container(&g_mu));
            mu_layout_row(&g_mu, 7, (int[]){ 150, 165, 165, 165, 210, 210, -1 }, 20);
            if (mu_button(&g_mu, "Alt+1: Apps List")) { scan_desktop_apps(); g_apps_open = !g_apps_open; }
            if (mu_button(&g_mu, "Alt+2: Terminal"))   launch_app("/usr/local/bin/havoc");
            if (mu_button(&g_mu, "Alt+3: FAR2L"))      launch_app("/usr/local/bin/havoc /usr/bin/far2l --tty --mortal");
            if (mu_button(&g_mu, "Alt+4: Brave"))      launch_app("brave-browser-stable");
            mu_label(&g_mu, "Alt+LDrag: Move Window");
            mu_label(&g_mu, "Alt+RDrag: Resize Window");
            if (mu_button(&g_mu, "Hide Bar")) g_show_keys = false;
            mu_end_window(&g_mu);
        }
    }

    if (mu_begin_window_ex(&g_mu, "Panel", mu_rect(0, wh - PANEL_H, ww, PANEL_H),
                           MU_OPT_NOTITLE | MU_OPT_NORESIZE | MU_OPT_NOSCROLL)) {
        static char stat_str[96] = "WiFi:-- | Bat:AC";
        static uint32_t last_hw = 0;
        if (SDL_GetTicks() - last_hw > 2000 || last_hw == 0) { get_hw_status(stat_str, sizeof(stat_str)); last_hw = SDL_GetTicks(); }

        mu_bring_to_front(&g_mu, mu_get_current_container(&g_mu));
        mu_layout_row(&g_mu, 9, (int[]){ 64, 62, 76, 68, 68, 86, 64, 62, -1 }, 26);
        if (mu_button(&g_mu, g_start_open ? "[Start]" : "Start")) g_start_open = !g_start_open;
        if (mu_button(&g_mu, "Apps"))       { scan_desktop_apps(); g_apps_open = !g_apps_open; }
        if (mu_button(&g_mu, "Terminal"))   launch_app("/usr/local/bin/havoc");
        if (mu_button(&g_mu, "FAR2L"))      launch_app("/usr/local/bin/havoc /usr/bin/far2l --tty --mortal");
        if (mu_button(&g_mu, "Brave"))      launch_app("brave-browser-stable");
        if (mu_button(&g_mu, "pc-havjaff")) launch_app("/usr/local/bin/pc-havjaff");
        if (mu_button(&g_mu, "Mixer"))      launch_app("/home/nick/spulsenadio/spulsenadio-gui");
        if (mu_button(&g_mu, "Keys"))       { g_show_keys = !g_show_keys; }
        mu_label(&g_mu, stat_str);
        mu_end_window(&g_mu);
    }


    if (g_apps_open) {
        scan_desktop_apps();
        if (mu_begin_window_ex(&g_mu, "Installed Applications", mu_rect(12, 36, 380, wh - PANEL_H - 48),
                               MU_OPT_NORESIZE)) {
            mu_layout_row(&g_mu, 3, (int[]){ 54, -64, -1 }, 26);
            mu_label(&g_mu, "Search:");
            mu_textbox(&g_mu, g_app_search, sizeof(g_app_search));
            if (mu_button(&g_mu, "Close")) g_apps_open = false;

            mu_layout_row(&g_mu, 1, (int[]){ -1 }, -1);
            mu_begin_panel(&g_mu, "AppList");
                mu_layout_row(&g_mu, 1, (int[]){ -1 }, 26);
                int shown = 0;
                for (const auto &app : g_apps) {
                    if (!icontains(app.name, g_app_search) && !icontains(app.exec, g_app_search)) continue;
                    if (mu_button(&g_mu, app.name.c_str())) {
                        g_apps_open = false;
                        launch_app(app.exec.c_str());
                    }
                    if (++shown >= 45) break;
                }
                mu_end_panel(&g_mu);
            mu_end_window(&g_mu);
        }
    }

    if (g_start_open) {
        if (mu_begin_window_ex(&g_mu, "Y-SWAY Menu & Shortcuts", mu_rect(6, wh - PANEL_H - 258, 280, 252),
                               MU_OPT_NORESIZE | MU_OPT_NOSCROLL)) {
            mu_layout_row(&g_mu, 1, (int[]){ -1 }, 24);
            if (mu_button(&g_mu, "Installed Apps List  [Alt+1 / Super+D]")) { g_start_open = false; scan_desktop_apps(); g_apps_open = true; }
            if (mu_button(&g_mu, "Terminal (stwl)      [Alt+2 / Ctrl+Alt+T]")) { g_start_open = false; launch_app("/usr/local/bin/havoc"); }
            if (mu_button(&g_mu, "FAR2L File Manager   [Alt+3 / Ctrl+Alt+F]")) { g_start_open = false; launch_app("/usr/local/bin/havoc /usr/bin/far2l --tty --mortal"); }
            if (mu_button(&g_mu, "Brave Browser        [Alt+4 / Ctrl+Alt+B]")) { g_start_open = false; launch_app("brave-browser-stable"); }
            if (mu_button(&g_mu, "Snap Left / Right    [Ctrl+Alt+Left/Right]")) { g_start_open = false; }
            if (mu_button(&g_mu, "Maximize / Close     [Ctrl+Alt+M / Q]")) { g_start_open = false; }
            if (mu_button(&g_mu, "Restore Minimized Windows")) {
                for (Client *c : g_comp.clients) c->minimized = false;
                g_start_open = false;
            }
            if (mu_button(&g_mu, "Quit Y-SWAY Compositor")) { wl_display_terminate(g_comp.display); }
            mu_end_window(&g_mu);
        }
    }

    mu_end(&g_mu);
}

static void render_microui_shell(int ww, int wh) {
    if (!g_ui_tex || g_ui_w != ww || g_ui_h != wh) {
        if (g_ui_tex) SDL_DestroyTexture(g_ui_tex);
        g_ui_w = ww; g_ui_h = wh;
        g_ui_pix.assign((size_t)ww * wh, 0);
        g_ui_tex = SDL_CreateTexture(g_comp.ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, ww, wh);
        SDL_SetTextureBlendMode(g_ui_tex, SDL_BLENDMODE_BLEND);
    }
    std::fill(g_ui_pix.begin(), g_ui_pix.end(), 0x00000000u);

    update_microui_ui(ww, wh);

    g_ui_clip = mu_rect(0, 0, ww, wh);
    mu_Command *cmd = nullptr;
    while (mu_next_command(&g_mu, &cmd)) {
        switch (cmd->type) {
            case MU_COMMAND_TEXT: ui_draw_text(cmd->text.str, cmd->text.pos, cmd->text.color); break;
            case MU_COMMAND_RECT: ui_draw_rect(cmd->rect.rect, cmd->rect.color); break;
            case MU_COMMAND_ICON: ui_draw_icon(cmd->icon.id, cmd->icon.rect, cmd->icon.color); break;
            case MU_COMMAND_CLIP: g_ui_clip = cmd->clip.rect; break;
        }
    }

    SDL_UpdateTexture(g_ui_tex, nullptr, g_ui_pix.data(), ww * 4);
    SDL_RenderCopy(g_comp.ren, g_ui_tex, nullptr, nullptr);
}

static void render_scene() {
    int ww = 1920, wh = 1080;
    SDL_GetWindowSize(g_comp.win, &ww, &wh);

    for (int y = 0; y < wh; y += 8) {
        uint8_t r = 20 + (y * 16) / wh, g = 42 + (y * 34) / wh, b = 82 + (y * 54) / wh;
        SDL_SetRenderDrawColor(g_comp.ren, r, g, b, 255);
        SDL_Rect band = { 0, y, ww, 8 };
        SDL_RenderFillRect(g_comp.ren, &band);
    }

    for (Client *c : g_comp.clients) {
        if (c->parent) { c->x = c->parent->x + c->rel_x; c->y = c->parent->y + c->rel_y; c->minimized = c->parent->minimized; }
        if (c->minimized || !c->tex || c->w <= 0 || c->h <= 0) continue;

        if (c->decorated) {
            bool act = (c == g_comp.focused);
            SDL_SetRenderDrawColor(g_comp.ren, act ? 45 : 32, act ? 55 : 38, act ? 72 : 48, 255);
            SDL_Rect bar = { c->x, c->y - TITLE_H, c->w, TITLE_H };
            SDL_RenderFillRect(g_comp.ren, &bar);

            SDL_SetRenderDrawColor(g_comp.ren, act ? 61 : 80, act ? 174 : 95, act ? 233 : 110, 255);
            SDL_Rect accent = { c->x, c->y - 2, c->w, 2 };
            SDL_RenderFillRect(g_comp.ren, &accent);

            SDL_SetRenderDrawColor(g_comp.ren, 234, 179, 8, 255);
            SDL_Rect bmin = { c->x + c->w - 66, c->y - TITLE_H + 5, 16, 16 }; SDL_RenderFillRect(g_comp.ren, &bmin);
            SDL_SetRenderDrawColor(g_comp.ren, 59, 130, 246, 255);
            SDL_Rect bmax = { c->x + c->w - 44, c->y - TITLE_H + 5, 16, 16 }; SDL_RenderFillRect(g_comp.ren, &bmax);
            SDL_SetRenderDrawColor(g_comp.ren, 239, 68, 68, 255);
            SDL_Rect bcls = { c->x + c->w - 22, c->y - TITLE_H + 5, 16, 16 }; SDL_RenderFillRect(g_comp.ren, &bcls);
        }

        SDL_Rect dst = { c->x, c->y, c->w, c->h };
        SDL_RenderCopy(g_comp.ren, c->tex, nullptr, &dst);
    }

    render_microui_shell(ww, wh);
    for (Client *c : g_comp.clients) if (c->layer_surface && c->tex && c->w > 0 && c->h > 0) { SDL_Rect dst = { c->x, c->y, c->w, c->h }; SDL_RenderCopy(g_comp.ren, c->tex, nullptr, &dst); }
    SDL_RenderPresent(g_comp.ren);
}
static int on_tick(void *) {
    if (g_comp.timer) wl_event_source_timer_update(g_comp.timer, 16);

    SDL_Event ev;
    while (SDL_PollEvent(&ev)) {
        uint32_t t = SDL_GetTicks();
        if (ev.type == SDL_QUIT) {
            wl_display_terminate(g_comp.display);
            return 0;
        } else if (ev.type == SDL_WINDOWEVENT && ev.window.event == SDL_WINDOWEVENT_FOCUS_LOST) {
            g_comp.mod_drag = false;
            g_comp.dragging = nullptr;
            g_comp.resizing = nullptr;
        } else if (ev.type == SDL_MOUSEMOTION) {
            SDL_Event nxt;
            while (SDL_PeepEvents(&nxt, 1, SDL_GETEVENT, SDL_MOUSEMOTION, SDL_MOUSEMOTION) > 0) ev = nxt;
            int mx = ev.motion.x, my = ev.motion.y;
            mu_input_mousemove(&g_mu, mx, my);
            if (g_comp.dragging) {
                g_comp.dragging->x = std::max(DESKBAR_W, mx - g_comp.drag_ox);
                g_comp.dragging->y = std::max(g_comp.dragging->decorated ? TITLE_H : 0, my - g_comp.drag_oy);
            } else if (g_comp.resizing && g_comp.resizing->xdg_toplevel) {
                int nw = std::max(320, g_comp.resize_start_w + (mx - g_comp.resize_mx));
                int nh = std::max(200, g_comp.resize_start_h + (my - g_comp.resize_my));
                struct wl_array st; wl_array_init(&st);
                uint32_t *a = (uint32_t *)wl_array_add(&st, sizeof(uint32_t));
                if (a) *a = XDG_TOPLEVEL_STATE_ACTIVATED;
                xdg_toplevel_send_configure(g_comp.resizing->xdg_toplevel, nw, nh, &st);
                wl_array_release(&st);
                if (g_comp.resizing->xdg_surface) xdg_surface_send_configure(g_comp.resizing->xdg_surface, wl_display_next_serial(g_comp.display));
            } else {
                Client *target = nullptr;
                if (mx < DESKBAR_W) {
                    for (Client *dc : g_comp.clients)
                        if (dc->title.find("Desktop") != std::string::npos && dc->buffer) { target = dc; break; }
                }
                if (!target) for (int i = (int)g_comp.clients.size() - 1; i >= 0; --i) {
                    Client *c = g_comp.clients[i];
                    if (c->minimized || !c->tex || c->w <= 0 || c->h <= 0) continue;
                    if (mx >= c->x && mx < c->x + c->w && my >= c->y && my < c->y + c->h) { target = c; break; }
                }
                if (target != g_comp.hover) {
                    if (g_comp.hover && g_comp.hover->surface && get_ptr(g_comp.hover)) {
                        wl_resource *old_pr = get_ptr(g_comp.hover);
                        wl_pointer_send_leave(old_pr, wl_display_next_serial(g_comp.display), g_comp.hover->surface);
                        if (wl_resource_get_version(old_pr) >= 5) wl_pointer_send_frame(old_pr);
                    }
                    g_comp.hover = target;
                    if (target && target->surface && get_ptr(target)) {
                        wl_resource *pr = get_ptr(target);
                        wl_pointer_send_enter(pr, wl_display_next_serial(g_comp.display), target->surface,
                            wl_fixed_from_int(mx - target->x), wl_fixed_from_int(my - target->y));
                        if (wl_resource_get_version(pr) >= 5) wl_pointer_send_frame(pr);
                    }
                }
                if (target && get_ptr(target)) {
                    wl_resource *pr = get_ptr(target);
                    wl_pointer_send_motion(pr, t, wl_fixed_from_int(mx - target->x), wl_fixed_from_int(my - target->y));
                    if (wl_resource_get_version(pr) >= 5) wl_pointer_send_frame(pr);
                }
            }
        } else if (ev.type == SDL_MOUSEBUTTONDOWN) {
            uint32_t wbtn = (ev.button.button == SDL_BUTTON_RIGHT) ? BTN_RIGHT : (ev.button.button == SDL_BUTTON_MIDDLE) ? BTN_MIDDLE : BTN_LEFT;
            int mx = ev.button.x, my = ev.button.y;
            int ww = 1920, wh = 1080; SDL_GetWindowSize(g_comp.win, &ww, &wh);
            bool in_ui = (my >= wh - PANEL_H) || (g_show_keys && my < 28) || (g_start_open && mx < 292 && my >= wh - PANEL_H - 264) || (g_apps_open && mx >= 12 && mx <= 392 && my >= 36 && my <= wh - PANEL_H - 12);
            if (in_ui) {
                if (wbtn == BTN_LEFT && g_show_keys && my < 28) {
                    if (mx < 155) { scan_desktop_apps(); g_apps_open = !g_apps_open; }
                    else if (mx < 325) launch_app("/usr/local/bin/havoc");
                    else if (mx < 495) launch_app("/usr/local/bin/havoc /usr/bin/far2l --tty --mortal");
                    else if (mx < 665) launch_app("brave-browser-stable");
                    else if (mx > ww - 130) g_show_keys = false;
                    continue;
                }
                if (wbtn == BTN_LEFT && my >= wh - PANEL_H) {
                    if (mx < 70) g_start_open = !g_start_open;
                    else if (mx < 136) { scan_desktop_apps(); g_apps_open = !g_apps_open; }
                    else if (mx < 216) launch_app("/usr/local/bin/havoc");
                    else if (mx < 288) launch_app("/usr/local/bin/havoc /usr/bin/far2l --tty --mortal");
                    else if (mx < 360) launch_app("brave-browser-stable");
                    else if (mx < 450) launch_app("/usr/local/bin/pc-havjaff");
                    else if (mx < 518) launch_app("/home/nick/spulsenadio/spulsenadio-gui");
                    else if (mx < 584) g_show_keys = !g_show_keys;
                    continue;
                }
                int mb = (wbtn == BTN_LEFT) ? MU_MOUSE_LEFT : (wbtn == BTN_RIGHT) ? MU_MOUSE_RIGHT : MU_MOUSE_MIDDLE;
                mu_input_mousemove(&g_mu, mx, my);
                update_microui_ui(ww, wh);
                update_microui_ui(ww, wh);
                mu_input_mousedown(&g_mu, mx, my, mb);
                update_microui_ui(ww, wh);
                mu_input_mouseup(&g_mu, mx, my, mb);
                continue;
            }
            if (mx < DESKBAR_W) {
                for (Client *dc : g_comp.clients) {
                    if (dc->title.find("Desktop") != std::string::npos && dc->buffer) {
                        focus_client(dc);
                        if (wl_resource *pr = get_ptr(dc)) {
                            uint32_t ser = wl_display_next_serial(g_comp.display);
                            wl_pointer_send_enter(pr, ser, dc->surface, wl_fixed_from_int(mx), wl_fixed_from_int(my));
                            wl_pointer_send_motion(pr, t, wl_fixed_from_int(mx), wl_fixed_from_int(my));
                            wl_pointer_send_button(pr, ser, t, wbtn, WL_POINTER_BUTTON_STATE_PRESSED);
                            if (wl_resource_get_version(pr) >= 5) wl_pointer_send_frame(pr);
                        }
                        break;
                    }
                }
            } else {
                for (int i = (int)g_comp.clients.size() - 1; i >= 0; --i) {
                    Client *c = g_comp.clients[i];
                    if (c->minimized || !c->tex || c->w <= 0 || c->h <= 0) continue;
                    int top = c->decorated ? (c->y - TITLE_H) : c->y;
                    if (mx >= c->x && mx < c->x + c->w && my >= top && my < c->y + c->h) {
                        focus_client(c);
                        bool mod_active = g_comp.mod_drag || (SDL_GetModState() & (KMOD_ALT | KMOD_GUI));
                        if (mod_active && wbtn == BTN_LEFT && !c->layer_surface) {
                            g_comp.dragging = c;
                            g_comp.drag_ox = mx - c->x;
                            g_comp.drag_oy = my - c->y;
                        } else if (mod_active && wbtn == BTN_RIGHT && c->xdg_toplevel) {
                            g_comp.resizing = c;
                            g_comp.resize_start_w = c->w; g_comp.resize_start_h = c->h;
                            g_comp.resize_mx = mx; g_comp.resize_my = my;
                        } else if (c->decorated && my < c->y && wbtn == BTN_LEFT) {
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
                        } else if (get_ptr(c)) {
                            wl_resource *pr = get_ptr(c);
                            uint32_t ser = wl_display_next_serial(g_comp.display);
                            wl_pointer_send_enter(pr, ser, c->surface, wl_fixed_from_int(mx - c->x), wl_fixed_from_int(my - c->y));
                            wl_pointer_send_motion(pr, t, wl_fixed_from_int(mx - c->x), wl_fixed_from_int(my - c->y));
                            wl_pointer_send_button(pr, ser, t, wbtn, WL_POINTER_BUTTON_STATE_PRESSED);
                            if (wl_resource_get_version(pr) >= 5) wl_pointer_send_frame(pr);
                        }
                        break;
                    }
                }
            }
        } else if (ev.type == SDL_MOUSEBUTTONUP) {
            uint32_t wbtn = (ev.button.button == SDL_BUTTON_RIGHT) ? BTN_RIGHT : (ev.button.button == SDL_BUTTON_MIDDLE) ? BTN_MIDDLE : BTN_LEFT;
            int mb = (wbtn == BTN_LEFT) ? MU_MOUSE_LEFT : (wbtn == BTN_RIGHT) ? MU_MOUSE_RIGHT : MU_MOUSE_MIDDLE;
            mu_input_mouseup(&g_mu, ev.button.x, ev.button.y, mb);
            if (wbtn == BTN_LEFT) g_comp.dragging = nullptr;
            if (wbtn == BTN_RIGHT) g_comp.resizing = nullptr;
            Client *rel_c = g_comp.focused;
            if (ev.button.x < DESKBAR_W) {
                for (Client *dc : g_comp.clients)
                    if (dc->title.find("Desktop") != std::string::npos && dc->buffer) { rel_c = dc; break; }
            }
            if (rel_c && get_ptr(rel_c)) {
                wl_resource *pr = get_ptr(rel_c);
                wl_pointer_send_button(pr, wl_display_next_serial(g_comp.display), t, wbtn, WL_POINTER_BUTTON_STATE_RELEASED);
                if (wl_resource_get_version(pr) >= 5) wl_pointer_send_frame(pr);
            }
        } else if (ev.type == SDL_MOUSEWHEEL && g_apps_open) {
            mu_input_scroll(&g_mu, 0, -ev.wheel.y * 30);
        } else if (ev.type == SDL_MOUSEWHEEL && g_comp.focused && get_ptr(g_comp.focused)) {
            wl_resource *pr = get_ptr(g_comp.focused);
            wl_pointer_send_axis(pr, t, WL_POINTER_AXIS_VERTICAL_SCROLL, wl_fixed_from_double(-ev.wheel.y * 15.0));
            if (wl_resource_get_version(pr) >= 5) wl_pointer_send_frame(pr);
        } else if (ev.type == SDL_TEXTINPUT && g_apps_open) {
            mu_input_text(&g_mu, ev.text.text);
        } else if (ev.type == SDL_KEYDOWN || ev.type == SDL_KEYUP) {
            if (g_apps_open && ev.type == SDL_KEYDOWN) {
                if (ev.key.keysym.scancode == SDL_SCANCODE_ESCAPE) { g_apps_open = false; continue; }
                if (ev.key.keysym.scancode == SDL_SCANCODE_BACKSPACE) { mu_input_keydown(&g_mu, MU_KEY_BACKSPACE); continue; }
            }
            SDL_Scancode sc = ev.key.keysym.scancode;
            if (sc == SDL_SCANCODE_LALT || sc == SDL_SCANCODE_RALT || sc == SDL_SCANCODE_LGUI || sc == SDL_SCANCODE_RGUI)
                g_comp.mod_drag = (ev.type == SDL_KEYDOWN);

            if (ev.type == SDL_KEYDOWN && !ev.key.repeat) {
                SDL_Keymod km = SDL_GetModState();
                bool ctrl_alt = (km & KMOD_CTRL) && (km & KMOD_ALT);
                bool super_k  = (km & KMOD_GUI);
                auto clear_mods = [&]() {
                    if (g_comp.focused && get_kbd(g_comp.focused))
                        wl_keyboard_send_modifiers(get_kbd(g_comp.focused), wl_display_next_serial(g_comp.display), 0, 0, 0, 0);
                };

                if ((km & KMOD_ALT) && sc == SDL_SCANCODE_1) { clear_mods(); scan_desktop_apps(); g_apps_open = !g_apps_open; continue; }
                if ((km & KMOD_ALT) && sc == SDL_SCANCODE_2) { clear_mods(); launch_app("/usr/local/bin/havoc"); continue; }
                if ((km & KMOD_ALT) && sc == SDL_SCANCODE_3) { clear_mods(); launch_app("/usr/local/bin/havoc /usr/bin/far2l --tty --mortal"); continue; }
                if ((km & KMOD_ALT) && sc == SDL_SCANCODE_4) { clear_mods(); launch_app("brave-browser-stable"); continue; }
                if ((super_k && sc == SDL_SCANCODE_D) || (ctrl_alt && sc == SDL_SCANCODE_SPACE)) {
                    clear_mods(); scan_desktop_apps(); g_apps_open = !g_apps_open; continue;
                }
                if ((km & KMOD_ALT) && sc == SDL_SCANCODE_5) { clear_mods(); launch_app("/usr/local/bin/pc-havjaff"); continue; }
                if ((ctrl_alt && sc == SDL_SCANCODE_T) || (super_k && sc == SDL_SCANCODE_RETURN)) {
                    clear_mods(); launch_app("/usr/local/bin/havoc"); continue;
                }
                if (ctrl_alt && sc == SDL_SCANCODE_F) {
                    clear_mods(); launch_app("/usr/local/bin/havoc /usr/bin/far2l --tty --mortal"); continue;
                }
                if (ctrl_alt && sc == SDL_SCANCODE_B) {
                    clear_mods(); launch_app("brave-browser-stable"); continue;
                }
                if (ctrl_alt && sc == SDL_SCANCODE_ESCAPE) {
                    wl_display_terminate(g_comp.display);
                    return 0;
                }
                if (((km & KMOD_CTRL) && !(km & KMOD_ALT) && !(km & KMOD_SHIFT) && sc == SDL_SCANCODE_C) ||
                    (ctrl_alt && sc == SDL_SCANCODE_Q) || ((km & KMOD_ALT) && (km & KMOD_SHIFT) && sc == SDL_SCANCODE_Q)) {
                    clear_mods();
                    if (g_comp.focused && g_comp.focused->xdg_toplevel) xdg_toplevel_send_close(g_comp.focused->xdg_toplevel);
                    continue;
                }
                if ((ctrl_alt && sc == SDL_SCANCODE_M) || (super_k && sc == SDL_SCANCODE_UP)) {
                    clear_mods();
                    if (g_comp.focused && g_comp.focused->xdg_toplevel) toggle_maximize(g_comp.focused);
                    continue;
                }
                if (ctrl_alt && (sc == SDL_SCANCODE_LEFT || sc == SDL_SCANCODE_RIGHT)) {
                    clear_mods();
                    Client *fc = g_comp.focused;
                    if (fc && fc->xdg_toplevel) {
                        int sw = 1920, sh = 1080; SDL_GetWindowSize(g_comp.win, &sw, &sh);
                        int hw = (sw - DESKBAR_W) / 2;
                        fc->x = (sc == SDL_SCANCODE_LEFT) ? DESKBAR_W : (DESKBAR_W + hw);
                        fc->y = fc->decorated ? TITLE_H : 0;
                        struct wl_array st; wl_array_init(&st);
                        xdg_toplevel_send_configure(fc->xdg_toplevel, hw, sh - fc->y, &st);
                        wl_array_release(&st);
                        if (fc->xdg_surface) xdg_surface_send_configure(fc->xdg_surface, wl_display_next_serial(g_comp.display));
                    }
                    continue;
                }
                if ((km & KMOD_ALT) && sc == SDL_SCANCODE_TAB) {
                    clear_mods();
                    for (Client *c : g_comp.clients) {
                        if (!c->layer_surface && c->tex && c != g_comp.focused) {
                            c->minimized = false;
                            focus_client(c);
                            break;
                        }
                    }
                    continue;
                }
            }

            uint32_t code = sdl_to_evdev(sc);
            wl_resource *kr = get_kbd(g_comp.focused);
            if (g_comp.focused && kr && code) {
                uint32_t ser = wl_display_next_serial(g_comp.display);
                SDL_Keymod km = SDL_GetModState();
                uint32_t mods = ((km & KMOD_SHIFT) ? 1 : 0) | ((km & KMOD_CTRL) ? 4 : 0) | ((km & KMOD_ALT) ? 8 : 0) | ((km & KMOD_GUI) ? 64 : 0);
                wl_keyboard_send_modifiers(kr, ser, mods, 0, 0, 0);
                wl_keyboard_send_key(kr, ser, t, code, (ev.type == SDL_KEYDOWN) ? WL_KEYBOARD_KEY_STATE_PRESSED : WL_KEYBOARD_KEY_STATE_RELEASED);
            }
        }
    }

    wl_display_flush_clients(g_comp.display);
    render_scene();
    return 0;
}
int main(int, char **) {
    signal(SIGINT, SIG_IGN);
    mu_init(&g_mu);
    g_mu.text_width = mu_text_w;
    g_mu.text_height = mu_text_h;
    struct rlimit rl = { 524288, 524288 };
    if (setrlimit(RLIMIT_NOFILE, &rl) != 0 && getrlimit(RLIMIT_NOFILE, &rl) == 0) {
        rl.rlim_cur = rl.rlim_max;
        setrlimit(RLIMIT_NOFILE, &rl);
    }

    if (!getenv("XDG_RUNTIME_DIR")) {
        char rdir[64]; snprintf(rdir, sizeof(rdir), "/run/user/%d", getuid());
        mkdir(rdir, 0700);
        setenv("XDG_RUNTIME_DIR", rdir, 1);
    }
    unsetenv("WAYLAND_DISPLAY");
    unsetenv("SDL_VIDEODRIVER");
    setenv("GTK_CSD", "0", 1);
    setenv("LD_LIBRARY_PATH", "/home/nick/spulsenadio", 1);

    if (SDL_Init(SDL_INIT_VIDEO) != 0) {
        fprintf(stderr, "SDL_Init failed: %s\n", SDL_GetError());
        return 1;
    }

    g_comp.win = SDL_CreateWindow("Y-SWAY Wayland Compositor", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, 1920, 1080,
                                  SDL_WINDOW_SHOWN | SDL_WINDOW_RESIZABLE | SDL_WINDOW_FULLSCREEN_DESKTOP);
    g_comp.ren = SDL_CreateRenderer(g_comp.win, -1, SDL_RENDERER_ACCELERATED);
    SDL_StartTextInput();

    g_comp.display = wl_display_create();
    const char *sock = wl_display_add_socket_auto(g_comp.display);
    if (!sock) { fprintf(stderr, "Failed to create Wayland socket\n"); return 1; }

    unsetenv("DISPLAY");
    setenv("WAYLAND_DISPLAY", sock, 1);
    setenv("XDG_SESSION_TYPE", "wayland", 1);
    setenv("XDG_CURRENT_DESKTOP", "Y-SWAY", 1);
    setenv("SDL_VIDEODRIVER", "wayland", 1);
    setenv("GDK_BACKEND", "wayland", 1);
    setenv("QT_QPA_PLATFORM", "wayland", 1);
    setenv("MOZ_ENABLE_WAYLAND", "1", 1);
    printf("Y-SWAY Wayland Compositor listening on WAYLAND_DISPLAY=%s\n", sock);

    wl_display_init_shm(g_comp.display);
    wl_global_create(g_comp.display, &wl_compositor_interface, 6, nullptr, bind_comp);
    wl_global_create(g_comp.display, &xdg_wm_base_interface, 2, nullptr, bind_wm);
    wl_global_create(g_comp.display, &zwlr_layer_shell_v1_interface, 1, nullptr, bind_lshell);
    wl_global_create(g_comp.display, &zxdg_decoration_manager_v1_interface, 1, nullptr, bind_deco);
    wl_global_create(g_comp.display, &wl_seat_interface, 5, nullptr, bind_seat);
    wl_global_create(g_comp.display, &wl_output_interface, 3, nullptr, bind_output);
    wl_global_create(g_comp.display, &wl_data_device_manager_interface, 3, nullptr, bind_ddm);

    g_comp.loop = wl_display_get_event_loop(g_comp.display);
    g_comp.timer = wl_event_loop_add_timer(g_comp.loop, on_tick, nullptr);
    wl_event_source_timer_update(g_comp.timer, 16);

    wl_display_run(g_comp.display);
    wl_display_destroy(g_comp.display);
    SDL_DestroyRenderer(g_comp.ren);
    SDL_DestroyWindow(g_comp.win);
    SDL_Quit();
    return 0;
}

