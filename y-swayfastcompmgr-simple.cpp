#include <SDL2/SDL.h>
#include <cairo.h>
#include <cmath>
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
#include "wlr-foreign-toplevel-management-unstable-v1-protocol.h"
#include "xdg-decoration-protocol.h"
#undef namespace
}

static constexpr int DESKBAR_W = 0;
static constexpr int TOPBAR_H = 32;
static int g_cur_ws = 0;
static bool g_audio_popup = false;
static bool g_wifi_popup = false;
static bool g_cal_popup = false;
static int g_cal_year = 0;
static int g_cal_month = 0;
struct WifiService {
    std::string name;
    std::string id;
    std::string state;
};
static std::vector<WifiService> g_wifi_nets;
static uint32_t g_last_wifi_scan = 0;
static int g_wifi_sel_idx = -1;
static std::string g_wifi_pass;
static std::string g_wifi_status_line = "Ready";

static void cpp_refresh_wifi_nets(bool trigger_scan = false) {
    uint32_t now = SDL_GetTicks();
    if (!trigger_scan && g_last_wifi_scan != 0 && now - g_last_wifi_scan < 5000) return;
    g_last_wifi_scan = now;
    if (trigger_scan) {
        g_wifi_status_line = "Scanning WiFi...";
        if (system("PATH=/usr/local/bin:/usr/bin:/bin connmanctl scan wifi >/dev/null 2>&1 &") < 0) {}
    }
    g_wifi_nets.clear();
    if (FILE *fp = popen("PATH=/usr/local/bin:/usr/bin:/bin connmanctl services 2>/dev/null | head -n 10", "r")) {
        char line[256];
        while (fgets(line, sizeof(line), fp)) {
            line[strcspn(line, "\r\n")] = 0;
            if (strlen(line) < 6) continue;
            std::string s(line);
            size_t sp = s.find("wifi_");
            if (sp != std::string::npos) {
                std::string prefix = s.substr(0, sp);
                std::string st = (prefix.find("*AO") != std::string::npos) ? "ONLINE" :
                                 (prefix.find("*AR") != std::string::npos || prefix.find("*R") != std::string::npos) ? "READY" : "";
                std::string name = prefix;
                for (char &ch : name) if (ch == '*') ch = ' ';
                while (!name.empty() && name.back() == ' ') name.pop_back();
                while (!name.empty() && name.front() == ' ') name.erase(name.begin());
                if (name.size() >= 3 && (name.substr(0, 3) == "AO " || name.substr(0, 3) == "AR ")) name = name.substr(3);
                while (!name.empty() && name.front() == ' ') name.erase(name.begin());
                if (name.empty()) name = "Hidden WiFi";
                std::string svc = s.substr(sp);
                size_t end_svc = svc.find(' ');
                if (end_svc != std::string::npos) svc = svc.substr(0, end_svc);
                g_wifi_nets.push_back({ name, svc, st });
            }
        }
        pclose(fp);
    }
    if (!trigger_scan) {
        g_wifi_status_line = g_wifi_nets.empty() ? "No WiFi services found" : (std::to_string(g_wifi_nets.size()) + " networks available");
    }
}

