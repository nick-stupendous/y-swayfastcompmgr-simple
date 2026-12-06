#define _GNU_SOURCE
#define _POSIX_C_SOURCE 200809L
#include <dirent.h>
#include <fcntl.h>
#include <linux/input-event-codes.h>
#include <poll.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <wayland-client.h>
#include "xdg-shell-client-protocol.h"
#include "microui.h"
#define _GNU_SOURCE
#include "atlas.inl"

static int WIN_W = 1920;
#define WIN_H 640

static struct wl_display *display;
static struct wl_compositor *compositor;
static struct wl_shm *shm;
static struct xdg_wm_base *wm_base;
static struct wl_seat *seat;
static struct wl_pointer *pointer;
static struct wl_keyboard *keyboard;
static struct wl_surface *surface;
static struct xdg_surface *xdg_surf;
static struct xdg_toplevel *xdg_top;
static struct wl_buffer *buffers[2];
static uint32_t *pix[2];
static uint32_t *pixels;
static int cur_buf = 0;
static bool configured = false;
static bool running = true;
static bool shift_down = false;
static mu_Rect clip_rect = { 0, 0, 1920, 1080 };
static mu_Context mu_ctx;

/* --- Desktop Shell State --- */
static bool start_menu_open = false;
static bool show_files = false;
static bool show_notes = false;
static bool show_settings = false;
static bool show_about = false;
static int theme_mode = 0; /* 0 = KDE Breeze Dark, 1 = GNOME Adwaita Light */
static char cwd_path[512] = "/home/nick/compositor/Mess/y-sway/ysw";
static char note_buf[4096] = "Welcome to Y-SWAY / Freeway Desktop (100% Pure C, MIT)\n- Click 'Start' on the bottom bar to open apps\n- Browse real folders in File Manager\n- Switch KDE Breeze / GNOME Adwaita themes in Settings\n";

