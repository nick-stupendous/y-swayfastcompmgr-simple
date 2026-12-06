#include <ctype.h>
struct AppEntry { char name[64]; char exec[128]; };
static struct AppEntry sys_apps[512];
static int sys_app_count = 0;
static bool show_app_finder = true;
static bool show_term = false;
static char app_filter[64] = "";
static char term_hist[32][256];
static int term_hist_count = 0;
static int term_hist_idx = -1;
static int term_arrow_req = 0; /* -1 = Up, +1 = Down */
static char term_out[8192] = "Y-SWAY Built-in Shell (type a command below and press Enter)\n$ ";

static int cmp_app(const void *a, const void *b) {
    return strcasecmp(((const struct AppEntry *)a)->name, ((const struct AppEntry *)b)->name);
}

static void scan_dir_apps(const char *dir) {
    DIR *d = opendir(dir);
    if (!d) return;
    struct dirent *ent;
    while ((ent = readdir(d)) != NULL && sys_app_count < 512) {
        if (!strstr(ent->d_name, ".desktop")) continue;
        char path[512];
        snprintf(path, sizeof(path), "%s/%s", dir, ent->d_name);
        FILE *f = fopen(path, "r");
        if (!f) continue;
        char line[256], name[64] = "", exec[128] = "";
        bool nodisp = false;
        while (fgets(line, sizeof(line), f)) {
            line[strcspn(line, "\r\n")] = 0;
            if (!strncmp(line, "Name=", 5) && !name[0]) { strncpy(name, line + 5, 63); name[63] = 0; }
            else if (!strncmp(line, "Exec=", 5) && !exec[0]) {
                strncpy(exec, line + 5, 127); exec[127] = 0;
                char *pct = strchr(exec, '%'); if (pct) *pct = 0;
            } else if (!strcmp(line, "NoDisplay=true") || !strcmp(line, "Hidden=true")) nodisp = true;
        }
        fclose(f);
        if (!nodisp && name[0] && exec[0]) {
            bool dup = false;
            for (int k = 0; k < sys_app_count; k++) if (!strcasecmp(sys_apps[k].name, name)) { dup = true; break; }
            if (!dup) {
                strcpy(sys_apps[sys_app_count].name, name);
                strcpy(sys_apps[sys_app_count].exec, exec);
                sys_app_count++;
            }
        }
    }
    closedir(d);
}

static void scan_desktop_apps(void) {
    if (sys_app_count > 0) return;
    char home_apps[512];
    const char *home = getenv("HOME");
    if (home) { snprintf(home_apps, sizeof(home_apps), "%s/.local/share/applications", home); scan_dir_apps(home_apps); }
    scan_dir_apps("/usr/share/applications");
    scan_dir_apps("/usr/local/share/applications");
    scan_dir_apps("/var/lib/flatpak/exports/share/applications");
    scan_dir_apps("/var/lib/snapd/desktop/applications");
    if (sys_app_count > 1) qsort(sys_apps, sys_app_count, sizeof(struct AppEntry), cmp_app);
}

static void run_term_cmd(const char *cmd) {
    if (cmd[0] && (term_hist_count == 0 || strcmp(term_hist[(term_hist_count - 1) % 32], cmd) != 0)) {
        strncpy(term_hist[term_hist_count % 32], cmd, 255);
        term_hist[term_hist_count % 32][255] = 0;
        term_hist_count++;
    }
    term_hist_idx = -1;
    strncat(term_out, cmd, sizeof(term_out) - strlen(term_out) - 1);
    strncat(term_out, "\n", sizeof(term_out) - strlen(term_out) - 1);
    char full[512];
    snprintf(full, sizeof(full), "cd \"%s\" &&  GDK_BACKEND=wayland QT_QPA_PLATFORM=wayland %s 2>&1", cwd_path, cmd);
    FILE *p = popen(full, "r");
    if (p) {
        char buf[256];
        while (fgets(buf, sizeof(buf), p)) {
            if (strlen(term_out) + strlen(buf) + 16 >= sizeof(term_out))
                memmove(term_out, term_out + 2048, strlen(term_out) - 2048 + 1);
            strncat(term_out, buf, sizeof(term_out) - strlen(term_out) - 1);
        }
        pclose(p);
    }
    strncat(term_out, "$ ", sizeof(term_out) - strlen(term_out) - 1);
}