static void launch_tuw_calendar() {
    const char *wd = getenv("WAYLAND_DISPLAY");
    if (!wd || !wd[0]) wd = "wayland-0";
    pid_t pid = fork();
    if (pid == 0) {
        setsid();
        int logfd = open("/tmp/tuw-cal.log", O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (logfd >= 0) { dup2(logfd, 1); dup2(logfd, 2); if (logfd > 2) close(logfd); }
        if (chdir("/home/nick/repo/tuw/build") < 0) {}
        unsetenv("DISPLAY");
        unsetenv("SESSION_MANAGER");
        setenv("WAYLAND_DISPLAY", wd, 1);
        setenv("XDG_SESSION_TYPE", "wayland", 1);
        setenv("GDK_BACKEND", "wayland", 1);
        execl("/usr/local/bin/tuw-cal", "tuw-cal", (char *)nullptr);
        _exit(127);
    }
}

static void launch_real_spulsenaudio() {
    const char *wd = getenv("WAYLAND_DISPLAY");
    if (!wd || !wd[0]) wd = "wayland-0";
    pid_t pid = fork();
    if (pid == 0) {
        setsid();
        int logfd = open("/tmp/spulse-launch.log", O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (logfd >= 0) { dup2(logfd, 1); dup2(logfd, 2); if (logfd > 2) close(logfd); }
        unsetenv("DISPLAY");
        unsetenv("SESSION_MANAGER");
        setenv("WAYLAND_DISPLAY", wd, 1);
        setenv("XDG_SESSION_TYPE", "wayland", 1);
        setenv("GDK_BACKEND", "wayland", 1);
        setenv("GTK_CSD", "0", 1);
        setenv("LD_LIBRARY_PATH", "/home/nick/spulsenadio", 1);
        execl("/usr/local/bin/spulsenaudio-gui", "spulsenaudio-gui", (char *)nullptr);
        _exit(127);
    }
}

static void launch_real_cmst() {
    mkdir("/tmp/cmst-ysw", 0700);
    const char *wd = getenv("WAYLAND_DISPLAY");
    if (!wd || !wd[0]) wd = "wayland-0";
    pid_t pid = fork();
    if (pid == 0) {
        setsid();
        int logfd = open("/tmp/cmst-launch.log", O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (logfd >= 0) { dup2(logfd, 1); dup2(logfd, 2); if (logfd > 2) close(logfd); }
        unsetenv("DISPLAY");
        unsetenv("SESSION_MANAGER");
        setenv("TMPDIR", "/tmp/cmst-ysw", 1);
        setenv("WAYLAND_DISPLAY", wd, 1);
        setenv("XDG_SESSION_TYPE", "wayland", 1);
        setenv("QT_QPA_PLATFORM", "wayland", 1);
        setenv("XDG_CURRENT_DESKTOP", "Y-SWAY", 1);
        execl("/usr/bin/cmst", "cmst", "-d", "--style", "fusion", (char *)nullptr);
        _exit(127);
    }
}

static void cpp_wifi_connect_selected() {
    if (g_wifi_sel_idx < 0 || g_wifi_sel_idx >= (int)g_wifi_nets.size()) return;
    const auto &net = g_wifi_nets[g_wifi_sel_idx];
    g_wifi_status_line = "Connecting to " + net.name + "...";
    char cmd[1024];
    if (!g_wifi_pass.empty()) {
        snprintf(cmd, sizeof(cmd),
            R"(sh -c 'sudo mkdir -p /var/lib/connman && printf "[service_%s]\nType = wifi\nName = %s\nPassphrase = %s\n" | sudo tee /var/lib/connman/%s.config >/dev/null && connmanctl connect %s >/tmp/ysw-app.log 2>&1' &)",
            net.id.c_str(), net.name.c_str(), g_wifi_pass.c_str(), net.id.c_str(), net.id.c_str());
    } else {
        snprintf(cmd, sizeof(cmd), "connmanctl connect %s >/tmp/ysw-app.log 2>&1 &", net.id.c_str());
    }
    if (system(cmd) < 0) {}
    g_wifi_pass.clear();
}

static void cpp_set_volume_pct(int pct) {
    pct = std::clamp(pct, 0, 100);
    if (FILE *vf = fopen("/tmp/spulsenaudio-vol", "w")) { fprintf(vf, "%d\n", pct); fclose(vf); }
    float snd_lvl = (pct <= 0) ? 0.0f : (float)(0.58 + 0.42 * std::pow(pct / 100.0, 0.75));
    char cmd[256];
    snprintf(cmd, sizeof(cmd),
        "(PATH=/usr/local/bin:/usr/bin:/bin sndioctl output.level=%.3f >/dev/null 2>&1; "
        "amixer -c 0 sset Master %s >/dev/null 2>&1) &",
        snd_lvl, (pct <= 0) ? "0% mute" : "100% unmute");
    if (system(cmd) < 0) {}
}

static int get_spulse_vol_pct(bool &muted);
static void cpp_toggle_vol_mute() {
    bool muted = false;
    int v = get_spulse_vol_pct(muted);
    if (muted || v == 0) {
        int prev = 50;
        if (FILE *pf = fopen("/tmp/spulsenaudio-prev", "r")) { if (fscanf(pf, "%d", &prev) != 1 || prev <= 0) prev = 50; fclose(pf); }
        if (FILE *mf = fopen("/tmp/spulsenaudio-muted", "w")) { fprintf(mf, "0\n"); fclose(mf); }
        cpp_set_volume_pct(prev);
    } else {
        if (FILE *pf = fopen("/tmp/spulsenaudio-prev", "w")) { fprintf(pf, "%d\n", v); fclose(pf); }
        if (FILE *mf = fopen("/tmp/spulsenaudio-muted", "w")) { fprintf(mf, "1\n"); fclose(mf); }
        cpp_set_volume_pct(0);
    }
}

static void cpp_toggle_mic_mute() {
    static bool mic_m = false;
    mic_m = !mic_m;
    if (system(mic_m ? "amixer -c 0 sset Capture nocap >/dev/null 2>&1 &" : "amixer -c 0 sset Capture cap >/dev/null 2>&1 &") < 0) {}
}

static constexpr int PANEL_H   = 38;
static constexpr int TITLE_H   = 26;

struct Client {
    bool sticky = false;
    bool shaded = false;
    bool max_horz = false;
    bool max_vert = false;
    int ws = -1;
    SDL_Rect saved_box = {0, 0, 0, 0};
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

static std::string g_launch_msg;
static uint32_t g_launch_until = 0;

static void notify_launching(const char *label) {
    if (!label || !label[0]) return;
    g_launch_msg = std::string("Launching ") + label + "...";
    g_launch_until = SDL_GetTicks() + 1800;
}

static void launch_app(const char *cmd) {
    if (!cmd || !cmd[0]) return;
    const char *wd = getenv("WAYLAND_DISPLAY");
    if (!wd || !wd[0]) wd = "wayland-0";
    pid_t pid = fork();
    if (pid == 0) {
        setsid();
        int logfd = open("/tmp/ysw-app.log", O_WRONLY | O_CREAT | O_APPEND, 0644);
        if (logfd >= 0) { dup2(logfd, 1); dup2(logfd, 2); close(logfd); }
        setenv("PATH", "/usr/local/bin:/usr/bin:/bin", 1);
        setenv("WAYLAND_DISPLAY", wd, 1);
        setenv("XDG_SESSION_TYPE", "wayland", 1);
        if (strstr(cmd, "brave")) {
            unsetenv("DISPLAY");
            unsetenv("DBUS_SESSION_BUS_ADDRESS");
            setenv("XDG_CURRENT_DESKTOP", "sway", 1);
            char bcmd[640];
            snprintf(bcmd, sizeof(bcmd),
                "brave-browser-stable --no-sandbox --ozone-platform=wayland --disable-gpu --test-type "
                "--disable-features=AudioServiceOutOfProcess,GlobalShortcutsPortal --class=BraveYSW "
                "--user-data-dir=/tmp/brave-ysw-%d --no-first-run", (int)getpid());
            execl("/bin/sh", "sh", "-c", bcmd, (char *)nullptr);
        } else {
            setenv("DISPLAY", ":2", 1);
            setenv("XDG_CURRENT_DESKTOP", "XFCE", 1);
            setenv("GDK_BACKEND", "wayland,x11", 1);
            setenv("QT_QPA_PLATFORM", "xcb", 1);
            setenv("SDL_VIDEODRIVER", "wayland,x11", 1);
            setenv("WINIT_UNIX_BACKEND", "wayland,x11", 1);
            execl("/bin/sh", "sh", "-c", cmd, (char *)nullptr);
        }
        _exit(127);
    }
}

static void send_kbd_enter(Client *c) {
    wl_resource *kr = get_kbd(c);
    if (!c || !c->surface || !kr) return;
    uint32_t ser = wl_display_next_serial(g_comp.display);
    wl_array keys; wl_array_init(&keys);
    wl_keyboard_send_enter(kr, ser, c->surface, &keys);
    wl_array_release(&keys);
    SDL_Keymod km = SDL_GetModState();
    uint32_t mods = ((km & KMOD_SHIFT) ? 1 : 0) | ((km & KMOD_CTRL) ? 4 : 0) | ((km & KMOD_ALT) ? 8 : 0) | ((km & KMOD_GUI) ? 64 : 0);
    wl_keyboard_send_modifiers(kr, ser, mods, 0, 0, 0);
    if (c->xdg_toplevel && c->xdg_surface && c->w > 0 && c->h > 0) {
        wl_array st; wl_array_init(&st);
        uint32_t *a = (uint32_t *)wl_array_add(&st, sizeof(uint32_t));
        if (a) *a = XDG_TOPLEVEL_STATE_ACTIVATED;
        if (c->maximized) {
            uint32_t *m = (uint32_t *)wl_array_add(&st, sizeof(uint32_t));
            if (m) *m = XDG_TOPLEVEL_STATE_MAXIMIZED;
        }
        xdg_toplevel_send_configure(c->xdg_toplevel, c->w, c->h, &st);
        wl_array_release(&st);
        xdg_surface_send_configure(c->xdg_surface, ser);
    }
}

static void sync_ws_with_apps(Client *newly_mapped = nullptr);
static void focus_client(Client *c) {
    if (c && std::find(g_comp.clients.begin(), g_comp.clients.end(), c) == g_comp.clients.end()) return;
    if (g_comp.focused == c) {
        if (c) send_kbd_enter(c);
        return;
    }
    if (g_comp.focused && g_comp.focused->surface) {
        wl_resource *old_kr = get_kbd(g_comp.focused);
        if (old_kr) wl_keyboard_send_leave(old_kr, wl_display_next_serial(g_comp.display), g_comp.focused->surface);
    }
    g_comp.focused = c;
    if (c && !c->layer_surface) {
        if (c->ws < 0) sync_ws_with_apps(c);
        else g_cur_ws = c->ws;
    }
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
        c->y = TOPBAR_H + (c->decorated ? TITLE_H : 0);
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
        if (wl_resource_get_version(kr) >= 4) wl_keyboard_send_repeat_info(kr, 30, 400);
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

static void clear_bar_pills();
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
    clear_bar_pills();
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
                cl->x = 0; cl->y = 0; cl->decorated = true;
                xdg_toplevel_send_configure(cl->xdg_toplevel, sw, sh, &st);
            } else {
                int off = (g_comp.cascade_idx++ % 6) * 28;
                cl->ws = g_cur_ws;
                cl->decorated = (cl->title.find("Brave") == std::string::npos && cl->title.find("Firefox") == std::string::npos && cl->title.find("Chromium") == std::string::npos);
                cl->x = DESKBAR_W + 28 + off;
                cl->y = TOPBAR_H + TITLE_H + 18 + off;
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
    if (g_comp.clients.size() >= 512) return;
    Client *cl = new (std::nothrow) Client();
    if (!cl) return;
    cl->surface = wl_resource_create(c, &wl_surface_interface, 4, id);
    wl_resource_set_implementation(cl->surface, &surf_impl, cl, destroy_client);
    g_comp.clients.push_back(cl);
}
static void comp_create_reg(wl_client *c, wl_resource *, uint32_t id) {
    wl_resource *r = wl_resource_create(c, &wl_region_interface, 1, id);
    wl_resource_set_implementation(r, (const void *const[]){ (void*)destroy_res, (void*)noop_rect, (void*)noop_rect }, nullptr, nullptr);
}
static const struct wl_compositor_interface comp_impl = { comp_create_surf, comp_create_reg };

static void subsurf_set_pos(wl_client *, wl_resource *r, int32_t x, int32_t y) {
    Client *cl = (Client *)wl_resource_get_user_data(r);
    if (cl) { cl->rel_x = x; cl->rel_y = y; }
}
static const struct wl_subsurface_interface subsurf_impl = {
    destroy_res, subsurf_set_pos, (void(*)(wl_client*,wl_resource*,wl_resource*))noop_void,
    (void(*)(wl_client*,wl_resource*,wl_resource*))noop_void, noop_void, noop_void
};
static void subcomp_get_subsurf(wl_client *c, wl_resource *, uint32_t id, wl_resource *sres, wl_resource *pres) {
    Client *cl = (Client *)wl_resource_get_user_data(sres);
    Client *pcl = (Client *)wl_resource_get_user_data(pres);
    if (cl) cl->parent = pcl;
    wl_resource *r = wl_resource_create(c, &wl_subsurface_interface, 1, id);
    wl_resource_set_implementation(r, &subsurf_impl, cl, nullptr);
}
static const struct wl_subcompositor_interface subcomp_impl = { destroy_res, subcomp_get_subsurf };
static void bind_subcomp(wl_client *c, void *, uint32_t v, uint32_t id) {
    wl_resource *r = wl_resource_create(c, &wl_subcompositor_interface, std::min(v, 1u), id);
    wl_resource_set_implementation(r, &subcomp_impl, nullptr, nullptr);
}

static void bind_comp(wl_client *c, void *, uint32_t v, uint32_t id) {
    wl_resource *r = wl_resource_create(c, &wl_compositor_interface, std::min(v, 6u), id);
    wl_resource_set_implementation(r, &comp_impl, nullptr, nullptr);
}
static void top_set_title(wl_client *, wl_resource *r, const char *t) {
    Client *cl = (Client *)wl_resource_get_user_data(r);
    if (!cl) return;
    cl->title = t ? t : "";
    if (cl->title.find("Xwayland on") != std::string::npos) { cl->minimized = true; cl->decorated = false; return; }
    bool has_native_bar = (
        cl->title.find("Brave") != std::string::npos ||
        cl->title.find("Firefox") != std::string::npos ||
        cl->title.find("Chromium") != std::string::npos ||
        cl->title.find("Chrome") != std::string::npos
    );
    if (!cl->layer_surface) {
        cl->decorated = !has_native_bar;
        if (cl->decorated && cl->y < TOPBAR_H + TITLE_H + 6) cl->y = TOPBAR_H + TITLE_H + 12;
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
static void lshell_get_surf(wl_client *c, wl_resource *, uint32_t id, wl_resource *sres, wl_resource *, uint32_t layer, const char *ns) {
    (void)layer;
    Client *cl = (Client *)wl_resource_get_user_data(sres);
    if (!cl) return;
    int sw = 1920, sh = 1080; SDL_GetWindowSize(g_comp.win, &sw, &sh);
    bool is_bar = (ns && (strstr(ns, "bar") || strstr(ns, "panel") || strstr(ns, "ysway")));
    cl->decorated = !is_bar;
    cl->x = is_bar ? 0 : DESKBAR_W;
    cl->y = 0;
    int bw = is_bar ? sw : (sw - DESKBAR_W);
    int bh = is_bar ? 32 : 420;
    wl_resource *r = wl_resource_create(c, &zwlr_layer_surface_v1_interface, 1, id);
    cl->layer_surface = r;
    wl_resource_set_implementation(r, &lsurf_impl, cl, nullptr);
    zwlr_layer_surface_v1_send_configure(r, wl_display_next_serial(g_comp.display), bw, bh);
    if (!is_bar) focus_client(cl);
}
static const struct zwlr_layer_shell_v1_interface lshell_impl = { lshell_get_surf };

static std::vector<wl_resource*> g_ftm_mgrs;
static void ftm_handle_set_max(wl_client *, wl_resource *) {}
static void ftm_handle_unset_max(wl_client *, wl_resource *) {}
static void ftm_handle_set_min(wl_client *, wl_resource *r) {
    Client *cl = (Client *)wl_resource_get_user_data(r);
    if (cl) { cl->minimized = true; if (g_comp.focused == cl) g_comp.focused = nullptr; }
}
static void ftm_handle_unset_min(wl_client *, wl_resource *r) {
    Client *cl = (Client *)wl_resource_get_user_data(r);
    if (cl) { cl->minimized = false; focus_client(cl); }
}
static void ftm_handle_activate(wl_client *, wl_resource *r, wl_resource *) {
    Client *cl = (Client *)wl_resource_get_user_data(r);
    if (cl) { cl->minimized = false; focus_client(cl); }
}
static void ftm_handle_close(wl_client *, wl_resource *r) {
    Client *cl = (Client *)wl_resource_get_user_data(r);
    if (cl && cl->xdg_toplevel) xdg_toplevel_send_close(cl->xdg_toplevel);
}
static void ftm_handle_set_rect(wl_client *, wl_resource *, wl_resource *, int32_t, int32_t, int32_t, int32_t) {}
static void ftm_handle_destroy(wl_client *, wl_resource *r) { wl_resource_destroy(r); }
static void ftm_handle_set_fs(wl_client *, wl_resource *, wl_resource *) {}
static void ftm_handle_unset_fs(wl_client *, wl_resource *) {}
static const struct zwlr_foreign_toplevel_handle_v1_interface ftm_handle_impl = {
    ftm_handle_set_max, ftm_handle_unset_max, ftm_handle_set_min, ftm_handle_unset_min,
    ftm_handle_activate, ftm_handle_close, ftm_handle_set_rect, ftm_handle_destroy,
    ftm_handle_set_fs, ftm_handle_unset_fs
};
static void ftm_announce_client(wl_resource *mgr, Client *cl) {
    if (!mgr || !cl || cl->layer_surface || !cl->xdg_toplevel) return;
    wl_resource *h = wl_resource_create(wl_resource_get_client(mgr), &zwlr_foreign_toplevel_handle_v1_interface, wl_resource_get_version(mgr), 0);
    wl_resource_set_implementation(h, &ftm_handle_impl, cl, nullptr);
    zwlr_foreign_toplevel_manager_v1_send_toplevel(mgr, h);
    zwlr_foreign_toplevel_handle_v1_send_title(h, cl->title.empty() ? "Window" : cl->title.c_str());
    zwlr_foreign_toplevel_handle_v1_send_app_id(h, cl->title.empty() ? "app" : cl->title.c_str());
    wl_array states; wl_array_init(&states);
    if (cl == g_comp.focused) { uint32_t *p = (uint32_t*)wl_array_add(&states, sizeof(uint32_t)); *p = ZWLR_FOREIGN_TOPLEVEL_HANDLE_V1_STATE_ACTIVATED; }
    if (cl->minimized) { uint32_t *p = (uint32_t*)wl_array_add(&states, sizeof(uint32_t)); *p = ZWLR_FOREIGN_TOPLEVEL_HANDLE_V1_STATE_MINIMIZED; }
    zwlr_foreign_toplevel_handle_v1_send_state(h, &states);
    wl_array_release(&states);
    zwlr_foreign_toplevel_handle_v1_send_done(h);
}
static void ftm_mgr_stop(wl_client *, wl_resource *r) {
    zwlr_foreign_toplevel_manager_v1_send_finished(r);
    wl_resource_destroy(r);
}
static const struct zwlr_foreign_toplevel_manager_v1_interface ftm_mgr_impl = { ftm_mgr_stop };
static void bind_ftm(wl_client *c, void *, uint32_t v, uint32_t id) {
    wl_resource *r = wl_resource_create(c, &zwlr_foreign_toplevel_manager_v1_interface, std::min(v, 3u), id);
    wl_resource_set_implementation(r, &ftm_mgr_impl, nullptr, [](wl_resource *res){
        g_ftm_mgrs.erase(std::remove(g_ftm_mgrs.begin(), g_ftm_mgrs.end(), res), g_ftm_mgrs.end());
    });
    g_ftm_mgrs.push_back(r);
    for (Client *cl : g_comp.clients) ftm_announce_client(r, cl);
}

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
    if (wl_resource_get_version(kr) >= 4) wl_keyboard_send_repeat_info(kr, 30, 400);
    g_kbds[c] = kr;
    if (g_comp.focused && g_comp.focused->surface && wl_resource_get_client(g_comp.focused->surface) == c)
        send_kbd_enter(g_comp.focused);
}
static void seat_touch(wl_client *c, wl_resource *, uint32_t id) { wl_resource_create(c, &wl_touch_interface, 1, id); }
static const struct wl_seat_interface seat_impl = { seat_ptr, seat_kbd, seat_touch, destroy_res };
static void bind_seat(wl_client *c, void *, uint32_t v, uint32_t id) {
    uint32_t ver = std::min(v, 4u);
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

struct AppEntry { std::string name; std::string exec; std::string cat; };
static std::vector<AppEntry> g_apps;
static bool g_apps_loaded = false;
static bool g_apps_open = false;
static char g_app_search[128] = "";
static int g_app_cat = 0;
static int g_app_page = 0;
static const char *APP_CATS[] = { "All A-Z", "Accessories", "Development", "Games", "Graphics", "Internet", "Multimedia", "System" };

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
    std::vector<std::string> stack = dirs;
    while (!stack.empty()) {
        std::string d = stack.back();
        stack.pop_back();
        if (d.empty()) continue;
        DIR *dp = opendir(d.c_str());
        if (!dp) continue;
        struct dirent *de;
        while ((de = readdir(dp)) != nullptr) {
            std::string fn = de->d_name;
            if (fn == "." || fn == "..") continue;
            std::string full = d + "/" + fn;
            struct stat st;
            if (stat(full.c_str(), &st) == 0 && S_ISDIR(st.st_mode)) {
                stack.push_back(full);
                continue;
            }
            if (fn.size() < 9 || fn.substr(fn.size() - 8) != ".desktop") continue;
            std::ifstream in(full);
            std::string line, name, exec, cats;
            bool hidden = false, in_entry = false;
            while (std::getline(in, line)) {
                if (!line.empty() && line.back() == '\r') line.pop_back();
                if (!line.empty() && line[0] == '[') {
                    in_entry = (line == "[Desktop Entry]");
                    continue;
                }
                if (!in_entry) continue;
                if (line.rfind("Name=", 0) == 0 && name.empty()) name = line.substr(5);
                else if (line.rfind("Exec=", 0) == 0 && exec.empty()) {
                    exec = line.substr(5);
                    for (size_t pos = 0; (pos = exec.find('%', pos)) != std::string::npos; ) {
                        if (pos + 1 < exec.size()) exec.erase(pos, 2);
                        else exec.erase(pos, 1);
                    }
                    while (!exec.empty() && (exec.back() == ' ' || exec.back() == '\t')) exec.pop_back();
                    while (!exec.empty() && (exec.front() == ' ' || exec.front() == '\t')) exec.erase(0, 1);
                } else if (line.rfind("Categories=", 0) == 0 && cats.empty()) cats = line.substr(11);
                else if (line == "NoDisplay=true" || line == "Hidden=true") hidden = true;
            }
            if (!hidden && !name.empty() && !exec.empty() && !seen[name]) {
                seen[name] = true;
                std::string bucket = "Accessories";
                if (cats.find("Game") != std::string::npos) bucket = "Games";
                else if (cats.find("Development") != std::string::npos) bucket = "Development";
                else if (cats.find("Graphics") != std::string::npos) bucket = "Graphics";
                else if (cats.find("Network") != std::string::npos || cats.find("WebBrowser") != std::string::npos) bucket = "Internet";
                else if (cats.find("Audio") != std::string::npos || cats.find("Video") != std::string::npos) bucket = "Multimedia";
                else if (cats.find("System") != std::string::npos || cats.find("Settings") != std::string::npos) bucket = "System";
                g_apps.push_back({ name, exec, bucket });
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


struct BarPill { int x, w, kind, idx; std::string label, cmd; Client *client; };
static std::vector<BarPill> g_bar_pills;
static void clear_bar_pills() { g_bar_pills.erase(std::remove_if(g_bar_pills.begin(), g_bar_pills.end(), [](const BarPill &b){ return b.kind == 3; }), g_bar_pills.end()); }
static SDL_Texture *g_bar_tex = nullptr;
static int g_bar_w = 0;

static void get_live_metrics(int &cpu_pct, int &ram_mb, int &wifi_pct, int &bat_pct) {
    static long prev_idle = 0, prev_tot = 0;
    static int c_cpu = 0, c_ram = 0, c_wifi = 0, c_bat = 100;
    static uint32_t last_ms = 0;
    uint32_t now = SDL_GetTicks();
    if (last_ms != 0 && now - last_ms < 1000) { cpu_pct = c_cpu; ram_mb = c_ram; wifi_pct = c_wifi; bat_pct = c_bat; return; }
    last_ms = now;
    if (FILE *f = fopen("/proc/stat", "r")) {
        long u, n, s, id, io, irq, sirq;
        if (fscanf(f, "cpu %ld %ld %ld %ld %ld %ld %ld", &u, &n, &s, &id, &io, &irq, &sirq) == 7) {
            long idle = id + io, tot = u + n + s + idle + irq + sirq;
            if (prev_tot > 0 && tot > prev_tot) c_cpu = (int)(100 * ((tot - prev_tot) - (idle - prev_idle)) / (tot - prev_tot));
            prev_idle = idle; prev_tot = tot;
        }
        fclose(f);
    }
    if (FILE *f = fopen("/proc/meminfo", "r")) {
        long tot = 0, avail = 0; char k[64]; long v;
        while (fscanf(f, "%63s %ld kB", k, &v) == 2) {
            if (!strcmp(k, "MemTotal:")) tot = v;
            else if (!strcmp(k, "MemAvailable:")) { avail = v; break; }
        }
        if (tot > 0) c_ram = (int)((tot - avail) / 1024);
        fclose(f);
    }
    if (FILE *f = fopen("/proc/net/wireless", "r")) {
        char line[256]; int ln = 0;
        while (fgets(line, sizeof(line), f)) {
            if (++ln >= 3) {
                char iface[32]; int st; float lq;
                if (sscanf(line, " %31[^:]: %d %f", iface, &st, &lq) == 3) c_wifi = std::clamp((int)(lq * 100.0f / 70.0f), 0, 100);
            }
        }
        fclose(f);
    }
    if (FILE *f = fopen("/sys/class/power_supply/BAT0/capacity", "r")) {
        int b = 100; if (fscanf(f, "%d", &b) == 1) c_bat = b; fclose(f);
    }
    cpu_pct = c_cpu; ram_mb = c_ram; wifi_pct = c_wifi; bat_pct = c_bat;
}


static void cairo_round_rect(cairo_t *cr, double x, double y, double w, double h, double r) {
    cairo_new_sub_path(cr);
    cairo_arc(cr, x + w - r, y + r, r, -M_PI_2, 0);
    cairo_arc(cr, x + w - r, y + h - r, r, 0, M_PI_2);
    cairo_arc(cr, x + r, y + h - r, r, M_PI_2, M_PI);
    cairo_arc(cr, x + r, y + r, r, M_PI, 3 * M_PI_2);
    cairo_close_path(cr);
}


static int get_spulse_vol(bool &muted) {
    static int cached_v = 85;
    static bool cached_m = false;
    static uint32_t last_ms = 0;
    uint32_t now = SDL_GetTicks();
    if (last_ms != 0 && now - last_ms < 600) { muted = cached_m; return cached_v; }
    last_ms = now;
    if (FILE *fp = popen("sndioctl -n output.level 2>/dev/null || amixer -c 0 get Master 2>/dev/null | grep -o '[0-9]*%' | head -n1 | tr -d '%'", "r")) {
        char buf[64] = {0};
        if (fgets(buf, sizeof(buf), fp)) {
            float val = strtof(buf, nullptr);
            if (val > 0.0f && val <= 1.0f) cached_v = (int)(val * 100.0f + 0.5f);
            else if (val > 1.0f) cached_v = (int)val;
        }
        pclose(fp);
    }
    if (FILE *fp = popen("sndioctl -n output.mute 2>/dev/null", "r")) {
        char buf[16] = {0};
        if (fgets(buf, sizeof(buf), fp)) cached_m = (buf[0] == '1');
        pclose(fp);
    }
    muted = cached_m;
    return cached_v;
}

static int get_spulse_vol_pct(bool &muted) {
    static int v = 50;
    static bool m = false;
    static uint32_t last_cmd = 0;
    uint32_t now = SDL_GetTicks();

    if (FILE *vf = fopen("/tmp/spulsenaudio-vol", "r")) {
        int tv = 0;
        if (fscanf(vf, "%d", &tv) == 1) v = std::clamp(tv, 0, 100);
        fclose(vf);
    } else if (last_cmd == 0 || now - last_cmd > 2000) {
        last_cmd = now;
        if (FILE *fp = popen("PATH=/usr/local/bin:/usr/bin:/bin sndioctl -n output.level 2>/dev/null", "r")) {
            char b[64] = {0};
            if (fgets(b, sizeof(b), fp) && b[0]) {
                float f = strtof(b, nullptr);
                v = (f <= 0.001f) ? 0 : ((f <= 0.58f) ? 1 : std::clamp((int)(std::pow((f - 0.58f) / 0.42f, 1.0 / 0.75) * 100.0 + 0.5), 1, 100));
            }
            pclose(fp);
        }
    }

    m = (v == 0);
    if (FILE *mf = fopen("/tmp/spulsenaudio-muted", "r")) {
        int tm = 0;
        if (fscanf(mf, "%d", &tm) == 1) m = (tm != 0 || v == 0);
        fclose(mf);
    }
    if (FILE *bf = fopen("/tmp/spulsenadio-boost", "r")) {
        int boost = 100;
        if (fscanf(bf, "%d", &boost) == 1 && boost > 100 && v > 0 && !m) v = (v * boost) / 100;
        fclose(bf);
    }
    muted = m;
    return v;
}

static void draw_png_scaled(cairo_t *cr, const char *path, double x, double y, double sz) {
    cairo_surface_t *img = cairo_image_surface_create_from_png(path);
    if (cairo_surface_status(img) == CAIRO_STATUS_SUCCESS) {
        int iw = cairo_image_surface_get_width(img);
        int ih = cairo_image_surface_get_height(img);
        if (iw > 0 && ih > 0) {
            cairo_save(cr);
            cairo_translate(cr, x, y);
            cairo_scale(cr, sz / iw, sz / ih);
            cairo_set_source_surface(cr, img, 0, 0);
            cairo_paint(cr);
            cairo_restore(cr);
        }
    }
    cairo_surface_destroy(img);
}

static void draw_tray_icons(cairo_t *cr, int ix, int wifi_pct, int bat_pct) {
    bool muted = false;
    int vol_pct = get_spulse_vol_pct(muted);
    char buf[32];

    cairo_save(cr);
    cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
    cairo_set_font_size(cr, 11.5);

    /* --- 1. Real CMST Signal Icon (/home/nick/cmst/images/raw_art/nm-signal-*.png) --- */
    cairo_round_rect(cr, ix, 4, 66, TOPBAR_H - 8, 6);
    cairo_set_source_rgba(cr, 0.12, 0.17, 0.27, 0.95);
    cairo_fill_preserve(cr);
    cairo_set_source_rgba(cr, 0.30, 0.45, 0.68, 0.55);
    cairo_set_line_width(cr, 1.0);
    cairo_stroke(cr);

    const char *sig_png = "/home/nick/cmst/images/raw_art/network-offline.png";
    if (wifi_pct >= 80) sig_png = "/home/nick/cmst/images/raw_art/nm-signal-100.png";
    else if (wifi_pct >= 60) sig_png = "/home/nick/cmst/images/raw_art/nm-signal-75.png";
    else if (wifi_pct >= 35) sig_png = "/home/nick/cmst/images/raw_art/nm-signal-50.png";
    else if (wifi_pct > 0) sig_png = "/home/nick/cmst/images/raw_art/nm-signal-25.png";
    draw_png_scaled(cr, sig_png, ix + 5, 6, 20);

    snprintf(buf, sizeof(buf), "%d%%", wifi_pct);
    cairo_set_source_rgb(cr, 0.92, 0.96, 1.0);
    cairo_move_to(cr, ix + 27, 20);
    cairo_show_text(cr, buf);

    /* --- 2. Spulsenadio Volume Speaker Icon + Vol % --- */
    int vx = ix + 72;
    cairo_round_rect(cr, vx, 4, 66, TOPBAR_H - 8, 6);
    cairo_set_source_rgba(cr, 0.12, 0.17, 0.27, 0.95);
    cairo_fill_preserve(cr);
    cairo_set_source_rgba(cr, 0.30, 0.45, 0.68, 0.55);
    cairo_stroke(cr);

    double scx = vx + 11;
    cairo_set_source_rgb(cr, muted ? 0.88 : 0.72, muted ? 0.28 : 0.78, muted ? 0.35 : 0.86);
    cairo_move_to(cr, scx - 5, 13); cairo_line_to(cr, scx - 2, 13);
    cairo_line_to(cr, scx + 3, 9);  cairo_line_to(cr, scx + 3, 23);
    cairo_line_to(cr, scx - 2, 19); cairo_line_to(cr, scx - 5, 19);
    cairo_close_path(cr);
    cairo_fill(cr);
    if (!muted && vol_pct > 0) {
        cairo_set_line_width(cr, 1.8);
        cairo_arc(cr, scx + 4, 16, 3.6, -M_PI * 0.35, M_PI * 0.35);
        cairo_stroke(cr);
        if (vol_pct > 45) {
            cairo_arc(cr, scx + 4, 16, 6.8, -M_PI * 0.35, M_PI * 0.35);
            cairo_stroke(cr);
        }
    }
    cairo_new_path(cr);

    snprintf(buf, sizeof(buf), muted ? "MUTE" : "%d%%", vol_pct);
    cairo_set_source_rgb(cr, 0.92, 0.96, 1.0);
    cairo_move_to(cr, vx + 26, 20);
    cairo_show_text(cr, buf);

    /* --- 3. Battery Gauge Icon + Bat % --- */
    int bx = ix + 144;
    cairo_round_rect(cr, bx, 4, 72, TOPBAR_H - 8, 6);
    cairo_set_source_rgba(cr, 0.12, 0.17, 0.27, 0.95);
    cairo_fill_preserve(cr);
    cairo_set_source_rgba(cr, 0.30, 0.45, 0.68, 0.55);
    cairo_stroke(cr);

    cairo_set_source_rgb(cr, 0.85, 0.90, 0.98);
    cairo_set_line_width(cr, 1.4);
    cairo_rectangle(cr, bx + 7, 10, 20, 12);
    cairo_stroke(cr);
    cairo_rectangle(cr, bx + 27, 13, 2.5, 6);
    cairo_fill(cr);

    int fill_w = std::clamp((bat_pct * 16) / 100, 1, 16);
    if (bat_pct <= 20) cairo_set_source_rgb(cr, 0.95, 0.28, 0.35);
    else if (bat_pct <= 50) cairo_set_source_rgb(cr, 0.96, 0.72, 0.18);
    else cairo_set_source_rgb(cr, 0.22, 0.82, 0.48);
    cairo_rectangle(cr, bx + 9, 12, fill_w, 8);
    cairo_fill(cr);

    snprintf(buf, sizeof(buf), "%d%%", bat_pct);
    cairo_set_source_rgb(cr, 0.92, 0.96, 1.0);
    cairo_move_to(cr, bx + 33, 20);
    cairo_show_text(cr, buf);

    cairo_restore(cr);
}

static void render_cairo_topbar(int ww, int wh) {
    int bar_h = (g_start_open || g_apps_open || g_audio_popup || g_wifi_popup || g_cal_popup) ? wh : TOPBAR_H;
    static int g_bar_h = 0;
    if (!g_bar_tex || g_bar_w != ww || g_bar_h != bar_h) {
        if (g_bar_tex) SDL_DestroyTexture(g_bar_tex);
        g_bar_w = ww; g_bar_h = bar_h;
        g_bar_tex = SDL_CreateTexture(g_comp.ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, ww, bar_h);
        SDL_SetTextureBlendMode(g_bar_tex, SDL_BLENDMODE_BLEND);
    }
    cairo_surface_t *cs = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, ww, bar_h);
    cairo_t *cr = cairo_create(cs);

    cairo_set_operator(cr, CAIRO_OPERATOR_CLEAR);
    cairo_paint(cr);
    cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
    cairo_set_source_rgba(cr, 0.06, 0.08, 0.13, 0.96);
    cairo_rectangle(cr, 0, 0, ww, TOPBAR_H);
    cairo_fill(cr);
    cairo_set_source_rgba(cr, 0.25, 0.35, 0.52, 0.45);
    cairo_rectangle(cr, 0, TOPBAR_H - 1, ww, 1);
    cairo_fill(cr);

    cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
    cairo_set_font_size(cr, 12.0);

    int mx = 0, my = 0;
    SDL_GetMouseState(&mx, &my);
    g_bar_pills.clear();

    struct Pin { const char *lbl; const char *cmd; int kind; };
    Pin pins[] = {
        { "Start",      "", 1 },
        { "Apps",       "", 2 },
        { "Terminal",   "/usr/local/bin/havoc", 0 },
        { "pc-havjaff", "/usr/local/bin/pc-havjaff", 0 }
    };

    int cur_x = 6;
    for (int i = 0; i < 4; ++i) {
        cairo_text_extents_t te;
        cairo_text_extents(cr, pins[i].lbl, &te);
        int pw = (int)te.width + 18;
        bool hov = (my < TOPBAR_H && mx >= cur_x && mx < cur_x + pw);
        bool active = (pins[i].kind == 1 && g_start_open) || (pins[i].kind == 2 && g_apps_open);
        cairo_round_rect(cr, cur_x, 4, pw, TOPBAR_H - 8, 6);
        if (active) cairo_set_source_rgba(cr, 0.18, 0.39, 0.85, 0.95);
        else if (hov) cairo_set_source_rgba(cr, 0.20, 0.27, 0.40, 0.95);
        else cairo_set_source_rgba(cr, 0.12, 0.16, 0.25, 0.90);
        cairo_fill_preserve(cr);
        cairo_set_source_rgba(cr, 0.36, 0.50, 0.72, 0.45);
        cairo_set_line_width(cr, 1.0);
        cairo_stroke(cr);

        cairo_set_source_rgb(cr, 0.93, 0.96, 1.0);
        cairo_move_to(cr, cur_x + 9, 20);
        cairo_show_text(cr, pins[i].lbl);

        g_bar_pills.push_back({ cur_x, pw, pins[i].kind, i, pins[i].lbl, pins[i].cmd, nullptr });
        cur_x += pw + 5;
    }

    int cpu = 0, ram = 0, wifi = 0, bat = 100;
    get_live_metrics(cpu, ram, wifi, bat);
    time_t now = time(nullptr);
    char clk[32];
    strftime(clk, sizeof(clk), "%a %m/%d/%y %H:%M", localtime(&now));
    bool vol_muted = false;
    int vol_pct = get_spulse_vol(vol_muted);
    char right_txt[128];
    bool any_app = false;
    for (Client *ac : g_comp.clients) {
        if (ac && !ac->layer_surface && ac->xdg_toplevel && (ac->tex || ac->minimized)) { any_app = true; break; }
    }
    int disp_ws = any_app ? (g_cur_ws + 1) : 0;
    snprintf(right_txt, sizeof(right_txt), "WS %d/256 | CPU %d%% | RAM %dMB | %s", disp_ws, cpu, ram, clk);

    cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_NORMAL);
    cairo_text_extents_t rte;
    cairo_text_extents(cr, right_txt, &rte);
    int icon_box_w = 220;
    int rx = ww - (int)rte.width - 14;
    int ix = rx - icon_box_w - 8;
    draw_tray_icons(cr, ix, wifi, bat);
    char ws_prefix[32];
    snprintf(ws_prefix, sizeof(ws_prefix), "WS %d/256 | ", disp_ws);
    cairo_text_extents_t wte;
    cairo_text_extents(cr, ws_prefix, &wte);
    int ws_w = (int)wte.width + 6;
    if (my < TOPBAR_H && mx >= rx - 6 && mx < rx + ws_w) {
        cairo_round_rect(cr, rx - 6, 4, ws_w + 4, TOPBAR_H - 8, 6);
        cairo_set_source_rgba(cr, 0.20, 0.27, 0.40, 0.90);
        cairo_fill(cr);
    } else if (my < TOPBAR_H && mx >= rx + ws_w && mx < ww) {
        cairo_round_rect(cr, rx + ws_w, 4, ww - (rx + ws_w) - 4, TOPBAR_H - 8, 6);
        cairo_set_source_rgba(cr, 0.20, 0.27, 0.40, 0.90);
        cairo_fill(cr);
    }
    g_bar_pills.push_back({ rx - 6, ws_w + 6, 7, 0, "WS", "", nullptr });
    g_bar_pills.push_back({ rx + ws_w, ww - (rx + ws_w) + 4, 6, 0, "Calendar", "cal", nullptr });
    g_bar_pills.push_back({ ix, 66, 4, 0, "WiFi", "sh -c 'killall -9 cmst >/dev/null 2>&1 || true; (pgrep -f 'Xwayland :2' >/dev/null 2>&1 || (WAYLAND_DISPLAY=wayland-0 Xwayland :2 -ac -rootless -noreset >/dev/null 2>&1 & sleep 0.25)); env -u WAYLAND_DISPLAY -u SESSION_MANAGER DISPLAY=:2 QT_QPA_PLATFORM=xcb /usr/bin/cmst -d --style fusion", nullptr });
    g_bar_pills.push_back({ ix + 72, 66, 5, 0, "Sound", "sh -c 'pkill -f spulsenadio-gui >/dev/null 2>&1 || true; env GDK_BACKEND=x11 DISPLAY=:2 /home/nick/spulsenadio/spulsenadio-gui'", nullptr });

    cur_x += 6;
    int max_tab_x = ix - 46;
    int total_win = 0, drawn_win = 0;
    for (Client *c : g_comp.clients) {
        if (!c || c->layer_surface || !c->xdg_toplevel || (!c->tex && !c->minimized)) continue;
        total_win++;
    }
    for (Client *c : g_comp.clients) {
        if (!c || c->layer_surface || !c->xdg_toplevel || (!c->tex && !c->minimized)) continue;
        std::string t = c->title.empty() ? "App" : c->title;
        if (t.find("tuw") != std::string::npos || t.find("Tuw") != std::string::npos) t = "Calendar";
        else if (t.find("havoc") != std::string::npos || t.find("nick@") != std::string::npos) t = "Terminal";
        else if (t.find("Brave") != std::string::npos) t = "Brave";
        else if (t.find("spulsenaudio") != std::string::npos) t = "Sound";
        else if (t.find("cmst") != std::string::npos) t = "WiFi";
        if (t.size() > 16) t = t.substr(0, 15) + "...";
        if (c->minimized) t = "_" + t;

        cairo_text_extents_t te;
        cairo_text_extents(cr, t.c_str(), &te);
        int tw = std::clamp((int)te.width + 18, 60, 150);
        if (cur_x + tw > max_tab_x || drawn_win >= 10) break;
        drawn_win++;

        bool is_foc = (c == g_comp.focused && !c->minimized);
        bool hov = (my < TOPBAR_H && mx >= cur_x && mx < cur_x + tw);
        cairo_round_rect(cr, cur_x, 4, tw, TOPBAR_H - 8, 6);
        if (is_foc) cairo_set_source_rgba(cr, 0.16, 0.36, 0.78, 0.92);
        else if (c->minimized) cairo_set_source_rgba(cr, 0.09, 0.11, 0.17, 0.75);
        else if (hov) cairo_set_source_rgba(cr, 0.18, 0.24, 0.36, 0.92);
        else cairo_set_source_rgba(cr, 0.13, 0.17, 0.26, 0.88);
        cairo_fill(cr);

        if (is_foc) {
            cairo_set_source_rgb(cr, 0.38, 0.72, 1.0);
            cairo_rectangle(cr, cur_x + 6, TOPBAR_H - 6, tw - 12, 2);
            cairo_fill(cr);
        }
        cairo_set_source_rgb(cr, c->minimized ? 0.58 : 0.94, c->minimized ? 0.64 : 0.97, c->minimized ? 0.74 : 1.0);
        cairo_move_to(cr, cur_x + 9, 20);
        cairo_show_text(cr, t.c_str());

        g_bar_pills.push_back({ cur_x, tw, 3, 0, t, "", c });
        cur_x += tw + 5;
    }

    if (g_launch_until > SDL_GetTicks() && !g_launch_msg.empty() && cur_x + 150 < max_tab_x) {
        cairo_text_extents_t lte;
        cairo_text_extents(cr, g_launch_msg.c_str(), &lte);
        int lw = std::min((int)lte.width + 20, max_tab_x - cur_x);
        if (lw > 40) {
            cairo_round_rect(cr, cur_x, 4, lw, TOPBAR_H - 8, 6);
            cairo_set_source_rgba(cr, 0.14, 0.48, 0.34, 0.95);
            cairo_fill_preserve(cr);
            cairo_set_source_rgba(cr, 0.35, 0.88, 0.62, 0.75);
            cairo_set_line_width(cr, 1.0);
            cairo_stroke(cr);
            cairo_set_source_rgb(cr, 0.96, 1.0, 0.98);
            cairo_move_to(cr, cur_x + 10, 20);
            cairo_show_text(cr, g_launch_msg.c_str());
            cur_x += lw + 6;
        }
    }

    cairo_set_source_rgb(cr, 0.80, 0.87, 0.96);
    cairo_move_to(cr, rx, 20);
    cairo_show_text(cr, right_txt);


    if (g_start_open) {
        int sx = 6, sy = TOPBAR_H + 4, sw_p = 290, sh_p = 292;
        cairo_round_rect(cr, sx, sy, sw_p, sh_p, 8);
        cairo_set_source_rgba(cr, 0.07, 0.10, 0.16, 0.97);
        cairo_fill_preserve(cr);
        cairo_set_source_rgba(cr, 0.36, 0.55, 0.85, 0.65);
        cairo_set_line_width(cr, 1.2);
        cairo_stroke(cr);

        struct SItem { const char *lbl; const char *cmd; int kind; };
        SItem sitems[] = {
            { "Applications (A-Z)   [Alt+1]", "", 2 },
            { "Terminal (havoc)     [Alt+2]", "/usr/local/bin/havoc", 10 },
            { "FAR2L File Manager   [Alt+3]", "/usr/local/bin/havoc /usr/bin/far2l --tty --mortal", 10 },
            { "Brave Browser        [Alt+4]", "brave-browser-stable", 10 },
            { "pc-havjaff Files     [Alt+5]", "/usr/local/bin/pc-havjaff", 10 },
            { "WiFi Manager (GUI)   [Alt+N]", "sh -c 'killall -9 cmst >/dev/null 2>&1 || true; (pgrep -f 'Xwayland :2' >/dev/null 2>&1 || (WAYLAND_DISPLAY=wayland-0 Xwayland :2 -ac -rootless -noreset >/dev/null 2>&1 & sleep 0.25)); env -u WAYLAND_DISPLAY -u SESSION_MANAGER DISPLAY=:2 QT_QPA_PLATFORM=xcb /usr/bin/cmst -d --style fusion", 10 },
            { "Calendar (lvsk)      [Alt+C]", "/usr/local/bin/lvsk-cal", 10 },
            { "Calculator           [Calc]",  "/usr/local/bin/ysw-calc", 10 },
            { "Restore All Minimized [Alt+R]", "", 11 },
            { "Quit Y-SWAY Compositor",        "", 12 }
        };
        cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
        cairo_set_font_size(cr, 12.0);
        for (int i = 0; i < 10; ++i) {
            int iy = sy + 8 + i * 28;
            bool hov = (mx >= sx + 6 && mx < sx + sw_p - 6 && my >= iy && my < iy + 24);
            cairo_round_rect(cr, sx + 6, iy, sw_p - 12, 24, 5);
            cairo_set_source_rgba(cr, hov ? 0.20 : 0.12, hov ? 0.36 : 0.17, hov ? 0.68 : 0.27, 0.95);
            cairo_fill(cr);
            cairo_set_source_rgb(cr, 0.94, 0.97, 1.0);
            cairo_move_to(cr, sx + 14, iy + 16);
            cairo_show_text(cr, sitems[i].lbl);
            g_bar_pills.push_back({ sx + 6, sw_p - 12, sitems[i].kind, iy, sitems[i].lbl, sitems[i].cmd, nullptr });
        }
    }


    if (g_apps_open) {
        scan_desktop_apps();
        int ax = 10, ay = TOPBAR_H + 4, aw = 560, ah = std::min(wh - TOPBAR_H - 16, 540);
        cairo_round_rect(cr, ax, ay, aw, ah, 8);
        cairo_set_source_rgba(cr, 0.07, 0.10, 0.16, 0.97);
        cairo_fill_preserve(cr);
        cairo_set_source_rgba(cr, 0.36, 0.55, 0.85, 0.65);
        cairo_set_line_width(cr, 1.2);
        cairo_stroke(cr);

        cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
        cairo_set_font_size(cr, 13.0);
        cairo_set_source_rgb(cr, 0.95, 0.98, 1.0);
        cairo_move_to(cr, ax + 14, ay + 24);
        char hdr[192];
        snprintf(hdr, sizeof(hdr), "Applications (A-Z)  [Type to search: %s_]", g_app_search);
        cairo_show_text(cr, hdr);

        cairo_round_rect(cr, ax + aw - 74, ay + 6, 64, 24, 5);
        cairo_set_source_rgba(cr, 0.72, 0.18, 0.28, 0.92);
        cairo_fill(cr);
        cairo_set_source_rgb(cr, 1.0, 1.0, 1.0);
        cairo_move_to(cr, ax + aw - 58, ay + 22);
        cairo_show_text(cr, "Close");
        g_bar_pills.push_back({ ax + aw - 74, 64, 15, ay + 6, "Close", "", nullptr });

        cairo_set_font_size(cr, 12.0);
        for (int ci = 0; ci < 8; ++ci) {
            int cy = ay + 40 + ci * 30;
            bool sel = (g_app_cat == ci);
            bool hov = (mx >= ax + 10 && mx < ax + 150 && my >= cy && my < cy + 26);
            cairo_round_rect(cr, ax + 10, cy, 140, 26, 5);
            if (sel) cairo_set_source_rgba(cr, 0.18, 0.40, 0.85, 0.95);
            else if (hov) cairo_set_source_rgba(cr, 0.20, 0.28, 0.42, 0.95);
            else cairo_set_source_rgba(cr, 0.12, 0.16, 0.25, 0.90);
            cairo_fill(cr);
            cairo_set_source_rgb(cr, 0.93, 0.96, 1.0);
            cairo_move_to(cr, ax + 18, cy + 17);
            cairo_show_text(cr, APP_CATS[ci]);
            g_bar_pills.push_back({ ax + 10, 140, 13, cy, std::to_string(ci), "", nullptr });
        }

        std::vector<const AppEntry*> filtered;
        for (const auto &app : g_apps) {
            if (g_app_cat > 0 && app.cat != APP_CATS[g_app_cat]) continue;
            if (!icontains(app.name, g_app_search) && !icontains(app.exec, g_app_search)) continue;
            filtered.push_back(&app);
        }
        int per_page = std::max(8, (ah - 82) / 28);
        int total_pages = std::max(1, ((int)filtered.size() + per_page - 1) / per_page);
        if (g_app_page >= total_pages) g_app_page = total_pages - 1;
        if (g_app_page < 0) g_app_page = 0;

        int start_idx = g_app_page * per_page;
        int end_idx = std::min((int)filtered.size(), start_idx + per_page);
        for (int i = start_idx; i < end_idx; ++i) {
            int row = i - start_idx;
            int ry = ay + 40 + row * 28;
            bool hov = (mx >= ax + 160 && mx < ax + aw - 12 && my >= ry && my < ry + 24);
            cairo_round_rect(cr, ax + 160, ry, aw - 172, 24, 5);
            cairo_set_source_rgba(cr, hov ? 0.20 : 0.12, hov ? 0.35 : 0.17, hov ? 0.65 : 0.26, 0.92);
            cairo_fill(cr);
            cairo_set_source_rgb(cr, 0.95, 0.98, 1.0);
            cairo_move_to(cr, ax + 170, ry + 16);
            std::string nm = filtered[i]->name;
            if (nm.size() > 42) nm = nm.substr(0, 41) + "...";
            cairo_show_text(cr, nm.c_str());
            g_bar_pills.push_back({ ax + 160, aw - 172, 10, ry, filtered[i]->name, filtered[i]->exec, nullptr });
        }

        int py = ay + ah - 34;
        cairo_round_rect(cr, ax + 160, py, 84, 24, 5);
        cairo_set_source_rgba(cr, 0.15, 0.22, 0.35, 0.95);
        cairo_fill(cr);
        cairo_set_source_rgb(cr, 0.93, 0.96, 1.0);
        cairo_move_to(cr, ax + 178, py + 16);
        cairo_show_text(cr, "< Prev");
        g_bar_pills.push_back({ ax + 160, 84, 14, py, "prev", "", nullptr });

        char pinfo[64];
        snprintf(pinfo, sizeof(pinfo), "Page %d / %d (%d apps)", g_app_page + 1, total_pages, (int)filtered.size());
        cairo_move_to(cr, ax + 260, py + 16);
        cairo_show_text(cr, pinfo);

        cairo_round_rect(cr, ax + aw - 96, py, 84, 24, 5);
        cairo_set_source_rgba(cr, 0.15, 0.22, 0.35, 0.95);
        cairo_fill(cr);
        cairo_set_source_rgb(cr, 0.93, 0.96, 1.0);
        cairo_move_to(cr, ax + aw - 76, py + 16);
        cairo_show_text(cr, "Next >");
        g_bar_pills.push_back({ ax + aw - 96, 84, 14, py, "next", "", nullptr });
    }

    /* --- Native C++ Sound Popup (spulsenaudio) --- */
    if (g_audio_popup) {
        bool amuted = false;
        int avol = get_spulse_vol_pct(amuted);
        int px = std::max(10, ww - 360), py = TOPBAR_H + 4, pw = 310, ph = 168;
        cairo_round_rect(cr, px, py, pw, ph, 8);
        cairo_set_source_rgba(cr, 0.07, 0.10, 0.16, 0.97);
        cairo_fill_preserve(cr);
        cairo_set_source_rgba(cr, 0.36, 0.55, 0.85, 0.65);
        cairo_set_line_width(cr, 1.2);
        cairo_stroke(cr);

        cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
        cairo_set_font_size(cr, 12.5);
        cairo_set_source_rgb(cr, 0.95, 0.98, 1.0);
        char title[64];
        snprintf(title, sizeof(title), "Sound (spulsenaudio) — %s", amuted ? "MUTED" : (std::to_string(avol) + "%").c_str());
        cairo_move_to(cr, px + 12, py + 22);
        cairo_show_text(cr, title);

        int sx = px + 14, sy = py + 36, sw_bar = pw - 28, sh_bar = 18;
        cairo_round_rect(cr, sx, sy, sw_bar, sh_bar, 6);
        cairo_set_source_rgba(cr, 0.15, 0.21, 0.32, 0.95);
        cairo_fill(cr);
        int fill_px = (sw_bar * std::clamp(avol, 0, 100)) / 100;
        if (fill_px > 0) {
            cairo_round_rect(cr, sx, sy, fill_px, sh_bar, 6);
            cairo_set_source_rgb(cr, amuted ? 0.75 : 0.22, amuted ? 0.25 : 0.62, amuted ? 0.32 : 0.96);
            cairo_fill(cr);
        }
        g_bar_pills.push_back({ sx, sw_bar, 20, sy, "vol_slider", "", nullptr });

        const char *qlabels[5] = { "0%", "50%", "100%", "Mute Vol", "Mute Mic" };
        int qx = px + 12, qy = py + 66;
        cairo_set_font_size(cr, 11.5);
        for (int i = 0; i < 5; ++i) {
            int qw = (i < 3) ? 44 : 68;
            cairo_round_rect(cr, qx, qy, qw, 26, 5);
            cairo_set_source_rgba(cr, 0.14, 0.20, 0.32, 0.95);
            cairo_fill(cr);
            cairo_set_source_rgb(cr, 0.94, 0.97, 1.0);
            cairo_move_to(cr, qx + 8, qy + 17);
            cairo_show_text(cr, qlabels[i]);
            g_bar_pills.push_back({ qx, qw, 21 + i, qy, qlabels[i], "", nullptr });
            qx += qw + 5;
        }

        int fx = px + 12, fy = py + 104, fw = pw - 24, fh = 28;
        cairo_round_rect(cr, fx, fy, fw, fh, 6);
        cairo_set_source_rgba(cr, 0.18, 0.39, 0.85, 0.95);
        cairo_fill(cr);
        cairo_set_source_rgb(cr, 1.0, 1.0, 1.0);
        cairo_move_to(cr, fx + 18, fy + 18);
        cairo_show_text(cr, "Open Full Audio App (/usr/local/bin/spulsenaudio-gui)");
        g_bar_pills.push_back({ fx, fw, 26, fy, "open_spulse", "", nullptr });

        cairo_round_rect(cr, px + 12, py + 138, pw - 24, 22, 5);
        cairo_set_source_rgba(cr, 0.20, 0.25, 0.35, 0.9);
        cairo_fill(cr);
        cairo_set_source_rgb(cr, 0.85, 0.90, 0.98);
        cairo_move_to(cr, px + 132, py + 153);
        cairo_show_text(cr, "Close");
        g_bar_pills.push_back({ px + 12, pw - 24, 27, py + 138, "close_audio", "", nullptr });
    }

    /* --- Native C++ CMST WiFi Manager Panel --- */
    if (g_wifi_popup) {
        cpp_refresh_wifi_nets(false);
        int rows = std::max(1, (int)g_wifi_nets.size());
        int px = std::max(10, ww - 460), py = TOPBAR_H + 4, pw = 360, ph = 172 + rows * 28;
        cairo_round_rect(cr, px, py, pw, ph, 8);
        cairo_set_source_rgba(cr, 0.07, 0.10, 0.16, 0.98);
        cairo_fill_preserve(cr);
        cairo_set_source_rgba(cr, 0.36, 0.55, 0.85, 0.70);
        cairo_set_line_width(cr, 1.2);
        cairo_stroke(cr);

        cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
        cairo_set_font_size(cr, 12.5);
        cairo_set_source_rgb(cr, 0.95, 0.98, 1.0);
        cairo_move_to(cr, px + 12, py + 22);
        cairo_show_text(cr, "ConnMan WiFi Manager (Native C++)");

        cairo_set_font_size(cr, 11.0);
        cairo_round_rect(cr, px + pw - 118, py + 7, 52, 20, 4);
        cairo_set_source_rgba(cr, 0.18, 0.39, 0.85, 0.95);
        cairo_fill(cr);
        cairo_set_source_rgb(cr, 1.0, 1.0, 1.0);
        cairo_move_to(cr, px + pw - 106, py + 21);
        cairo_show_text(cr, "Scan");
        g_bar_pills.push_back({ px + pw - 118, 52, 32, py + 7, "scan", "", nullptr });

        cairo_round_rect(cr, px + pw - 60, py + 7, 50, 20, 4);
        cairo_set_source_rgba(cr, 0.68, 0.20, 0.28, 0.95);
        cairo_fill(cr);
        cairo_set_source_rgb(cr, 1.0, 1.0, 1.0);
        cairo_move_to(cr, px + pw - 50, py + 21);
        cairo_show_text(cr, "Close");
        g_bar_pills.push_back({ px + pw - 60, 50, 27, py + 7, "close", "", nullptr });

        cairo_set_source_rgb(cr, 0.65, 0.82, 0.98);
        cairo_move_to(cr, px + 12, py + 40);
        cairo_show_text(cr, g_wifi_status_line.c_str());

        cairo_set_font_size(cr, 11.5);
        if (g_wifi_nets.empty()) {
            cairo_set_source_rgb(cr, 0.72, 0.78, 0.88);
            cairo_move_to(cr, px + 14, py + 66);
            cairo_show_text(cr, "Click Scan to refresh WiFi networks...");
        } else {
            for (int i = 0; i < (int)g_wifi_nets.size(); ++i) {
                int ry = py + 50 + i * 28;
                bool sel = (g_wifi_sel_idx == i);
                bool online = !g_wifi_nets[i].state.empty();
                cairo_round_rect(cr, px + 10, ry, pw - 20, 24, 5);
                if (sel) cairo_set_source_rgba(cr, 0.20, 0.42, 0.85, 0.95);
                else if (online) cairo_set_source_rgba(cr, 0.12, 0.32, 0.26, 0.95);
                else cairo_set_source_rgba(cr, 0.13, 0.18, 0.28, 0.95);
                cairo_fill(cr);

                cairo_set_source_rgb(cr, 0.95, 0.98, 1.0);
                cairo_move_to(cr, px + 18, ry + 16);
                char nbuf[64];
                snprintf(nbuf, sizeof(nbuf), "%s%s", g_wifi_nets[i].name.c_str(), online ? (" [" + g_wifi_nets[i].state + "]").c_str() : "");
                cairo_show_text(cr, nbuf);
                g_bar_pills.push_back({ px + 10, pw - 20, 30, ry, std::to_string(i), g_wifi_nets[i].id, nullptr });
            }
        }
        int iy = py + ph - 92;
        cairo_set_source_rgb(cr, 0.80, 0.86, 0.96);
        cairo_move_to(cr, px + 12, iy - 4);
        const char *sel_lbl = (g_wifi_sel_idx >= 0 && g_wifi_sel_idx < (int)g_wifi_nets.size())
            ? g_wifi_nets[g_wifi_sel_idx].name.c_str() : "Select a network above, then type password:";
        cairo_show_text(cr, sel_lbl);

        cairo_round_rect(cr, px + 10, iy + 2, pw - 20, 26, 5);
        cairo_set_source_rgba(cr, 0.11, 0.15, 0.23, 0.98);
        cairo_fill_preserve(cr);
        cairo_set_source_rgba(cr, 0.35, 0.58, 0.95, 0.8);
        cairo_stroke(cr);

        std::string mask(g_wifi_pass.size(), '*');
        cairo_set_source_rgb(cr, 0.95, 0.98, 1.0);
        cairo_move_to(cr, px + 18, iy + 19);
        cairo_show_text(cr, g_wifi_pass.empty() ? "Type WiFi password (if needed)..." : (mask + "|").c_str());

        int by = py + ph - 54;
        cairo_round_rect(cr, px + 10, by, (pw - 26) / 2, 26, 6);
        cairo_set_source_rgba(cr, 0.16, 0.56, 0.36, 0.95);
        cairo_fill(cr);
        cairo_set_source_rgb(cr, 1.0, 1.0, 1.0);
        cairo_move_to(cr, px + 48, by + 17);
        cairo_show_text(cr, "Connect");
        g_bar_pills.push_back({ px + 10, (pw - 26) / 2, 33, by, "connect", "", nullptr });

        cairo_round_rect(cr, px + 16 + (pw - 26) / 2, by, (pw - 26) / 2, 26, 6);
        cairo_set_source_rgba(cr, 0.55, 0.22, 0.28, 0.95);
        cairo_fill(cr);
        cairo_set_source_rgb(cr, 1.0, 1.0, 1.0);
        cairo_move_to(cr, px + 44 + (pw - 26) / 2, by + 17);
        cairo_show_text(cr, "Disconnect");
        g_bar_pills.push_back({ px + 16 + (pw - 26) / 2, (pw - 26) / 2, 34, by, "disconnect", "", nullptr });

        cairo_round_rect(cr, px + 10, py + ph - 24, pw - 20, 20, 5);
        cairo_set_source_rgba(cr, 0.18, 0.39, 0.85, 0.95);
        cairo_fill(cr);
        cairo_set_source_rgb(cr, 1.0, 1.0, 1.0);
        cairo_set_font_size(cr, 11.0);
        cairo_move_to(cr, px + 56, py + ph - 10);
        cairo_show_text(cr, "Open Real CMST GUI (/usr/bin/cmst)");
        g_bar_pills.push_back({ px + 10, pw - 20, 35, py + ph - 24, "open_cmst", "", nullptr });
    }

    /* --- Native C++ Monthly Calendar Popup --- */
    if (g_cal_popup) {
        time_t now_t = time(nullptr);
        struct tm cur_tm = *localtime(&now_t);
        int today_y = cur_tm.tm_year + 1900, today_m = cur_tm.tm_mon + 1, today_d = cur_tm.tm_mday;
        if (g_cal_year == 0 || g_cal_month == 0) { g_cal_year = today_y; g_cal_month = today_m; }

        struct tm first_tm = {};
        first_tm.tm_year = g_cal_year - 1900;
        first_tm.tm_mon = g_cal_month - 1;
        first_tm.tm_mday = 1;
        mktime(&first_tm);
        int start_wday = first_tm.tm_wday;
        int mdays[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
        if ((g_cal_year % 4 == 0 && g_cal_year % 100 != 0) || (g_cal_year % 400 == 0)) mdays[1] = 29;
        int days_in_m = mdays[g_cal_month - 1];
        const char *mnames[12] = { "January","February","March","April","May","June","July","August","September","October","November","December" };

        int px = std::max(10, ww - 310), py = TOPBAR_H + 4, pw = 296, ph = 266;
        cairo_round_rect(cr, px, py, pw, ph, 8);
        cairo_set_source_rgba(cr, 0.07, 0.10, 0.16, 0.98);
        cairo_fill_preserve(cr);
        cairo_set_source_rgba(cr, 0.36, 0.55, 0.85, 0.70);
        cairo_set_line_width(cr, 1.2);
        cairo_stroke(cr);

        /* Header: < Month YYYY > */
        cairo_round_rect(cr, px + 10, py + 8, 28, 22, 4);
        cairo_set_source_rgba(cr, 0.15, 0.22, 0.35, 0.95);
        cairo_fill(cr);
        cairo_set_source_rgb(cr, 0.95, 0.98, 1.0);
        cairo_move_to(cr, px + 20, py + 23);
        cairo_show_text(cr, "<");
        g_bar_pills.push_back({ px + 10, 28, 40, py + 8, "prev_m", "", nullptr });

        char hdr[48];
        snprintf(hdr, sizeof(hdr), "%s %d", mnames[g_cal_month - 1], g_cal_year);
        cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
        cairo_set_font_size(cr, 13.0);
        cairo_move_to(cr, px + 88, py + 24);
        cairo_show_text(cr, hdr);

        cairo_round_rect(cr, px + pw - 38, py + 8, 28, 22, 4);
        cairo_set_source_rgba(cr, 0.15, 0.22, 0.35, 0.95);
        cairo_fill(cr);
        cairo_set_source_rgb(cr, 0.95, 0.98, 1.0);
        cairo_move_to(cr, px + pw - 28, py + 23);
        cairo_show_text(cr, ">");
        g_bar_pills.push_back({ px + pw - 38, 28, 41, py + 8, "next_m", "", nullptr });

        /* Weekday headers */
        const char *wdays[7] = { "Su", "Mo", "Tu", "We", "Th", "Fr", "Sa" };
        cairo_set_font_size(cr, 11.0);
        cairo_set_source_rgb(cr, 0.62, 0.76, 0.96);
        for (int c = 0; c < 7; ++c) {
            cairo_move_to(cr, px + 18 + c * 39, py + 48);
            cairo_show_text(cr, wdays[c]);
        }

        /* Day grid */
        int row = 0, col = start_wday;
        for (int d = 1; d <= days_in_m; ++d) {
            int dx = px + 12 + col * 39;
            int dy = py + 56 + row * 26;
            bool is_today = (g_cal_year == today_y && g_cal_month == today_m && d == today_d);
            if (is_today) {
                cairo_round_rect(cr, dx, dy, 32, 22, 5);
                cairo_set_source_rgba(cr, 0.18, 0.45, 0.92, 0.95);
                cairo_fill(cr);
            }
            cairo_set_source_rgb(cr, is_today ? 1.0 : 0.90, is_today ? 1.0 : 0.94, is_today ? 1.0 : 0.99);
            char dbuf[16];
            snprintf(dbuf, sizeof(dbuf), "%2d", d);
            cairo_move_to(cr, dx + 8, dy + 15);
            cairo_show_text(cr, dbuf);
            if (++col >= 7) { col = 0; row++; }
        }

        /* Bottom buttons: Open Full Calendar + Close */
        int by = py + ph - 32;
        cairo_round_rect(cr, px + 10, by, pw - 82, 24, 5);
        cairo_set_source_rgba(cr, 0.18, 0.39, 0.85, 0.95);
        cairo_fill(cr);
        cairo_set_source_rgb(cr, 1.0, 1.0, 1.0);
        cairo_move_to(cr, px + 24, by + 16);
        cairo_show_text(cr, "Open Interactive Calendar");
        g_bar_pills.push_back({ px + 10, pw - 82, 42, by, "open_cal", "", nullptr });

        cairo_round_rect(cr, px + pw - 66, by, 56, 24, 5);
        cairo_set_source_rgba(cr, 0.55, 0.22, 0.28, 0.95);
        cairo_fill(cr);
        cairo_set_source_rgb(cr, 1.0, 1.0, 1.0);
        cairo_move_to(cr, px + pw - 53, by + 16);
        cairo_show_text(cr, "Close");
        g_bar_pills.push_back({ px + pw - 66, 56, 27, by, "close_cal", "", nullptr });
    }

    cairo_surface_flush(cs);
    SDL_UpdateTexture(g_bar_tex, nullptr, cairo_image_surface_get_data(cs), cairo_image_surface_get_stride(cs));
    SDL_Rect dst = { 0, 0, ww, bar_h };
    SDL_RenderCopy(g_comp.ren, g_bar_tex, nullptr, &dst);
    cairo_destroy(cr);
    cairo_surface_destroy(cs);
}

static void update_microui_ui(int ww, int wh) {
    mu_begin(&g_mu);

    if (g_apps_open) {
        scan_desktop_apps();
        int aw = 560, ah = wh - PANEL_H - 48;
        if (mu_begin_window_ex(&g_mu, "Applications (A-Z)", mu_rect(10, TOPBAR_H + 4, aw, wh - TOPBAR_H - 14), MU_OPT_NORESIZE)) {
            mu_layout_row(&g_mu, 3, (int[]){ 54, -64, -1 }, 26);
            mu_label(&g_mu, "Search:");
            if (mu_textbox(&g_mu, g_app_search, sizeof(g_app_search)) & MU_RES_CHANGE) g_app_page = 0;
            if (mu_button(&g_mu, "Close")) g_apps_open = false;

            std::vector<const AppEntry*> filtered;
            for (const auto &app : g_apps) {
                if (g_app_cat > 0 && app.cat != APP_CATS[g_app_cat]) continue;
                if (!icontains(app.name, g_app_search) && !icontains(app.exec, g_app_search)) continue;
                filtered.push_back(&app);
            }
            int per_page = std::max(8, (ah - 82) / 28);
            int total_pages = std::max(1, ((int)filtered.size() + per_page - 1) / per_page);
            if (g_app_page >= total_pages) g_app_page = total_pages - 1;
            if (g_app_page < 0) g_app_page = 0;

            mu_layout_row(&g_mu, 2, (int[]){ 145, -1 }, ah - 76);

            mu_begin_panel(&g_mu, "AppCats");
            mu_layout_row(&g_mu, 1, (int[]){ -1 }, 26);
            for (int ci = 0; ci < 8; ++ci) {
                char clbl[48];
                snprintf(clbl, sizeof(clbl), "%s%s", (g_app_cat == ci) ? "> " : "  ", APP_CATS[ci]);
                if (mu_button(&g_mu, clbl)) { g_app_cat = ci; g_app_page = 0; }
            }
            mu_end_panel(&g_mu);

            mu_begin_panel(&g_mu, "AppList");
            mu_layout_row(&g_mu, 1, (int[]){ -1 }, 24);
            int start_idx = g_app_page * per_page;
            int end_idx = std::min((int)filtered.size(), start_idx + per_page);
            for (int i = start_idx; i < end_idx; ++i) {
                if (mu_button(&g_mu, filtered[i]->name.c_str())) {
                    g_apps_open = false;
                    launch_app(filtered[i]->exec.c_str());
                }
            }
            mu_end_panel(&g_mu);

            char pinfo[64];
            snprintf(pinfo, sizeof(pinfo), "Page %d / %d  (%d apps)", g_app_page + 1, total_pages, (int)filtered.size());
            mu_layout_row(&g_mu, 3, (int[]){ 90, -95, -1 }, 24);
            if (mu_button(&g_mu, "< Prev") && g_app_page > 0) g_app_page--;
            mu_label(&g_mu, pinfo);
            if (mu_button(&g_mu, "Next >") && g_app_page + 1 < total_pages) g_app_page++;

            mu_end_window(&g_mu);
        }
    }

    if (g_start_open) {
        if (mu_begin_window_ex(&g_mu, "Y-SWAY Menu & Shortcuts", mu_rect(6, TOPBAR_H + 4, 290, 260),
                               MU_OPT_NORESIZE | MU_OPT_NOSCROLL)) {
            mu_layout_row(&g_mu, 1, (int[]){ -1 }, 24);
            if (mu_button(&g_mu, "Installed Apps List  [Alt+1 / Super+D]")) { g_start_open = false; scan_desktop_apps(); g_apps_open = true; }
            if (mu_button(&g_mu, "Terminal (stwl)      [Alt+2 / Ctrl+Alt+T]")) { g_start_open = false; launch_app("/usr/local/bin/havoc"); }
            if (mu_button(&g_mu, "FAR2L File Manager   [Alt+3 / Ctrl+Alt+F]")) { g_start_open = false; launch_app("/usr/local/bin/havoc /usr/bin/far2l --tty --mortal"); }
            if (mu_button(&g_mu, "Brave Browser        [Alt+4 / Ctrl+Alt+B]")) { g_start_open = false; launch_app("brave-browser-stable"); }
            if (mu_button(&g_mu, "WiFi Manager (cnmnstd-st --gui) [Alt+N]")) { g_start_open = false; launch_app("sh -c 'killall -9 cmst >/dev/null 2>&1 || true; (pgrep -f 'Xwayland :2' >/dev/null 2>&1 || (WAYLAND_DISPLAY=wayland-0 Xwayland :2 -ac -rootless -noreset >/dev/null 2>&1 & sleep 0.25)); env -u WAYLAND_DISPLAY -u SESSION_MANAGER DISPLAY=:2 QT_QPA_PLATFORM=xcb /usr/bin/cmst -d --style fusion"); }
            if (mu_button(&g_mu, "Calendar (lvsk-calendar)     [Alt+C]")) { g_start_open = false; launch_app("sh -c 'cd /home/nick/repo/tuw/build && env -u DISPLAY GDK_BACKEND=wayland WAYLAND_DISPLAY=wayland-0 /usr/local/bin/tuw-cal'"); }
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
    render_cairo_topbar(ww, wh);
}


static void render_software_cursor() {
    int mx = 0, my = 0;
    SDL_GetMouseState(&mx, &my);
    static SDL_Texture *cur_tex = nullptr;
    if (!cur_tex) {
        cairo_surface_t *cs = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 24, 24);
        cairo_t *cr = cairo_create(cs);
        cairo_set_operator(cr, CAIRO_OPERATOR_CLEAR);
        cairo_paint(cr);
        cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
        cairo_move_to(cr, 2, 2);
        cairo_line_to(cr, 2, 19);
        cairo_line_to(cr, 6.5, 14.5);
        cairo_line_to(cr, 10, 21);
        cairo_line_to(cr, 12.5, 19.8);
        cairo_line_to(cr, 9, 13.5);
        cairo_line_to(cr, 15, 13.5);
        cairo_close_path(cr);
        cairo_set_source_rgb(cr, 0.98, 0.99, 1.0);
        cairo_fill_preserve(cr);
        cairo_set_source_rgb(cr, 0.05, 0.08, 0.14);
        cairo_set_line_width(cr, 1.5);
        cairo_stroke(cr);
        cairo_surface_flush(cs);
        cur_tex = SDL_CreateTexture(g_comp.ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, 24, 24);
        SDL_SetTextureBlendMode(cur_tex, SDL_BLENDMODE_BLEND);
        SDL_UpdateTexture(cur_tex, nullptr, cairo_image_surface_get_data(cs), cairo_image_surface_get_stride(cs));
        cairo_destroy(cr);
        cairo_surface_destroy(cs);
    }
    if (cur_tex) {
        SDL_Rect dst = { mx - 2, my - 2, 24, 24 };
        SDL_RenderCopy(g_comp.ren, cur_tex, nullptr, &dst);
    }
}

static bool is_term_or_files(Client *c) {
    if (!c || c->layer_surface) return false;
    if (c->title.find("havoc") != std::string::npos ||
        c->title.find("pc-havjaff") != std::string::npos ||
        c->title.find("nick@") != std::string::npos) return true;
    if (c->surface) {
        pid_t pid = 0;
        wl_client_get_credentials(wl_resource_get_client(c->surface), &pid, nullptr, nullptr);
        if (pid > 0) {
            char path[64], comm[128] = {0};
            snprintf(path, sizeof(path), "/proc/%d/comm", (int)pid);
            if (FILE *fp = fopen(path, "r")) {
                if (fgets(comm, sizeof(comm), fp)) {
                    if (strstr(comm, "havoc") || strstr(comm, "pc-havjaff")) { fclose(fp); return true; }
                }
                fclose(fp);
            }
        }
    }
    return false;
}

static void sync_ws_with_apps(Client *newly_mapped) {
    if (newly_mapped && !newly_mapped->layer_surface) {
        bool occupied = false;
        for (Client *other : g_comp.clients) {
            if (other && other != newly_mapped && other->tex && !other->minimized &&
                !other->layer_surface && other->xdg_toplevel && other->ws == g_cur_ws) {
                occupied = true;
                break;
            }
        }
        if (occupied) {
            for (int w = 0; w < 256; ++w) {
                int cand = (g_cur_ws + 1 + w) % 256;
                bool used = false;
                for (Client *other : g_comp.clients) {
                    if (other && other != newly_mapped && other->tex &&
                        !other->layer_surface && other->xdg_toplevel && other->ws == cand) {
                        used = true;
                        break;
                    }
                }
                if (!used) { g_cur_ws = cand; break; }
            }
        }
        newly_mapped->ws = g_cur_ws;
        return;
    }
    if (g_comp.focused && g_comp.focused->tex && !g_comp.focused->minimized && !g_comp.focused->layer_surface) {
        g_cur_ws = g_comp.focused->ws;
        return;
    }
    for (int i = (int)g_comp.clients.size() - 1; i >= 0; --i) {
        Client *c = g_comp.clients[i];
        if (c && c->tex && !c->minimized && !c->layer_surface && c->xdg_toplevel) {
            g_cur_ws = c->ws;
            return;
        }
    }
    g_cur_ws = 0;
}

static void force_close_client(Client *c) {
    if (!c) return;
    if (g_comp.focused == c) { g_comp.focused = nullptr; sync_ws_with_apps(nullptr); }
    force_close_client(c);
    if (c->surface) {
        pid_t pid = 0;
        wl_client_get_credentials(wl_resource_get_client(c->surface), &pid, nullptr, nullptr);
        if (pid > 1 && pid != getpid()) {
            char cmd[128];
            snprintf(cmd, sizeof(cmd), "(sleep 0.12 && kill -TERM %d 2>/dev/null) &", (int)pid);
            if (system(cmd) < 0) {}
        }
    }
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
        if (c->minimized || !c->tex || c->w <= 0 || c->h <= 0 || (!c->layer_surface && !c->sticky && c->ws != g_cur_ws)) continue;

        if (!c->layer_surface) {
            c->decorated = is_term_or_files(c);
            bool act = (c == g_comp.focused);
            int vis_h = c->shaded ? 0 : c->h;
            if (c->decorated) {
                /* Sleek dark-slate titlebar with Min (_), Max ([]), Close (X) for apps without their own bar */
                SDL_SetRenderDrawColor(g_comp.ren, act ? 30 : 20, act ? 41 : 27, act ? 59 : 39, 255);
                SDL_Rect bar = { c->x, c->y - TITLE_H, c->w, TITLE_H };
                SDL_RenderFillRect(g_comp.ren, &bar);

                SDL_SetRenderDrawColor(g_comp.ren, act ? 56 : 51, act ? 189 : 65, act ? 248 : 85, 255);
                SDL_Rect line = { c->x, c->y - 1, c->w, 1 };
                SDL_RenderFillRect(g_comp.ren, &line);

                /* Min button (_) */
                SDL_SetRenderDrawColor(g_comp.ren, 51, 65, 85, 255);
                SDL_Rect bmin = { c->x + c->w - 68, c->y - TITLE_H + 4, 18, 18 };
                SDL_RenderFillRect(g_comp.ren, &bmin);
                SDL_SetRenderDrawColor(g_comp.ren, 226, 232, 240, 255);
                SDL_Rect gmin = { bmin.x + 5, bmin.y + 12, 8, 2 };
                SDL_RenderFillRect(g_comp.ren, &gmin);

                /* Max button ([]) */
                SDL_SetRenderDrawColor(g_comp.ren, 51, 65, 85, 255);
                SDL_Rect bmax = { c->x + c->w - 46, c->y - TITLE_H + 4, 18, 18 };
                SDL_RenderFillRect(g_comp.ren, &bmax);
                SDL_SetRenderDrawColor(g_comp.ren, 226, 232, 240, 255);
                SDL_Rect gmax = { bmax.x + 5, bmax.y + 5, 8, 8 };
                SDL_RenderDrawRect(g_comp.ren, &gmax);

                /* Close button (X) */
                SDL_SetRenderDrawColor(g_comp.ren, 185, 28, 28, 255);
                SDL_Rect bcls = { c->x + c->w - 24, c->y - TITLE_H + 4, 18, 18 };
                SDL_RenderFillRect(g_comp.ren, &bcls);
                SDL_SetRenderDrawColor(g_comp.ren, 248, 250, 252, 255);
                SDL_RenderDrawLine(g_comp.ren, bcls.x + 5, bcls.y + 5, bcls.x + 12, bcls.y + 12);
                SDL_RenderDrawLine(g_comp.ren, bcls.x + 12, bcls.y + 5, bcls.x + 5, bcls.y + 12);
            }
            if (vis_h > 0) {
                SDL_Rect src_r = { 0, 0, c->w, vis_h };
                SDL_Rect dst = { c->x, c->y, c->w, vis_h };
                SDL_RenderCopy(g_comp.ren, c->tex, &src_r, &dst);
            }
            /* Subtle dark-slate 1px frame (no neon green box) */
            SDL_SetRenderDrawColor(g_comp.ren, act ? 71 : 30, act ? 85 : 41, act ? 105 : 59, 255);
            int top_y = c->decorated ? (c->y - TITLE_H) : c->y;
            SDL_Rect brd = { c->x - 1, top_y - 1, c->w + 2, (c->y - top_y) + vis_h + 2 };
            SDL_RenderDrawRect(g_comp.ren, &brd);
        } else {
            SDL_Rect dst = { c->x, c->y, c->w, c->h };
            SDL_RenderCopy(g_comp.ren, c->tex, nullptr, &dst);
        }
    }

    render_microui_shell(ww, wh);
    for (Client *c : g_comp.clients) if (c->layer_surface && c->tex && c->w > 0 && c->h > 0) { SDL_Rect dst = { c->x, c->y, c->w, c->h }; SDL_RenderCopy(g_comp.ren, c->tex, nullptr, &dst); }
    render_software_cursor();
    SDL_RenderPresent(g_comp.ren);
}
static int on_tick(void *) {
    static bool xw_started = false;
    if (!xw_started) {
        xw_started = true;
        if (system(
            "(command -v Xwayland >/dev/null 2>&1 && ! pgrep -f 'Xwayland :2' >/dev/null 2>&1 && "
            "env -u DISPLAY WAYLAND_DISPLAY=wayland-0 Xwayland :2 -ac -rootless -noreset >/tmp/ysw-xw.log 2>&1 &); "
            "(pgrep -x sndiod >/dev/null 2>&1 || sudo -n /etc/init.d/sndiod start >/dev/null 2>&1 || sndiod -f rsnd/0 >/dev/null 2>&1 || true) >/dev/null 2>&1 &"
        ) < 0) {}
    }
    SDL_ShowCursor(SDL_DISABLE);
    if (g_comp.timer) wl_event_source_timer_update(g_comp.timer, 16);

    SDL_Event ev;
    while (SDL_PollEvent(&ev)) {
        if (g_wifi_popup && ev.type == SDL_TEXTINPUT) {
            g_wifi_pass += ev.text.text;
            continue;
        }
        if (g_wifi_popup && ev.type == SDL_KEYDOWN) {
            if (ev.key.keysym.scancode == SDL_SCANCODE_BACKSPACE) { if (!g_wifi_pass.empty()) g_wifi_pass.pop_back(); continue; }
            if (ev.key.keysym.scancode == SDL_SCANCODE_RETURN) { cpp_wifi_connect_selected(); continue; }
            if (ev.key.keysym.scancode == SDL_SCANCODE_ESCAPE) { g_wifi_popup = false; continue; }
        }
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
                g_comp.dragging->y = std::max(TOPBAR_H + (g_comp.dragging->decorated ? TITLE_H : 0), my - g_comp.drag_oy);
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
        } else if (ev.type == SDL_FINGERDOWN) {
            static uint32_t last_tap = 0;
            if (t - last_tap < 120) continue;
            last_tap = t;
            int ww = 1920, wh = 1080; SDL_GetWindowSize(g_comp.win, &ww, &wh);
            SDL_Event syn{};
            syn.type = SDL_MOUSEBUTTONDOWN;
            syn.button.button = SDL_BUTTON_LEFT;
            syn.button.state = SDL_PRESSED;
            syn.button.x = (int)(ev.tfinger.x * ww);
            syn.button.y = (int)(ev.tfinger.y * wh);
            SDL_PushEvent(&syn);
        } else if (ev.type == SDL_MOUSEWHEEL) {
            int wmx = 0, wmy = 0; SDL_GetMouseState(&wmx, &wmy);
            if (wmy < TOPBAR_H) {
                if (ev.wheel.y > 0) g_cur_ws = (g_cur_ws + 1) % 256;
                else if (ev.wheel.y < 0) g_cur_ws = (g_cur_ws + 255) % 256;
            }
        } else if (ev.type == SDL_MOUSEBUTTONDOWN) {
            uint32_t wbtn = (ev.button.button == SDL_BUTTON_RIGHT) ? BTN_RIGHT : (ev.button.button == SDL_BUTTON_MIDDLE) ? BTN_MIDDLE : BTN_LEFT;
            int mx = ev.button.x, my = ev.button.y;
            int ww = 1920, wh = 1080; SDL_GetWindowSize(g_comp.win, &ww, &wh);
            bool in_ui = (my < TOPBAR_H) || g_audio_popup || g_wifi_popup || g_cal_popup || (g_start_open && mx >= 6 && mx <= 296 && my >= TOPBAR_H + 4 && my <= TOPBAR_H + 264) || (g_apps_open && mx >= 10 && mx <= 570 && my >= TOPBAR_H + 4 && my <= wh - 10);
            if (my < TOPBAR_H || g_start_open || g_apps_open || g_audio_popup || g_wifi_popup || g_cal_popup) {
                bool hit_pill = false;
                for (int pi = (int)g_bar_pills.size() - 1; pi >= 0; --pi) {
                    const auto &pill = g_bar_pills[pi];
                    int py0 = (pill.kind >= 10) ? pill.idx : 0;
                    int py1 = (pill.kind >= 10) ? (pill.idx + 26) : TOPBAR_H;
                    if (mx >= pill.x && mx < pill.x + pill.w && my >= py0 && my < py1) {
                        hit_pill = true;
                        if (pill.kind == 1 && wbtn == BTN_LEFT) { g_start_open = !g_start_open; g_apps_open = false; }
                        else if (pill.kind == 2 && wbtn == BTN_LEFT) { scan_desktop_apps(); g_apps_open = !g_apps_open; g_start_open = false; }
                        else if (pill.kind == 4 || (pill.kind == 0 && pill.label == "WiFi")) {
                            if (wbtn == BTN_RIGHT) {
                                g_wifi_popup = false; g_audio_popup = false; notify_launching("CMST (/usr/bin/cmst)"); launch_real_cmst();
                            } else {
                                g_wifi_popup = !g_wifi_popup; g_audio_popup = false; g_start_open = false; g_apps_open = false;
                                if (g_wifi_popup) cpp_refresh_wifi_nets(true);
                            }
                        } else if (pill.kind == 5 || (pill.kind == 0 && pill.label == "Sound")) {
                            if (wbtn == BTN_RIGHT) {
                                cpp_toggle_vol_mute();
                            } else {
                                g_audio_popup = !g_audio_popup; g_wifi_popup = false; g_start_open = false; g_apps_open = false;
                            }
                        } else if (pill.kind == 20) {
                            int pct = ((mx - pill.x) * 100) / std::max(1, pill.w);
                            cpp_set_volume_pct(pct);
                        } else if (pill.kind == 21) { cpp_set_volume_pct(0);
                        } else if (pill.kind == 22) { cpp_set_volume_pct(50);
                        } else if (pill.kind == 23) { cpp_set_volume_pct(100);
                        } else if (pill.kind == 24) { cpp_toggle_vol_mute();
                        } else if (pill.kind == 25) { cpp_toggle_mic_mute();
                        } else if (pill.kind == 26) {
                            g_audio_popup = false;
                            notify_launching("spulsenaudio-gui");
                            launch_real_spulsenaudio();
                        } else if (pill.kind == 27) {
                            g_audio_popup = false; g_wifi_popup = false; g_cal_popup = false;
                        } else if (pill.kind == 30) {
                            g_wifi_sel_idx = std::stoi(pill.label);
                            g_wifi_pass.clear();
                        } else if (pill.kind == 32) {
                            cpp_refresh_wifi_nets(true);
                        } else if (pill.kind == 33) {
                            cpp_wifi_connect_selected();
                        } else if (pill.kind == 35) {
                            g_wifi_popup = false;
                            notify_launching("CMST (/usr/bin/cmst)");
                            launch_real_cmst();
                        } else if (pill.kind == 34) {
                            if (g_wifi_sel_idx >= 0 && g_wifi_sel_idx < (int)g_wifi_nets.size()) {
                                g_wifi_status_line = "Disconnected " + g_wifi_nets[g_wifi_sel_idx].name;
                                if (system(("connmanctl disconnect " + g_wifi_nets[g_wifi_sel_idx].id + " >/dev/null 2>&1 &").c_str()) < 0) {}
                            }
                        } else if (pill.kind == 7) {
                            if (wbtn == BTN_RIGHT) g_cur_ws = (g_cur_ws + 255) % 256;
                            else g_cur_ws = (g_cur_ws + 1) % 256;
                        } else if (pill.kind == 6) {
                            g_cal_popup = false; g_start_open = false; g_apps_open = false; g_audio_popup = false; g_wifi_popup = false;
                            if (wbtn == BTN_RIGHT) {
                                notify_launching("BigTime Clock");
                                launch_app("env -u DISPLAY WAYLAND_DISPLAY=wayland-0 TERM=xterm-256color /usr/local/bin/havoc bigtime --file simple --big-seconds --date");
                            } else {
                                notify_launching("lvsk-calendar");
                                launch_app("env -u DISPLAY WAYLAND_DISPLAY=wayland-0 LAUNCHED_BY_LAUNCHER=1 /usr/local/bin/havoc /usr/local/bin/lvsk-calendar");
                            } g_cal_popup = false;
                        } else if (pill.kind == 40) {
                            if (--g_cal_month < 1) { g_cal_month = 12; g_cal_year--; }
                        } else if (pill.kind == 41) {
                            if (++g_cal_month > 12) { g_cal_month = 1; g_cal_year++; }
                        } else if (pill.kind == 42) {
                            g_cal_popup = false;
                            notify_launching("Calendar");
                            launch_app("env -u DISPLAY WAYLAND_DISPLAY=wayland-0 LAUNCHED_BY_LAUNCHER=1 /usr/local/bin/havoc /usr/local/bin/lvsk-calendar");
                        } else if (pill.kind == 0 && wbtn == BTN_LEFT) { g_start_open = false; g_apps_open = false; notify_launching(pill.label.c_str()); launch_app(pill.cmd.c_str()); }
                        else if (pill.kind == 10 && wbtn == BTN_LEFT) { g_start_open = false; g_apps_open = false; notify_launching(pill.label.c_str()); launch_app(pill.cmd.c_str()); }
                        else if (pill.kind == 11 && wbtn == BTN_LEFT) { for (Client *c : g_comp.clients) c->minimized = false; g_start_open = false; }
                        else if (pill.kind == 12 && wbtn == BTN_LEFT) { wl_display_terminate(g_comp.display); }
                        else if (pill.kind == 13 && wbtn == BTN_LEFT) { g_app_cat = std::stoi(pill.label); g_app_page = 0; }
                        else if (pill.kind == 14 && wbtn == BTN_LEFT) {
                            if (pill.label == "prev" && g_app_page > 0) g_app_page--;
                            else if (pill.label == "next") g_app_page++;
                        }
                        else if (pill.kind == 15 && wbtn == BTN_LEFT) { g_apps_open = false; g_start_open = false; }
                        else if (false && pill.kind == 4) {
                            g_start_open = false; g_apps_open = false;
                            if (wbtn == BTN_LEFT) { notify_launching("WiFi (cmst)"); launch_app("sh -c 'killall -9 cmst >/dev/null 2>&1 || true; (pgrep -f 'Xwayland :2' >/dev/null 2>&1 || (WAYLAND_DISPLAY=wayland-0 Xwayland :2 -ac -rootless -noreset >/dev/null 2>&1 & sleep 0.25)); env -u WAYLAND_DISPLAY -u SESSION_MANAGER DISPLAY=:2 QT_QPA_PLATFORM=xcb /usr/bin/cmst -d --style fusion"); }
                            else if (wbtn == BTN_RIGHT) launch_app("sh -c 'killall -9 cmst >/dev/null 2>&1 || true; (pgrep -f 'Xwayland :2' >/dev/null 2>&1 || (WAYLAND_DISPLAY=wayland-0 Xwayland :2 -ac -rootless -noreset >/dev/null 2>&1 & sleep 0.25)); env -u WAYLAND_DISPLAY -u SESSION_MANAGER DISPLAY=:2 QT_QPA_PLATFORM=xcb /usr/bin/cmst -d --style fusion");
                        } else if (false && pill.kind == 5) {
                            g_start_open = false; g_apps_open = false;
                            if (wbtn == BTN_LEFT) { notify_launching("Sound"); launch_app("sh -c 'pkill -f spulsenadio-gui >/dev/null 2>&1 || true; env GDK_BACKEND=x11 DISPLAY=:2 /home/nick/spulsenadio/spulsenadio-gui'"); }
                            else if (wbtn == BTN_RIGHT) { int r = system("sh -c 'cur=$(sndioctl -n output.level 2>/dev/null); if [ \"$cur\" = \"0\" ] || [ \"$cur\" = \"0.000\" ]; then prev=$(cat /tmp/spulsenadio-prev-vol 2>/dev/null || echo 0.5); sndioctl output.level=$prev >/dev/null 2>&1; else echo \"$cur\" > /tmp/spulsenadio-prev-vol; sndioctl output.level=0 >/dev/null 2>&1; fi'"); (void)r; }
                        } else if (pill.kind == 3 && pill.client) {
                            g_start_open = false; g_apps_open = false;
                            if (wbtn == BTN_LEFT) {
                                if (pill.client->minimized) { pill.client->minimized = false; focus_client(pill.client); }
                                else if (pill.client == g_comp.focused) { pill.client->minimized = true; g_comp.focused = nullptr; }
                                else focus_client(pill.client);
                            } else if (wbtn == BTN_RIGHT) {
                                pill.client->minimized = !pill.client->minimized;
                                if (pill.client->minimized && g_comp.focused == pill.client) g_comp.focused = nullptr;
                            } else if (wbtn == BTN_MIDDLE && pill.client->xdg_toplevel) {
                                xdg_toplevel_send_close(pill.client->xdg_toplevel);
                            }
                        }
                        break;
                    }
                }
                if (!hit_pill && my >= TOPBAR_H) { g_start_open = false; g_apps_open = false; }
                if (hit_pill || my < TOPBAR_H) continue;
            }
            /* Forward clicks on top layer_surface (y-swaybar-simple) */
            Client *layer_hit = nullptr;
            for (Client *c : g_comp.clients) {
                if (c->layer_surface && c->tex && mx >= c->x && mx < c->x + c->w && my >= c->y && my < c->y + c->h) {
                    layer_hit = c; break;
                }
            }
            if (layer_hit) {
                wl_resource *pr = get_ptr(layer_hit);
                if (pr) {
                    uint32_t ser = wl_display_next_serial(g_comp.display);
                    wl_pointer_send_enter(pr, ser, layer_hit->surface, wl_fixed_from_int(mx - layer_hit->x), wl_fixed_from_int(my - layer_hit->y));
                    wl_pointer_send_motion(pr, SDL_GetTicks(), wl_fixed_from_int(mx - layer_hit->x), wl_fixed_from_int(my - layer_hit->y));
                    wl_pointer_send_button(pr, wl_display_next_serial(g_comp.display), SDL_GetTicks(), wbtn, WL_POINTER_BUTTON_STATE_PRESSED);
                    if (wl_resource_get_version(pr) >= 5) wl_pointer_send_frame(pr);
                }
                continue;
            }

            if (in_ui) {
                int mb = (wbtn == BTN_LEFT) ? MU_MOUSE_LEFT : (wbtn == BTN_RIGHT) ? MU_MOUSE_RIGHT : MU_MOUSE_MIDDLE;
                g_mu.focus = 0;
                g_mu.mouse_pos = mu_vec2(mx, my);
                g_mu.last_mouse_pos = mu_vec2(mx, my);
                update_microui_ui(ww, wh);
                g_mu.hover_root = g_mu.next_hover_root;
                update_microui_ui(ww, wh);
                mu_input_mousedown(&g_mu, mx, my, mb);
                update_microui_ui(ww, wh);
                mu_input_mouseup(&g_mu, mx, my, mb);
                update_microui_ui(ww, wh);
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
                            } else if (mx >= c->x + c->w - 48) {
                                toggle_maximize(c);
                            } else if (mx >= c->x + c->w - 72) {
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
        } else if (ev.type == SDL_MOUSEWHEEL) {
            int wmx = 0, wmy = 0; SDL_GetMouseState(&wmx, &wmy);
            if (wmy < TOPBAR_H) {
                if (ev.wheel.y > 0) { int r = system("PATH=/usr/local/bin:/usr/bin:/bin sndioctl output.level=+0.05 >/dev/null 2>&1"); (void)r; }
                else if (ev.wheel.y < 0) { int r = system("PATH=/usr/local/bin:/usr/bin:/bin sndioctl output.level=-0.05 >/dev/null 2>&1"); (void)r; }
                continue;
            }
            if (g_apps_open) {
                if (ev.wheel.y > 0 && g_app_page > 0) g_app_page--;
                else if (ev.wheel.y < 0) g_app_page++;
            } else if (g_comp.focused && get_ptr(g_comp.focused)) {
                wl_resource *pr = get_ptr(g_comp.focused);
                wl_pointer_send_axis(pr, t, WL_POINTER_AXIS_VERTICAL_SCROLL, wl_fixed_from_double(-ev.wheel.y * 15.0));
                if (wl_resource_get_version(pr) >= 5) wl_pointer_send_frame(pr);
            }
        } else if (ev.type == SDL_TEXTINPUT && g_apps_open) {
            size_t cur_len = strlen(g_app_search);
            size_t add_len = strlen(ev.text.text);
            if (cur_len + add_len < sizeof(g_app_search) - 1) {
                strcat(g_app_search, ev.text.text);
                g_app_page = 0;
            }
            continue;
        } else if (ev.type == SDL_KEYDOWN || ev.type == SDL_KEYUP) {
            if (g_apps_open && ev.type == SDL_KEYDOWN) {
                if (ev.key.keysym.scancode == SDL_SCANCODE_ESCAPE) {
                    if (g_app_search[0]) { g_app_search[0] = 0; g_app_page = 0; }
                    else g_apps_open = false;
                    continue;
                }
                if (ev.key.keysym.scancode == SDL_SCANCODE_BACKSPACE) {
                    size_t l = strlen(g_app_search);
                    if (l > 0) { g_app_search[l - 1] = 0; g_app_page = 0; }
                    continue;
                }
                if (ev.key.keysym.scancode == SDL_SCANCODE_RETURN) {
                    for (const auto &app : g_apps) {
                        if (g_app_cat > 0 && app.cat != APP_CATS[g_app_cat]) continue;
                        if (!icontains(app.name, g_app_search) && !icontains(app.exec, g_app_search)) continue;
                        g_apps_open = false;
                        notify_launching(app.name.c_str());
                        launch_app(app.exec.c_str());
                        break;
                    }
                    continue;
                }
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

                
                /* jbwm (Ctrl+Alt) 256 virtual desktops, snap-move/resize, shade, horz/vert/full max */
                bool jbwm_grab = (km & KMOD_CTRL) && (km & KMOD_ALT);
                bool jbwm_mod  = (km & KMOD_SHIFT);
                if (jbwm_grab) {
                    int sw = 1920, sh = 1080; SDL_GetWindowSize(g_comp.win, &sw, &sh);
                    auto snap_move = [&](Client *cl, int nx, int ny, int nw, int nh) {
                        if (std::abs(nx) <= 10) nx = 0;
                        if (std::abs((nx + nw) - sw) <= 10) nx = sw - nw;
                        if (std::abs(ny - TOPBAR_H) <= 10) ny = TOPBAR_H;
                        if (std::abs((ny + nh) - sh) <= 10) ny = sh - nh;
                        cl->x = nx; cl->y = ny;
                        if (nw > 40 && nh > 40 && cl->xdg_toplevel && (nw != cl->w || nh != cl->h)) {
                            wl_array st; wl_array_init(&st);
                            xdg_toplevel_send_configure(cl->xdg_toplevel, nw, nh, &st);
                            wl_array_release(&st);
                        }
                    };
                    if (sc == SDL_SCANCODE_LEFT)  { g_cur_ws = (g_cur_ws + 255) % 256; if (jbwm_mod && g_comp.focused) g_comp.focused->ws = g_cur_ws; continue; }
                    if (sc == SDL_SCANCODE_RIGHT) { g_cur_ws = (g_cur_ws + 1) % 256;   if (jbwm_mod && g_comp.focused) g_comp.focused->ws = g_cur_ws; continue; }
                    if (sc == SDL_SCANCODE_PAGEUP)   { g_cur_ws = (g_cur_ws + 240) % 256; if (jbwm_mod && g_comp.focused) g_comp.focused->ws = g_cur_ws; continue; }
                    if (sc == SDL_SCANCODE_PAGEDOWN) { g_cur_ws = (g_cur_ws + 16) % 256;  if (jbwm_mod && g_comp.focused) g_comp.focused->ws = g_cur_ws; continue; }
                    if (sc >= SDL_SCANCODE_1 && sc <= SDL_SCANCODE_0) {
                        int d = (sc == SDL_SCANCODE_0) ? 9 : (sc - SDL_SCANCODE_1);
                        if (jbwm_mod && g_comp.focused) g_comp.focused->ws = d;
                        else g_cur_ws = d;
                        continue;
                    }
                    if (sc == SDL_SCANCODE_RETURN) { launch_app("/usr/local/bin/havoc"); continue; }
                    if (sc == SDL_SCANCODE_ESCAPE) { wl_display_terminate(g_comp.display); continue; }
                    if (g_comp.focused && !g_comp.focused->layer_surface) {
                        Client *fc = g_comp.focused;
                        if (sc == SDL_SCANCODE_Q && fc->xdg_toplevel) { xdg_toplevel_send_close(fc->xdg_toplevel); continue; }
                        if (sc == SDL_SCANCODE_PERIOD) { fc->sticky = !fc->sticky; continue; }
                        if (sc == SDL_SCANCODE_S) { fc->shaded = !fc->shaded; continue; }
                        if (sc == SDL_SCANCODE_H) { if (jbwm_mod) snap_move(fc, fc->x, fc->y, fc->w - 20, fc->h); else snap_move(fc, fc->x - 20, fc->y, fc->w, fc->h); continue; }
                        if (sc == SDL_SCANCODE_L) { if (jbwm_mod) snap_move(fc, fc->x, fc->y, fc->w + 20, fc->h); else snap_move(fc, fc->x + 20, fc->y, fc->w, fc->h); continue; }
                        if (sc == SDL_SCANCODE_K) { if (jbwm_mod) snap_move(fc, fc->x, fc->y, fc->w, fc->h - 20); else snap_move(fc, fc->x, fc->y - 20, fc->w, fc->h); continue; }
                        if (sc == SDL_SCANCODE_J) { if (jbwm_mod) snap_move(fc, fc->x, fc->y, fc->w, fc->h + 20); else snap_move(fc, fc->x, fc->y + 20, fc->w, fc->h); continue; }
                        if (sc == SDL_SCANCODE_SPACE) {
                            if (fc->max_horz && fc->max_vert) {
                                fc->max_horz = fc->max_vert = false;
                                snap_move(fc, fc->saved_box.x, fc->saved_box.y, fc->saved_box.w, fc->saved_box.h);
                            } else {
                                fc->saved_box = { fc->x, fc->y, fc->w, fc->h };
                                fc->max_horz = fc->max_vert = true;
                                snap_move(fc, 0, TOPBAR_H, sw, sh - TOPBAR_H);
                            }
                            continue;
                        }
                        if (sc == SDL_SCANCODE_X) {
                            if (fc->max_horz) { fc->max_horz = false; snap_move(fc, fc->saved_box.x, fc->y, fc->saved_box.w, fc->h); }
                            else { fc->saved_box.x = fc->x; fc->saved_box.w = fc->w; fc->max_horz = true; snap_move(fc, 0, fc->y, sw, fc->h); }
                            continue;
                        }
                        if (sc == SDL_SCANCODE_Z) {
                            if (fc->max_vert) { fc->max_vert = false; snap_move(fc, fc->x, fc->saved_box.y, fc->w, fc->saved_box.h); }
                            else { fc->saved_box.y = fc->y; fc->saved_box.h = fc->h; fc->max_vert = true; snap_move(fc, fc->x, TOPBAR_H, fc->w, sh - TOPBAR_H); }
                            continue;
                        }
                    }
                }

                if ((km & KMOD_ALT) && sc == SDL_SCANCODE_1) { clear_mods(); scan_desktop_apps(); g_apps_open = !g_apps_open; continue; }
                if ((km & KMOD_ALT) && sc == SDL_SCANCODE_2) { clear_mods(); launch_app("/usr/local/bin/havoc"); continue; }
                if ((km & KMOD_ALT) && sc == SDL_SCANCODE_3) { clear_mods(); launch_app("/usr/local/bin/havoc /usr/bin/far2l --tty --mortal"); continue; }
                if ((km & KMOD_ALT) && sc == SDL_SCANCODE_4) { clear_mods(); launch_app("brave-browser-stable"); continue; }
                if ((super_k && sc == SDL_SCANCODE_D) || (ctrl_alt && sc == SDL_SCANCODE_SPACE)) {
                    clear_mods(); scan_desktop_apps(); g_apps_open = !g_apps_open; continue;
                }
                if ((km & KMOD_ALT) && sc == SDL_SCANCODE_M) {
                    if (g_comp.focused && !g_comp.focused->layer_surface) {
                        g_comp.focused->minimized = true;
                        g_comp.focused = nullptr;
                    }
                    continue;
                }
                if ((km & KMOD_ALT) && sc == SDL_SCANCODE_R) {
                    for (Client *c : g_comp.clients) c->minimized = false;
                    continue;
                }
                if ((km & KMOD_ALT) && sc == SDL_SCANCODE_C) { clear_mods(); launch_app("/usr/local/bin/lvsk-cal"); continue; }
                if ((km & KMOD_ALT) && sc == SDL_SCANCODE_N) { clear_mods(); launch_app("sh -c 'killall -9 cmst >/dev/null 2>&1 || true; (pgrep -f 'Xwayland :2' >/dev/null 2>&1 || (WAYLAND_DISPLAY=wayland-0 Xwayland :2 -ac -rootless -noreset >/dev/null 2>&1 & sleep 0.25)); env -u WAYLAND_DISPLAY -u SESSION_MANAGER DISPLAY=:2 QT_QPA_PLATFORM=xcb /usr/bin/cmst -d --style fusion"); continue; }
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
                    force_close_client(g_comp.focused);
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
    signal(SIGPIPE, SIG_IGN);
    signal(SIGCHLD, SIG_IGN);
    signal(SIGINT, [](int){ if (g_comp.display) wl_display_terminate(g_comp.display); else _exit(0); });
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
    setenv("WAYLAND_DISPLAY", sock, 1);
    printf("Y-SWAY Wayland Compositor listening on WAYLAND_DISPLAY=%s\n", sock);

    wl_display_init_shm(g_comp.display);
    wl_global_create(g_comp.display, &wl_compositor_interface, 4, nullptr, bind_comp);
    wl_global_create(g_comp.display, &wl_subcompositor_interface, 1, nullptr, bind_subcomp);
    wl_global_create(g_comp.display, &xdg_wm_base_interface, 2, nullptr, bind_wm);
    wl_global_create(g_comp.display, &zwlr_layer_shell_v1_interface, 1, nullptr, bind_lshell);
    wl_global_create(g_comp.display, &zwlr_foreign_toplevel_manager_v1_interface, 3, nullptr, bind_ftm);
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