static void apply_theme(mu_Context *ctx, int mode) {
    if (mode == 0) { /* Modern Slate & Sky Blue (Clean, High-Contrast) */
        ctx->style->colors[MU_COLOR_TEXT]        = mu_color(241, 245, 249, 255);
        ctx->style->colors[MU_COLOR_BORDER]      = mu_color(56,  189, 248, 220);
        ctx->style->colors[MU_COLOR_WINDOWBG]    = mu_color(22,  27,  34,  248);
        ctx->style->colors[MU_COLOR_TITLEBG]     = mu_color(14,  116, 144, 255);
        ctx->style->colors[MU_COLOR_TITLETEXT]   = mu_color(255, 255, 255, 255);
        ctx->style->colors[MU_COLOR_PANELBG]     = mu_color(13,  17,  23,  255);
        ctx->style->colors[MU_COLOR_BUTTON]      = mu_color(33,  38,  45,  255);
        ctx->style->colors[MU_COLOR_BUTTONHOVER] = mu_color(2,   132, 199, 255);
        ctx->style->colors[MU_COLOR_BUTTONFOCUS] = mu_color(16,  185, 129, 255);
        ctx->style->colors[MU_COLOR_BASE]        = mu_color(13,  17,  23,  255);
        ctx->style->colors[MU_COLOR_BASEHOVER]   = mu_color(30,  41,  59,  255);
        ctx->style->colors[MU_COLOR_BASEFOCUS]   = mu_color(16,  185, 129, 255);
    } else if (mode == 1) { /* Forest Emerald & Gold */
        ctx->style->colors[MU_COLOR_TEXT]        = mu_color(240, 253, 244, 255);
        ctx->style->colors[MU_COLOR_BORDER]      = mu_color(52,  211, 153, 220);
        ctx->style->colors[MU_COLOR_WINDOWBG]    = mu_color(15,  28,  24,  248);
        ctx->style->colors[MU_COLOR_TITLEBG]     = mu_color(5,   122, 85,  255);
        ctx->style->colors[MU_COLOR_TITLETEXT]   = mu_color(255, 255, 255, 255);
        ctx->style->colors[MU_COLOR_PANELBG]     = mu_color(10,  20,  17,  255);
        ctx->style->colors[MU_COLOR_BUTTON]      = mu_color(24,  48,  40,  255);
        ctx->style->colors[MU_COLOR_BUTTONHOVER] = mu_color(16,  185, 129, 255);
        ctx->style->colors[MU_COLOR_BUTTONFOCUS] = mu_color(245, 158, 11,  255);
        ctx->style->colors[MU_COLOR_BASE]        = mu_color(10,  20,  17,  255);
        ctx->style->colors[MU_COLOR_BASEHOVER]   = mu_color(24,  48,  40,  255);
        ctx->style->colors[MU_COLOR_BASEFOCUS]   = mu_color(52,  211, 153, 255);
    } else if (mode == 2) { /* Warm Amber & Charcoal */
        ctx->style->colors[MU_COLOR_TEXT]        = mu_color(250, 250, 249, 255);
        ctx->style->colors[MU_COLOR_BORDER]      = mu_color(245, 158, 11,  220);
        ctx->style->colors[MU_COLOR_WINDOWBG]    = mu_color(28,  25,  23,  248);
        ctx->style->colors[MU_COLOR_TITLEBG]     = mu_color(180, 83,  9,   255);
        ctx->style->colors[MU_COLOR_TITLETEXT]   = mu_color(255, 255, 255, 255);
        ctx->style->colors[MU_COLOR_PANELBG]     = mu_color(18,  16,  15,  255);
        ctx->style->colors[MU_COLOR_BUTTON]      = mu_color(41,  37,  36,  255);
        ctx->style->colors[MU_COLOR_BUTTONHOVER] = mu_color(217, 119, 6,   255);
        ctx->style->colors[MU_COLOR_BUTTONFOCUS] = mu_color(245, 158, 11,  255);
        ctx->style->colors[MU_COLOR_BASE]        = mu_color(18,  16,  15,  255);
        ctx->style->colors[MU_COLOR_BASEHOVER]   = mu_color(41,  37,  36,  255);
        ctx->style->colors[MU_COLOR_BASEFOCUS]   = mu_color(245, 158, 11,  255);
    } else { /* Crisp Daylight Light */
        ctx->style->colors[MU_COLOR_TEXT]        = mu_color(15,  23,  42,  255);
        ctx->style->colors[MU_COLOR_BORDER]      = mu_color(14,  165, 233, 255);
        ctx->style->colors[MU_COLOR_WINDOWBG]    = mu_color(248, 250, 252, 250);
        ctx->style->colors[MU_COLOR_TITLEBG]     = mu_color(2,   132, 199, 255);
        ctx->style->colors[MU_COLOR_TITLETEXT]   = mu_color(255, 255, 255, 255);
        ctx->style->colors[MU_COLOR_PANELBG]     = mu_color(241, 245, 249, 255);
        ctx->style->colors[MU_COLOR_BUTTON]      = mu_color(226, 232, 240, 255);
        ctx->style->colors[MU_COLOR_BUTTONHOVER] = mu_color(14,  165, 233, 255);
        ctx->style->colors[MU_COLOR_BUTTONFOCUS] = mu_color(16,  185, 129, 255);
        ctx->style->colors[MU_COLOR_BASE]        = mu_color(255, 255, 255, 255);
        ctx->style->colors[MU_COLOR_BASEHOVER]   = mu_color(224, 242, 254, 255);
        ctx->style->colors[MU_COLOR_BASEFOCUS]   = mu_color(14,  165, 233, 255);
    }
}

static inline void blend_pixel(int x, int y, mu_Color c, uint8_t alpha) {
    if (x < clip_rect.x || x >= clip_rect.x + clip_rect.w ||
        y < clip_rect.y || y >= clip_rect.y + clip_rect.h ||
        x < 0 || x >= WIN_W || y < 0 || y >= WIN_H) return;
    uint32_t a = ((uint32_t)c.a * alpha) / 255;
    if (a == 0) return;
    uint32_t dst = pixels[y * WIN_W + x];
    uint32_t dr = (dst >> 16) & 0xff, dg = (dst >> 8) & 0xff, db = dst & 0xff;
    uint32_t r = (c.r * a + dr * (255 - a)) / 255;
    uint32_t g = (c.g * a + dg * (255 - a)) / 255;
    uint32_t b = (c.b * a + db * (255 - a)) / 255;
    pixels[y * WIN_W + x] = 0xff000000u | (r << 16) | (g << 8) | b;
}