static void launch_app_cmd(const char *exec_cmd) {
    char cmd[512], bg[1024];
    strncpy(cmd, exec_cmd, sizeof(cmd) - 1); cmd[sizeof(cmd) - 1] = 0;
    if (strstr(cmd, "firefox")) {
        snprintf(bg, sizeof(bg), "mkdir -p /tmp/ff-ysw && env -u LD_LIBRARY_PATH -u DISPLAY MOZ_ENABLE_WAYLAND=1 %s --no-remote --profile /tmp/ff-ysw >/tmp/ysw-app.log 2>&1 &", cmd);
    } else if (strstr(cmd, "chrome") || strstr(cmd, "chromium") || strstr(cmd, "brave") || strstr(cmd, "vivaldi")) {
        snprintf(bg, sizeof(bg), "env -u LD_LIBRARY_PATH -u DISPLAY %s --ozone-platform=wayland --disable-features=AudioServiceOutOfProcess --class=BraveYSW --user-data-dir=/tmp/brave-ysw --no-first-run >/tmp/ysw-app.log 2>&1 &", cmd);
    } else if (strstr(cmd, "libreoffice") || strstr(cmd, "soffice") || strstr(cmd, "lowriter") || strstr(cmd, "localc") || strstr(cmd, "loimpress")) {
        snprintf(bg, sizeof(bg), "env -u LD_LIBRARY_PATH -u DISPLAY GDK_BACKEND=wayland SAL_USE_VCLPLUGIN=gtk3 %s -env:UserInstallation=file:///tmp/lo-ysw --norestore >/tmp/ysw-app.log 2>&1 &", cmd);
    } else if (strstr(cmd, "code") || strstr(cmd, "codium") || strstr(cmd, "obsidian") || strstr(cmd, "discord")) {
        snprintf(bg, sizeof(bg), "env -u LD_LIBRARY_PATH -u DISPLAY %s --ozone-platform=wayland --user-data-dir=/tmp/elec-ysw >/tmp/ysw-app.log 2>&1 &", cmd);
    } else if (strstr(cmd, "mousepad")) {
        snprintf(bg, sizeof(bg), "env -u LD_LIBRARY_PATH -u DISPLAY GDK_BACKEND=wayland %s --disable-server >/tmp/ysw-app.log 2>&1 &", cmd);
    } else {
        snprintf(bg, sizeof(bg), "INNER_X=$(ls /tmp/.X11-unix/ 2>/dev/null | sed 's/^X/:/' | grep -v '^:0$' | sort -V | tail -1); env -u LD_LIBRARY_PATH DISPLAY=\"$INNER_X\" GDK_BACKEND=wayland QT_QPA_PLATFORM=wayland %s >/tmp/ysw-app.log 2>&1 &", cmd);
    }
    if (system(bg) < 0) {}
}
static void app_finder_window(mu_Context *ctx) {
    if (!show_app_finder) return;
    scan_desktop_apps();
    if (mu_begin_window_ex(ctx, "App Finder", mu_rect(24, 36, 320, 560), MU_OPT_NOCLOSE)) {
        mu_layout_row(ctx, 2, (int[]){ 54, -1 }, 0);
        mu_label(ctx, "Search:");
        static bool af_foc = false; if (!af_foc) { mu_set_focus(ctx, mu_get_id(ctx, app_filter, sizeof(app_filter))); af_foc = true; }
        mu_textbox(ctx, app_filter, sizeof(app_filter));
        mu_layout_row(ctx, 1, (int[]){ -1 }, 26);
        if (mu_button(ctx, "Open Web Browser (Wayland)")) {
            launch_app_cmd("brave-browser");
        }
        mu_layout_row(ctx, 1, (int[]){ -1 }, -1);
        mu_begin_panel(ctx, "AppList");
        for (int i = 0; i < sys_app_count; i++) {
            if (app_filter[0] && !strcasestr(sys_apps[i].name, app_filter)) continue;
            mu_layout_row(ctx, 1, (int[]){ -1 }, 26);
            if (mu_button(ctx, sys_apps[i].name)) {
                launch_app_cmd(sys_apps[i].exec);
            }
        }
        mu_end_panel(ctx);
        mu_end_window(ctx);
    } else show_app_finder = false;
}