static void draw_atlas(mu_Rect dst, mu_Rect src, mu_Color color) {
    for (int y = 0; y < src.h; y++)
        for (int x = 0; x < src.w; x++)
            blend_pixel(dst.x + x, dst.y + y, color, atlas_texture[(src.y + y) * ATLAS_WIDTH + (src.x + x)]);
}
static void draw_rect(mu_Rect rect, mu_Color color) {
    for (int y = rect.y; y < rect.y + rect.h; y++)
        for (int x = rect.x; x < rect.x + rect.w; x++)
            blend_pixel(x, y, color, 255);
}
static void draw_text(const char *text, mu_Vec2 pos, mu_Color color) {
    mu_Rect dst = { pos.x, pos.y, 0, 0 };
    for (const char *p = text; *p; p++) {
        if ((*p & 0xc0) == 0x80) continue;
        mu_Rect src = atlas[ATLAS_FONT + mu_min((unsigned char)*p, 127)];
        dst.w = src.w; dst.h = src.h;
        draw_atlas(dst, src, color);
        dst.x += dst.w;
    }
}
static void draw_icon(int id, mu_Rect rect, mu_Color color) {
    mu_Rect src = atlas[id];
    draw_atlas(mu_rect(rect.x + (rect.w - src.w) / 2, rect.y + (rect.h - src.h) / 2, src.w, src.h), src, color);
}
static int text_width_cb(mu_Font font, const char *text, int len) {
    (void)font;
    if (len == -1) len = (int)strlen(text);
    int res = 0;
    for (const char *p = text; *p && len--; p++) {
        if ((*p & 0xc0) == 0x80) continue;
        res += atlas[ATLAS_FONT + mu_min((unsigned char)*p, 127)].w;
    }
    return res;
}
static int text_height_cb(mu_Font font) { (void)font; return 18; }
#include "apps_addon.h"
static bool fm_max = false;
static mu_Rect fm_saved = { 340, 24, 520, 420 };
static void file_manager_window(mu_Context *ctx) {
    if (!show_files) return;
    if (mu_begin_window_ex(ctx, "File Manager", mu_rect(340, 356, 420, 230), 0)) {
        mu_layout_row(ctx, 2, (int[]){ 56, -1 }, 0);
        if (mu_button(ctx, "Up ..")) {
            char *slash = strrchr(cwd_path, '/');
            if (slash && slash != cwd_path) *slash = '\0';
            else strcpy(cwd_path, "/");
        }
        mu_label(ctx, cwd_path);

        mu_layout_row(ctx, 1, (int[]){ -1 }, -1);
        mu_begin_panel(ctx, "FileList");
        DIR *d = opendir(cwd_path);
        if (d) {
            struct dirent *ent;
            while ((ent = readdir(d)) != NULL) {
                if (ent->d_name[0] == '.') continue;
                char full[1024];
                snprintf(full, sizeof(full), "%s/%s", cwd_path, ent->d_name);
                struct stat st;
                bool is_dir = (stat(full, &st) == 0 && S_ISDIR(st.st_mode));
                char label[300];
                snprintf(label, sizeof(label), is_dir ? "[DIR]  %s" : "       %s", ent->d_name);
                mu_layout_row(ctx, 1, (int[]){ -1 }, 24);
                if (mu_button(ctx, label)) {
                    if (is_dir) {
                        strncpy(cwd_path, full, sizeof(cwd_path) - 1);
                    } else {
                        FILE *f = fopen(full, "rb");
                        if (f) {
                            size_t n = fread(note_buf, 1, sizeof(note_buf) - 1, f);
                            note_buf[n] = '\0';
                            fclose(f);
                            show_notes = true;
                        }
                    }
                }
            }
            closedir(d);
        }
        mu_end_panel(ctx);
        mu_end_window(ctx);
    } else {
        show_files = false;
    }
}

static void notes_window(mu_Context *ctx) {
    if (!show_notes) return;
    if (mu_begin_window_ex(ctx, "Text Viewer & Scratchpad", mu_rect(772, 356, 220, 230), 0)) {
        mu_layout_row(ctx, 1, (int[]){ -1 }, -34);
        mu_begin_panel(ctx, "NoteView");
        mu_layout_row(ctx, 1, (int[]){ -1 }, -1);
        mu_text(ctx, note_buf);
        mu_end_panel(ctx);

        static char cmd_in[256];
        mu_layout_row(ctx, 3, (int[]){ -155, 75, -1 }, 0);
        int sub = (mu_textbox(ctx, cmd_in, sizeof(cmd_in)) & MU_RES_SUBMIT);
        if (mu_button(ctx, "App Logs")) {
            FILE *lf = fopen("/tmp/ysw-app.log", "rb");
            if (lf) { size_t n = fread(note_buf, 1, sizeof(note_buf)-1, lf); note_buf[n] = 0; fclose(lf); }
        }
        if (mu_button(ctx, "Append") || sub) {
            if (cmd_in[0]) {
                strncat(note_buf, "\n", sizeof(note_buf) - strlen(note_buf) - 1);
                strncat(note_buf, cmd_in, sizeof(note_buf) - strlen(note_buf) - 1);
                cmd_in[0] = '\0';
            }
        }
        mu_end_window(ctx);
    } else {
        show_notes = false;
    }
}

static void settings_window(mu_Context *ctx) {
    if (!show_settings) return;
    if (mu_begin_window_ex(ctx, "Desktop Settings", mu_rect(260, 140, 360, 220), 0)) {
        mu_label(ctx, "Desktop Appearance:");
        mu_layout_row(ctx, 2, (int[]){ 160, 160 }, 30);
        if (mu_button(ctx, "KDE Breeze Dark")) { theme_mode = 0; apply_theme(ctx, 0); }
        if (mu_button(ctx, "GNOME Adwaita Light")) { theme_mode = 1; apply_theme(ctx, 1); }
        mu_layout_row(ctx, 1, (int[]){ -1 }, 0);
        mu_label(ctx, "Compositor: Freeway Wayland (Pure C)");
        mu_label(ctx, "Toolkit: microui (MIT License, 0 deps)");
        mu_end_window(ctx);
    } else {
        show_settings = false;
    }
}