static bool term_max = false;
static mu_Rect term_saved = { 360, 48, 620, 420 };
static bool draw_win_controls(mu_Context *ctx, mu_Container *cnt, bool *is_max, mu_Rect *saved, bool *show_flag) {
    if (!cnt) return false;
    mu_Rect r = cnt->rect;
    int bw = 18, bh = 18, by = r.y + 3;
    mu_Rect r_min = { r.x + r.w - bw*3 - 10, by, bw, bh };
    mu_Rect r_max = { r.x + r.w - bw*2 - 7,  by, bw, bh };
    /* Draw Minimize (_) and Maximize (□) buttons in titlebar */
    mu_draw_rect(ctx, r_min, mu_color(245, 158, 11, 255));
    mu_draw_text(ctx, ctx->style->font, "_", 1, mu_vec2(r_min.x + 5, r_min.y + 1), mu_color(255,255,255,255));
    mu_draw_rect(ctx, r_max, mu_color(16, 185, 129, 255));
    mu_draw_text(ctx, ctx->style->font, "o", 1, mu_vec2(r_max.x + 5, r_max.y + 1), mu_color(255,255,255,255));
    if (ctx->mouse_pressed == MU_MOUSE_LEFT) {
        if (ctx->mouse_pos.x >= r_min.x && ctx->mouse_pos.x < r_min.x + bw &&
            ctx->mouse_pos.y >= r_min.y && ctx->mouse_pos.y < r_min.y + bh) {
            if (show_flag) *show_flag = false;
            return true;
        }
        if (ctx->mouse_pos.x >= r_max.x && ctx->mouse_pos.x < r_max.x + bw &&
            ctx->mouse_pos.y >= r_max.y && ctx->mouse_pos.y < r_max.y + bh) {
            if (!*is_max) { *saved = cnt->rect; cnt->rect = mu_rect(0, 0, WIN_W, WIN_H - 38); *is_max = true; }
            else { cnt->rect = *saved; *is_max = false; }
            return true;
        }
    }
    return false;
}
static void terminal_window(mu_Context *ctx) {
    return;
    if (mu_begin_window_ex(ctx, "Terminal (Built-in)", mu_rect(340, 24, 650, 320), 0)) {
        mu_layout_row(ctx, 1, (int[]){ -1 }, -34);
        mu_begin_panel(ctx, "TermScroll");
        mu_Container *pan = mu_get_current_container(ctx);
        mu_layout_row(ctx, 1, (int[]){ -1 }, -1);
        mu_text(ctx, term_out);
        pan->scroll.y = pan->content_size.y;
        mu_end_panel(ctx);

        static char tin[256];
        if (term_arrow_req != 0 && term_hist_count > 0) {
            int max_h = term_hist_count < 32 ? term_hist_count : 32;
            if (term_arrow_req < 0) {
                if (term_hist_idx < 0) term_hist_idx = term_hist_count - 1;
                else if (term_hist_count - term_hist_idx < max_h) term_hist_idx--;
            } else if (term_hist_idx >= 0) {
                term_hist_idx++;
                if (term_hist_idx >= term_hist_count) term_hist_idx = -1;
            }
            if (term_hist_idx >= 0) strcpy(tin, term_hist[term_hist_idx % 32]);
            else tin[0] = 0;
            term_arrow_req = 0;
        }
        mu_layout_row(ctx, 2, (int[]){ -70, -1 }, 0);
        static bool tin_focused = false; if (!tin_focused) { mu_set_focus(ctx, mu_get_id(ctx, tin, sizeof(tin))); tin_focused = true; }
        int sub = (mu_textbox(ctx, tin, sizeof(tin)) & MU_RES_SUBMIT);
        if ((mu_button(ctx, "Run") || sub) && tin[0]) {
            run_term_cmd(tin);
            tin[0] = 0;
        }
        mu_end_window(ctx);
    } else show_term = false;
}