static void desktop_shell(mu_Context *ctx) {
    /* Bottom KDE-style Panel */
    int bar_h = 36;
    if (mu_begin_window_ex(ctx, "Panel", mu_rect(0, WIN_H - bar_h, WIN_W, bar_h),
                           MU_OPT_NOTITLE | MU_OPT_NORESIZE | MU_OPT_NOSCROLL)) {
        time_t now = time(NULL);
        struct tm *lt = localtime(&now);
        char clock_str[32];
        strftime(clock_str, sizeof(clock_str), "%a %H:%M", lt);

        mu_layout_row(ctx, 11, (int[]){ 66, 56, 64, 72, 56, 76, 58, 58, 58, -80, -1 }, 24);
        if (mu_button(ctx, start_menu_open ? "[Start]" : "Start")) start_menu_open = !start_menu_open;
        if (mu_button(ctx, "Apps")) show_app_finder = !show_app_finder;
        if (mu_button(ctx, "FAR2L")) { if (system("env -u LD_LIBRARY_PATH GDK_BACKEND=wayland /usr/bin/far2l --mortal >/dev/null 2>&1 &") < 0) {} }
        if (mu_button(ctx, "stfar2l")) { if (system("/usr/local/bin/stfar2l >/dev/null 2>&1 &") < 0) {} }
        if (mu_button(ctx, "Files")) show_files = !show_files;
        if (mu_button(ctx, "App Logs")) show_notes = !show_notes;
        if (mu_button(ctx, "[ _ ]")) { if (system("swaymsg '[con_id=__focused__ title="^(?!Y-SWAY Freeway Desktop).*"] move scratchpad' >/dev/null 2>&1 &") < 0) {} }
        if (mu_button(ctx, "[ + ]")) { if (system("swaymsg '[con_id=__focused__ title="^(?!Y-SWAY Freeway Desktop).*"] fullscreen toggle' >/dev/null 2>&1 &") < 0) {} }
        if (mu_button(ctx, "[ X ]")) { if (system("swaymsg '[con_id=__focused__ title="^(?!Y-SWAY Freeway Desktop).*"] kill' >/dev/null 2>&1 &") < 0) {} }
        if (mu_button(ctx, "Restore")) { if (system("swaymsg 'scratchpad show' >/dev/null 2>&1 &") < 0) {} }
        mu_label(ctx, clock_str);
        mu_end_window(ctx);
    }

    /* Popup Start / Application Launcher */
    if (start_menu_open) {
        if (mu_begin_window_ex(ctx, "Applications", mu_rect(4, WIN_H - bar_h - 196, 220, 192),
                               MU_OPT_NORESIZE | MU_OPT_NOSCROLL)) {
            mu_layout_row(ctx, 1, (int[]){ -1 }, 28);
            if (mu_button(ctx, "File Manager")) { show_files = true; start_menu_open = false; }
            if (mu_button(ctx, "Text Viewer"))  { show_notes = true; start_menu_open = false; }
            if (mu_button(ctx, "Settings"))     { show_settings = true; start_menu_open = false; }
            if (mu_button(ctx, "Toggle Theme")) { theme_mode ^= 1; apply_theme(ctx, theme_mode); start_menu_open = false; }
            if (mu_button(ctx, "Quit Desktop")) { running = false; }
            mu_end_window(ctx);
        }
    }
}
static int cur_mx = 0, cur_my = 0;
static void ptr_enter(void *d, struct wl_pointer *p, uint32_t ser, struct wl_surface *s, wl_fixed_t x, wl_fixed_t y) {
    (void)d;(void)p;(void)ser;(void)s;
    cur_mx = wl_fixed_to_int(x); cur_my = wl_fixed_to_int(y);
    mu_input_mousemove(&mu_ctx, cur_mx, cur_my);
}
static void ptr_leave(void *d, struct wl_pointer *p, uint32_t ser, struct wl_surface *s) { (void)d;(void)p;(void)ser;(void)s; }
static void ptr_motion(void *d, struct wl_pointer *p, uint32_t t, wl_fixed_t x, wl_fixed_t y) {
    (void)d;(void)p;(void)t;
    cur_mx = wl_fixed_to_int(x); cur_my = wl_fixed_to_int(y);
    mu_input_mousemove(&mu_ctx, cur_mx, cur_my);
}
static void ptr_button(void *d, struct wl_pointer *p, uint32_t ser, uint32_t t, uint32_t btn, uint32_t state) {
    (void)d;(void)p;(void)ser;(void)t;
    int b = (btn == BTN_LEFT) ? MU_MOUSE_LEFT : (btn == BTN_RIGHT) ? MU_MOUSE_RIGHT : (btn == BTN_MIDDLE) ? MU_MOUSE_MIDDLE : 0;
    if (!b) return;
    if (state == WL_POINTER_BUTTON_STATE_PRESSED) mu_input_mousedown(&mu_ctx, cur_mx, cur_my, b);
    else mu_input_mouseup(&mu_ctx, cur_mx, cur_my, b);
}
static void ptr_axis(void *d, struct wl_pointer *p, uint32_t t, uint32_t axis, wl_fixed_t val) {
    (void)d;(void)p;(void)t;(void)axis;
    mu_input_scroll(&mu_ctx, 0, (int)wl_fixed_to_double(val));
}
static const struct wl_pointer_listener ptr_listener = {
    .enter = ptr_enter, .leave = ptr_leave, .motion = ptr_motion, .button = ptr_button, .axis = ptr_axis
};

static char key_to_ascii(uint32_t k, bool shift) {
    static const char *letters = "qwertyuiop[]\0\0asdfghjkl;'`\0\\zxcvbnm,./";
    if (k >= KEY_Q && k <= KEY_SLASH) {
        char ch = letters[k - KEY_Q];
        if (!ch) return 0;
        if (ch >= 'a' && ch <= 'z') return shift ? (char)(ch - 32) : ch;
        if (shift) {
            switch (ch) {
                case '[': return '{'; case ']': return '}'; case ';': return ':';
                case '\'': return '"'; case '`': return '~'; case '\\': return '|';
                case ',': return '<'; case '.': return '>'; case '/': return '?';
            }
        }
        return ch;
    }
    if (k >= KEY_1 && k <= KEY_0) {
        const char *norm = "1234567890", *sh = "!@#$%^&*()";
        int idx = (k == KEY_0) ? 9 : (int)(k - KEY_1);
        return shift ? sh[idx] : norm[idx];
    }
    if (k == KEY_SPACE) return ' ';
    if (k == KEY_MINUS) return shift ? '_' : '-';
    if (k == KEY_EQUAL) return shift ? '+' : '=';
    return 0;
}

static void kbd_keymap(void *d, struct wl_keyboard *k, uint32_t f, int fd, uint32_t s) { (void)d;(void)k;(void)f;(void)s; close(fd); }
static void kbd_enter(void *d, struct wl_keyboard *k, uint32_t ser, struct wl_surface *s, struct wl_array *keys) { (void)d;(void)k;(void)ser;(void)s;(void)keys; }
static void kbd_leave(void *d, struct wl_keyboard *k, uint32_t ser, struct wl_surface *s) { (void)d;(void)k;(void)ser;(void)s; }
static void kbd_modifiers(void *d, struct wl_keyboard *k, uint32_t ser, uint32_t dep, uint32_t lat, uint32_t lock, uint32_t grp) { (void)d;(void)k;(void)ser;(void)dep;(void)lat;(void)lock;(void)grp; }
static void kbd_key(void *d, struct wl_keyboard *k, uint32_t ser, uint32_t t, uint32_t key, uint32_t state) {
    (void)d;(void)k;(void)ser;(void)t;
    bool down = (state == WL_KEYBOARD_KEY_STATE_PRESSED);
    if (key == KEY_LEFTSHIFT || key == KEY_RIGHTSHIFT) {
        shift_down = down;
        if (down) mu_input_keydown(&mu_ctx, MU_KEY_SHIFT); else mu_input_keyup(&mu_ctx, MU_KEY_SHIFT);
        return;
    }
    int mk = 0;
    if (key == KEY_ENTER) mk = MU_KEY_RETURN;
    else if (key == 103 /* KEY_UP */) term_arrow_req = -1;
        if (key == 108 /* KEY_DOWN */) term_arrow_req = 1;
        if (key == KEY_BACKSPACE) mk = MU_KEY_BACKSPACE;
    else if (key == KEY_LEFTCTRL || key == KEY_RIGHTCTRL) mk = MU_KEY_CTRL;
    else if (key == KEY_LEFTALT || key == KEY_RIGHTALT) mk = MU_KEY_ALT;
    if (mk) {
        if (down) mu_input_keydown(&mu_ctx, mk); else mu_input_keyup(&mu_ctx, mk);
    } else if (down && (mu_ctx.key_down & MU_KEY_ALT)) {
        if (key == KEY_P || key == KEY_SPACE) show_app_finder = !show_app_finder;
        else if (key == KEY_ENTER) { if (system("env -u LD_LIBRARY_PATH GDK_BACKEND=wayland /usr/bin/far2l >/dev/null 2>&1 &") < 0) {} }
        else if (key == KEY_E) show_files = !show_files;
        else if (key == KEY_N) show_notes = !show_notes;
        else if (key == KEY_1) theme_mode = 0;
        else if (key == KEY_2) theme_mode = 1;
        else if (key == KEY_3) theme_mode = 2;
        else if (key == KEY_4) theme_mode = 3;
    } else if (down) {
        char ch = key_to_ascii(key, shift_down);
        if (ch) { char s[2] = { ch, 0 }; mu_input_text(&mu_ctx, s); }
    }
}
static const struct wl_keyboard_listener kbd_listener = {
    .keymap = kbd_keymap, .enter = kbd_enter, .leave = kbd_leave, .key = kbd_key, .modifiers = kbd_modifiers
};

static void seat_caps(void *d, struct wl_seat *s, uint32_t caps) {
    (void)d;
    if ((caps & WL_SEAT_CAPABILITY_POINTER) && !pointer) {
        pointer = wl_seat_get_pointer(s);
        wl_pointer_add_listener(pointer, &ptr_listener, NULL);
    }
    if ((caps & WL_SEAT_CAPABILITY_KEYBOARD) && !keyboard) {
        keyboard = wl_seat_get_keyboard(s);
        wl_keyboard_add_listener(keyboard, &kbd_listener, NULL);
    }
}
static void seat_name(void *d, struct wl_seat *s, const char *n) { (void)d;(void)s;(void)n; }
static const struct wl_seat_listener seat_listener = { .capabilities = seat_caps, .name = seat_name };

static void wm_ping(void *d, struct xdg_wm_base *wm, uint32_t ser) { (void)d; xdg_wm_base_pong(wm, ser); }
static const struct xdg_wm_base_listener wm_listener = { .ping = wm_ping };
static void xs_conf(void *d, struct xdg_surface *xs, uint32_t ser) { (void)d; xdg_surface_ack_configure(xs, ser); configured = true; }
static const struct xdg_surface_listener xs_listener = { .configure = xs_conf };
static void xt_conf(void *d, struct xdg_toplevel *xt, int32_t w, int32_t h, struct wl_array *s) { (void)d;(void)xt;(void)w;(void)h;(void)s; }
static void xt_close(void *d, struct xdg_toplevel *xt) { (void)d;(void)xt; running = false; }
static const struct xdg_toplevel_listener xt_listener = { .configure = xt_conf, .close = xt_close };

static void reg_global(void *d, struct wl_registry *reg, uint32_t name, const char *iface, uint32_t ver) {
    (void)d;(void)ver;
    if (!strcmp(iface, "wl_compositor")) compositor = wl_registry_bind(reg, name, &wl_compositor_interface, 1);
    else if (!strcmp(iface, "wl_shm")) shm = wl_registry_bind(reg, name, &wl_shm_interface, 1);
    else if (!strcmp(iface, "xdg_wm_base")) {
        wm_base = wl_registry_bind(reg, name, &xdg_wm_base_interface, 1);
        xdg_wm_base_add_listener(wm_base, &wm_listener, NULL);
    } else if (!strcmp(iface, "wl_seat")) {
        seat = wl_registry_bind(reg, name, &wl_seat_interface, 1);
        wl_seat_add_listener(seat, &seat_listener, NULL);
    }
}
static void reg_remove(void *d, struct wl_registry *r, uint32_t n) { (void)d;(void)r;(void)n; }
static const struct wl_registry_listener reg_listener = { .global = reg_global, .global_remove = reg_remove };

static void draw_wallpaper(uint32_t *buf, int mode) {
    for (int y = 0; y < WIN_H; y++) {
        uint32_t r = mode == 0 ? (24 + (y * 28) / WIN_H) : (210 + (y * 25) / WIN_H);
        uint32_t g = mode == 0 ? (34 + (y * 55) / WIN_H) : (222 + (y * 20) / WIN_H);
        uint32_t b = mode == 0 ? (58 + (y * 85) / WIN_H) : (238 + (y * 12) / WIN_H);
        uint32_t col = 0xff000000u | (r << 16) | (g << 8) | b;
        for (int x = 0; x < WIN_W; x++) buf[y * WIN_W + x] = col;
    }
}

int main(void) {
    { struct timespec ts = {0, 100000000}; for (int _w = 0; _w < 20 && !(display = wl_display_connect(NULL)); _w++) nanosleep(&ts, NULL); }
    if (!display) { fprintf(stderr, "wl_display_connect failed\n"); return 1; }
    struct wl_registry *reg = wl_display_get_registry(display);
    wl_registry_add_listener(reg, &reg_listener, NULL);
    wl_display_roundtrip(display);
    wl_display_roundtrip(display);

    surface = wl_compositor_create_surface(compositor);
    xdg_surf = xdg_wm_base_get_xdg_surface(wm_base, surface);
    xdg_surface_add_listener(xdg_surf, &xs_listener, NULL);
    xdg_top = xdg_surface_get_toplevel(xdg_surf);
    xdg_toplevel_add_listener(xdg_top, &xt_listener, NULL);
    xdg_toplevel_set_title(xdg_top, "Y-SWAY Freeway Desktop");
    wl_surface_commit(surface);
    while (!configured) wl_display_dispatch(display);

    size_t stride = WIN_W * 4, size = stride * WIN_H;
    char tmpl[] = "/tmp/mu-desktop-XXXXXX";
    int fd = mkstemp(tmpl);
    unlink(tmpl);
    if (ftruncate(fd, (off_t)(size * 2)) < 0) return 1;
    uint8_t *base = mmap(NULL, size * 2, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    struct wl_shm_pool *pool = wl_shm_create_pool(shm, fd, (int32_t)(size * 2));
    for (int i = 0; i < 2; i++) {
        pix[i] = (uint32_t *)(base + i * size);
        buffers[i] = wl_shm_pool_create_buffer(pool, (int32_t)(i * size), WIN_W, WIN_H, (int32_t)stride, WL_SHM_FORMAT_XRGB8888);
    }
    wl_shm_pool_destroy(pool);
    close(fd);

    mu_init(&mu_ctx);
    mu_ctx.text_width = text_width_cb;
    mu_ctx.text_height = text_height_cb;
    apply_theme(&mu_ctx, theme_mode);

    while (running) {
        while (wl_display_prepare_read(display) != 0)
            wl_display_dispatch_pending(display);
        wl_display_flush(display);
        struct pollfd pfd = { .fd = wl_display_get_fd(display), .events = POLLIN };
        if (poll(&pfd, 1, 250) > 0) wl_display_read_events(display);
        else wl_display_cancel_read(display);
        wl_display_dispatch_pending(display);

        mu_begin(&mu_ctx);
        app_finder_window(&mu_ctx);
        terminal_window(&mu_ctx);
        file_manager_window(&mu_ctx);
        notes_window(&mu_ctx);
        settings_window(&mu_ctx);
        desktop_shell(&mu_ctx);
        mu_end(&mu_ctx);

        pixels = pix[cur_buf];
        draw_wallpaper(pixels, theme_mode);
        clip_rect = mu_rect(0, 0, WIN_W, WIN_H);

        mu_Command *cmd = NULL;
        while (mu_next_command(&mu_ctx, &cmd)) {
            switch (cmd->type) {
                case MU_COMMAND_TEXT: draw_text(cmd->text.str, cmd->text.pos, cmd->text.color); break;
                case MU_COMMAND_RECT: draw_rect(cmd->rect.rect, cmd->rect.color); break;
                case MU_COMMAND_ICON: draw_icon(cmd->icon.id, cmd->icon.rect, cmd->icon.color); break;
                case MU_COMMAND_CLIP: clip_rect = cmd->clip.rect; break;
            }
        }
        wl_surface_attach(surface, buffers[cur_buf], 0, 0);
        wl_surface_damage(surface, 0, 0, WIN_W, WIN_H);
        wl_surface_commit(surface);
	wl_display_flush(display);
	cur_buf ^= 1;
        { struct timespec _ft = {0, 16000000}; nanosleep(&_ft, NULL); }
	}
	return 0;
       }
