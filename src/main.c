/* SPDX-License-Identifier: MIT
 *
 * crawl-cz: an unofficial Dungeon Crawl Stone Soup front end for the
 * M5Stack CardputerZero.
 *
 * Runs the distro's console Crawl (/usr/games/crawl, Debian package
 * "crawl") in an 80x24 terminal drawn directly on the 320x170 framebuffer.
 * Crawl itself is not part of this program.
 *
 *   Fit    4x7 px cells: the whole 80x24 screen (320x168)
 *   Medium map at 5x8, full stats panel beside it, 4 message lines
 *   Large  map at 6x10, squeezed stats and wrapped messages beside it
 *   XL     map at 8x13 around the player, key stats, 2 message lines
 *
 * Full-screen menus and text are shown on their own in the zoom font.
 */
#define _DEFAULT_SOURCE
#define _XOPEN_SOURCE 700
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pty.h>
#include <pwd.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include <vterm.h>

#include "fb.h"
#include "fonts.h"
#include "input.h"
#include "tiles.h"

#ifndef CZ_VERSION
#define CZ_VERSION "dev"
#endif

#define TERM_COLS 80
#define TERM_ROWS 24
#define CRAWL_BIN "/usr/games/crawl"
#define ESC_HOLD_MS 1200
#define TAB_HOLD_MS 450

/* ---------- colours ---------- */
#define C_BG      0x000000
#define C_FG      0xc8c8c8
#define C_ACCENT  0xffb000
#define C_DIM     0x707070
#define C_PANEL   0x1c1c24
#define C_SEL     0x3a2a00

static const uint32_t palette16[16] = {
    0x000000, 0xcc3333, 0x33bb33, 0xc8a000, 0x3b6eff, 0xbb44cc, 0x22b5c8, 0xc8c8c8,
    0x666666, 0xff6655, 0x66ff66, 0xffee55, 0x77aaff, 0xff77ff, 0x66ffff, 0xffffff,
};

/* ---------- state ---------- */
typedef enum { V_FIT, V_MEDIUM, V_LARGE, V_XL, V_COUNT } view_t;
typedef enum { S_MENU, S_HELP, S_TERM, S_OVERLAY, S_INSTALL } screen_t;

static fb_t g_fb;
static input_t g_in;
static int g_headless;
static volatile sig_atomic_t g_quit;

static VTerm *g_vt;
static VTermScreen *g_vs;
static int g_pty = -1;
static pid_t g_child = -1;
static VTermPos g_cursor;
static int g_cursor_visible = 1;
static int g_dirty = 1;
static view_t g_view = V_FIT;
static int g_vx, g_vy;                 /* top-left of the zoomed map window */
static screen_t g_screen = S_MENU;
static int g_menu_sel;
static int g_overlay_sel;
static char g_toast[64];
static long g_toast_until;
static long g_esc_down_at = -1;
static long g_tab_down_at = -1;        /* plain Tab held: zoom after TAB_HOLD_MS */
static int g_tab_hold_fired;
static int g_esc_hold_fired;
static char g_status_msg[96];
static int g_seen_game;                /* the game screen has appeared this session */
static int g_table_wrapped;            /* last text layout had to wrap a table row */
static int g_ended;                    /* session over, waiting for a key */
static int g_tiles;                    /* the session is crawl-tiles, not the terminal */

static long now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1000L + ts.tv_nsec / 1000000L;
}

static void toast(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(g_toast, sizeof g_toast, fmt, ap);
    va_end(ap);
    g_toast_until = now_ms() + 1400;
    g_dirty = 1;
}

/* ---------- drawing ---------- */
static const glyph_t *find_glyph(const font_t *f, uint32_t cp)
{
    int lo = 0, hi = f->count - 1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        if (f->glyphs[mid].cp == cp) return &f->glyphs[mid];
        if (f->glyphs[mid].cp < cp) lo = mid + 1; else hi = mid - 1;
    }
    return NULL;
}

/* Box drawing is drawn to the full cell so lines join across line spacing.
 * Returns arms as bits: 1 left, 2 right, 4 up, 8 down; 0 if not a box char. */
static int box_arms(uint32_t cp)
{
    switch (cp) {
    case 0x2500: case 0x2501: case 0x2550: return 1 | 2;
    case 0x2502: case 0x2503: case 0x2551: return 4 | 8;
    case 0x250C: case 0x250F: case 0x2554: case 0x256D: return 2 | 8;
    case 0x2510: case 0x2513: case 0x2557: case 0x256E: return 1 | 8;
    case 0x2514: case 0x2517: case 0x255A: case 0x2570: return 2 | 4;
    case 0x2518: case 0x251B: case 0x255D: case 0x256F: return 1 | 4;
    case 0x251C: case 0x2523: case 0x2560: return 2 | 4 | 8;
    case 0x2524: case 0x252B: case 0x2563: return 1 | 4 | 8;
    case 0x252C: case 0x2533: case 0x2566: return 1 | 2 | 8;
    case 0x2534: case 0x253B: case 0x2569: return 1 | 2 | 4;
    case 0x253C: case 0x254B: case 0x256C: return 1 | 2 | 4 | 8;
    }
    return 0;
}

static int draw_special(int x, int y, int cw, int chh, uint32_t cp, uint32_t fg)
{
    int arms = box_arms(cp);
    int cx = x + (cw - 1) / 2, cy = y + (chh - 1) / 2;
    if (arms) {
        if (arms & 1) fb_rect(&g_fb, x, cy, cx - x + 1, 1, fg);
        if (arms & 2) fb_rect(&g_fb, cx, cy, x + cw - cx, 1, fg);
        if (arms & 4) fb_rect(&g_fb, cx, y, 1, cy - y + 1, fg);
        if (arms & 8) fb_rect(&g_fb, cx, cy, 1, y + chh - cy, fg);
        return 1;
    }
    if (cp == 0x2588) { fb_rect(&g_fb, x, y, cw, chh, fg); return 1; }
    if (cp >= 0x2591 && cp <= 0x2593) {
        for (int yy = 0; yy < chh; yy++)
            for (int xx = 0; xx < cw; xx++) {
                int on = cp == 0x2592 ? ((xx + yy) & 1)
                       : cp == 0x2591 ? ((xx & 1) && !(yy & 1)) : !((xx & 1) && !(yy & 1));
                if (on && x + xx >= 0 && x + xx < SCREEN_W && y + yy >= 0 && y + yy < SCREEN_H)
                    g_fb.px[(y + yy) * SCREEN_W + x + xx] = fg;
            }
        return 1;
    }
    return 0;
}

/* Draw one cell of size cw x ch; the glyph sits at the top-left. */
static void draw_cell(const font_t *f, int x, int y, int cw, int chh, uint32_t cp,
                      uint32_t fg, uint32_t bg, int underline)
{
    fb_rect(&g_fb, x, y, cw, chh, bg);
    if (cp > ' ' && !draw_special(x, y, cw, chh, cp, fg)) {
        const glyph_t *g = find_glyph(f, cp);
        if (!g) g = find_glyph(f, '?');
        if (g) {
            for (int r = 0; r < f->h && r < chh; r++) {
                uint8_t bits = g->rows[r];
                if (!bits) continue;
                int py = y + r;
                if (py < 0 || py >= SCREEN_H) continue;
                for (int c = 0; c < f->w; c++)
                    if (bits & (0x80 >> c)) {
                        int px = x + c;
                        if (px >= 0 && px < SCREEN_W) g_fb.px[py * SCREEN_W + px] = fg;
                    }
            }
        }
    }
    if (underline) fb_rect(&g_fb, x, y + chh - 1, cw, 1, fg);
}

static int draw_text(const font_t *f, int x, int y, const char *s, uint32_t fg, uint32_t bg)
{
    for (; *s; s++, x += f->w) draw_cell(f, x, y, f->w, f->h, (unsigned char)*s, fg, bg, 0);
    return x;
}

static void draw_text_center(const font_t *f, int y, const char *s, uint32_t fg, uint32_t bg)
{
    int w = (int)strlen(s) * f->w;
    draw_text(f, (SCREEN_W - w) / 2, y, s, fg, bg);
}

/* ---------- terminal ---------- */
static uint32_t vcolor_rgb(VTermColor c, int fg)
{
    if (fg ? VTERM_COLOR_IS_DEFAULT_FG(&c) : VTERM_COLOR_IS_DEFAULT_BG(&c))
        return fg ? C_FG : C_BG;
    if (VTERM_COLOR_IS_INDEXED(&c) && c.indexed.idx < 16) return palette16[c.indexed.idx];
    vterm_screen_convert_color_to_rgb(g_vs, &c);
    return ((uint32_t)c.rgb.red << 16) | ((uint32_t)c.rgb.green << 8) | c.rgb.blue;
}

static int cb_damage(VTermRect r, void *u) { (void)r; (void)u; g_dirty = 1; return 1; }
static int cb_movecursor(VTermPos pos, VTermPos old, int visible, void *u)
{
    (void)old; (void)u;
    g_cursor = pos;
    g_cursor_visible = visible;
    g_dirty = 1;
    return 1;
}
static int cb_settermprop(VTermProp p, VTermValue *v, void *u)
{
    (void)u;
    if (p == VTERM_PROP_CURSORVISIBLE) { g_cursor_visible = v->boolean; g_dirty = 1; }
    return 1;
}
static int cb_bell(void *u) { (void)u; return 1; }

static VTermScreenCallbacks screen_cbs = {
    .damage = cb_damage,
    .movecursor = cb_movecursor,
    .settermprop = cb_settermprop,
    .bell = cb_bell,
};

static void vt_output(const char *s, size_t len, void *u)
{
    (void)u;
    while (len > 0 && g_pty >= 0) {
        ssize_t w = write(g_pty, s, len);
        if (w < 0) { if (errno == EINTR || errno == EAGAIN) continue; break; }
        s += w; len -= (size_t)w;
    }
}

static void term_init(void)
{
    g_vt = vterm_new(TERM_ROWS, TERM_COLS);
    vterm_set_utf8(g_vt, 1);
    vterm_output_set_callback(g_vt, vt_output, NULL);
    g_vs = vterm_obtain_screen(g_vt);
    vterm_screen_set_callbacks(g_vs, &screen_cbs, NULL);
    VTermState *st = vterm_obtain_state(g_vt);
    vterm_state_set_bold_highbright(st, 1);
    for (int i = 0; i < 16; i++) {
        VTermColor c;
        vterm_color_rgb(&c, (palette16[i] >> 16) & 0xff, (palette16[i] >> 8) & 0xff, palette16[i] & 0xff);
        vterm_state_set_palette_color(st, i, &c);
    }
    vterm_screen_reset(g_vs, 1);
}

static void term_reset(void)
{
    vterm_screen_reset(g_vs, 1);
    g_cursor.row = g_cursor.col = 0;
    g_cursor_visible = 1;
    g_vx = g_vy = 0;
}

static void term_send(const char *s, size_t n) { vt_output(s, n, NULL); }

static const char *home_dir(void)
{
    const char *h = getenv("HOME");
    if (h && *h) return h;
    struct passwd *pw = getpwuid(getuid());
    return pw ? pw->pw_dir : "/tmp";
}

static int start_session(char *const argv[])
{
    struct winsize ws = {.ws_row = TERM_ROWS, .ws_col = TERM_COLS,
                         .ws_xpixel = TERM_COLS * 4, .ws_ypixel = TERM_ROWS * 7};
    int master;
    term_reset();
    pid_t pid = forkpty(&master, NULL, NULL, &ws);
    if (pid < 0) {
        snprintf(g_status_msg, sizeof g_status_msg, "Could not open a terminal (%s)", strerror(errno));
        return -1;
    }
    if (pid == 0) {
        setenv("TERM", "xterm-256color", 1);
        setenv("COLORTERM", "truecolor", 1);
        unsetenv("COLUMNS");
        unsetenv("LINES");
        if (chdir(home_dir()) != 0) { /* not fatal */ }
        execvp(argv[0], argv);
        fprintf(stderr, "\r\ncrawl-cz: cannot run %s: %s\r\n", argv[0], strerror(errno));
        sleep(3);
        _exit(127);
    }
    fcntl(master, F_SETFL, fcntl(master, F_GETFL) | O_NONBLOCK);
    fcntl(master, F_SETFD, FD_CLOEXEC);
    g_pty = master;
    g_child = pid;
    g_ended = 0;
    g_seen_game = 0;
    g_screen = S_TERM;
    g_dirty = 1;
    return 0;
}

static void end_session(int kill_child)
{
    if (g_tiles) {
        tiles_stop();
        g_tiles = 0;
        g_screen = S_MENU;
        g_dirty = 1;
        return;
    }
    if (g_child > 0) {
        if (kill_child) {
            kill(g_child, SIGHUP);
            for (int i = 0; i < 20; i++) {
                if (waitpid(g_child, NULL, WNOHANG) == g_child) { g_child = -1; break; }
                usleep(50000);
            }
            if (g_child > 0) { kill(g_child, SIGKILL); waitpid(g_child, NULL, 0); }
        } else {
            waitpid(g_child, NULL, 0);
        }
    }
    g_child = -1;
    if (g_pty >= 0) close(g_pty);
    g_pty = -1;
    g_screen = S_MENU;
    g_dirty = 1;
}

static const char *crawl_bin(void)
{
    const char *b = getenv("CZ_CRAWL");          /* testing override */
    return b && *b ? b : CRAWL_BIN;
}

/* ---------- installing missing packages ----------
 * If Crawl or the tiles packages are missing (e.g. the .deb was installed
 * with dpkg -i, or without Recommends), offer to install them with apt-get.
 * apt runs in the terminal view so its progress, and a sudo password prompt
 * if one is needed, are visible. */
enum { INST_NONE, INST_CRAWL, INST_TILES };
static int g_install_what;        /* shown on the S_INSTALL screen */
static int g_install_running;     /* the terminal session is the installer */
static view_t g_install_saved_view;

static const char *install_pkgs(int what)
{
    return what == INST_TILES ? "crawl crawl-tiles xvfb libx11-6 libxext6 libxtst6" : "crawl";
}

/* Launchers that sandbox apps set "no new privileges", and then sudo can't
 * work at all: say so instead of offering an install that will fail. */
static int can_install(void)
{
    if (getenv("CZ_NO_NEW_PRIVS")) return 0;         /* testing */
    if (getuid() == 0) return 1;
    FILE *f = fopen("/proc/self/status", "r");
    char line[128];
    int nnp = 0;
    if (f) {
        while (fgets(line, sizeof line, f))
            if (!strncmp(line, "NoNewPrivs:", 11)) nnp = atoi(line + 11);
        fclose(f);
    }
    return !nnp;
}

static void ask_install(int what)
{
    g_install_what = what;
    g_status_msg[0] = 0;
    g_screen = S_INSTALL;
    g_dirty = 1;
}

static int start_session(char *const argv[]);

static void run_install(void)
{
    static char script[1024];
    snprintf(script, sizeof script,
        "P='%s'\n"
        "echo 'Installing: '\"$P\"; echo\n"
        "if [ \"$(id -u)\" = 0 ]; then S=; else S=sudo; fi\n"
        "$S apt-get update && $S env DEBIAN_FRONTEND=noninteractive apt-get install -y $P\n"
        "rc=$?\n"
        "echo\n"
        "if [ $rc = 0 ]; then echo 'Done. Press any key.';\n"
        "else echo \"Install failed (code $rc). Check Wi-Fi, or run in a terminal:\"; "
        "echo \"  sudo apt install $P\"; fi\n",
        install_pkgs(g_install_what));
    char *argv[] = {"/bin/sh", "-c", script, NULL};
    g_install_saved_view = g_view;
    g_view = V_FIT;                 /* plain 80x24: apt isn't Crawl's layout */
    if (start_session(argv) == 0) g_install_running = g_install_what;
    else g_view = g_install_saved_view;
}

static void launch_tiles(void);
static void launch_crawl_now(void);

/* After the installer's terminal is dismissed: back to the menu, and start
 * the game that was asked for if it is now installed. */
static void install_finished(void)
{
    int what = g_install_running;
    g_install_running = INST_NONE;
    g_view = g_install_saved_view;
    g_screen = S_MENU;
    if (what == INST_TILES && !tiles_missing()) launch_tiles();
    else if (what == INST_CRAWL && access(crawl_bin(), X_OK) == 0) launch_crawl_now();
}

static void render_install(void)
{
    fb_clear(&g_fb, C_BG);
    const font_t *f = &font_medium;
    int tiles = g_install_what == INST_TILES;
    fb_rect(&g_fb, 0, 0, SCREEN_W, 11, C_PANEL);
    draw_text(f, 4, 2, tiles ? "INSTALL TILES" : "INSTALL CRAWL", C_ACCENT, C_PANEL);
    const char *l_tiles[] = {
        "Tiles mode needs Debian's graphical Crawl",
        "(crawl-tiles) and a virtual display (xvfb).",
        "They aren't installed yet.",
        "",
        "Install them now with apt? This needs Wi-Fi",
        "and downloads roughly 40-60 MB. It can take",
        "a few minutes. If asked, type your password.",
    };
    const char *l_crawl[] = {
        "Dungeon Crawl Stone Soup itself (Debian's",
        "crawl package) isn't installed yet.",
        "",
        "Install it now with apt? This needs Wi-Fi",
        "and downloads about 15-25 MB. If asked,",
        "type your password.",
    };
    const char *l_blocked[] = {
        tiles ? "Tiles mode needs crawl-tiles and xvfb, which" : "Debian's crawl package isn't installed yet,",
        tiles ? "aren't installed yet, and the launcher doesn't" : "and the launcher doesn't let apps use sudo",
        tiles ? "let apps use sudo to install them." : "to install it.",
        "",
        "Reinstall DCSS from the App Store: version 1.5",
        "and later installs everything it needs. Or, in",
        "a terminal or over ssh, run:",
        tiles ? "  sudo apt install crawl-tiles xvfb libxtst6" : "  sudo apt install crawl",
    };
    int ok = can_install();
    const char **l = !ok ? l_blocked : tiles ? l_tiles : l_crawl;
    int n = !ok ? (int)(sizeof l_blocked / sizeof *l_blocked)
          : tiles ? (int)(sizeof l_tiles / sizeof *l_tiles) : (int)(sizeof l_crawl / sizeof *l_crawl);
    for (int i = 0; i < n; i++) draw_text(f, 8, 18 + i * 11, l[i], C_FG, C_BG);
    const char *opt = ok ? "Enter: install      Esc: back" : "Esc or Enter: back";
    int w = (int)strlen(opt) * font_large.w + 16;
    int x = (SCREEN_W - w) / 2, y = SCREEN_H - font_large.h - 18;
    fb_rect(&g_fb, x, y - 3, w, font_large.h + 6, C_SEL);
    draw_text(&font_large, x + 8, y, opt, 0xffffff, C_SEL);
}

static void launch_crawl(void)
{
    const char *bin = crawl_bin();
    if (access(bin, X_OK) != 0) {
        ask_install(INST_CRAWL);
        return;
    }
    launch_crawl_now();
}

static void launch_crawl_now(void)
{
    const char *bin = crawl_bin();
    char *argv[] = {(char *)bin, NULL};
    if (start_session(argv) == 0) toast("Hold Tab: zoom   hold Esc: menu");
}

static void launch_tiles(void)
{
    char err[96];
    if (tiles_missing() && !getenv("CZ_NO_INSTALL")) { ask_install(INST_TILES); return; }
    if (tiles_start(err, sizeof err) != 0) {
        snprintf(g_status_msg, sizeof g_status_msg, "%s", err);
        g_dirty = 1;
        return;
    }
    g_tiles = 1;
    g_ended = 0;
    g_screen = S_TERM;
    g_dirty = 1;
    toast("Hold Tab: zoom   hold Esc: menu");
}

/* ---------- key -> terminal bytes ---------- */
static void send_key_to_term(const key_event_t *k)
{
    char buf[16];
    int n = 0;
    VTermModifier vm = VTERM_MOD_NONE;
    if (k->mods & MOD_CTRL) vm |= VTERM_MOD_CTRL;
    if (k->mods & MOD_ALT) vm |= VTERM_MOD_ALT;
    if (k->mods & MOD_SHIFT) vm |= VTERM_MOD_SHIFT;

    switch (k->type) {
    case K_CHAR: {
        uint32_t c = k->ch;
        if (k->mods & MOD_ALT) buf[n++] = 0x1b;           /* Meta = ESC prefix */
        if ((k->mods & MOD_CTRL) && c < 128) {
            if (c >= 'a' && c <= 'z') c -= 'a' - 1;
            else if (c >= '@' && c <= '_') c -= '@';
            else if (c == ' ') c = 0;
            buf[n++] = (char)c;
        } else if (c < 0x80) {
            buf[n++] = (char)c;
        } else {                                          /* UTF-8 */
            if (c < 0x800) { buf[n++] = (char)(0xc0 | (c >> 6)); }
            else { buf[n++] = (char)(0xe0 | (c >> 12)); buf[n++] = (char)(0x80 | ((c >> 6) & 0x3f)); }
            buf[n++] = (char)(0x80 | (c & 0x3f));
        }
        term_send(buf, (size_t)n);
        return;
    }
    case K_ENTER: term_send("\r", 1); return;
    case K_BACKSPACE: term_send("\x7f", 1); return;
    case K_ESC: term_send("\x1b", 1); return;
    case K_TAB: term_send("\t", 1); return;
    /* Arrows go to Crawl as real arrow keys; Shift+arrow runs (H J K L). */
    case K_UP: case K_DOWN: case K_LEFT: case K_RIGHT: {
        static const char run[] = "KJHL";
        static const VTermKey vk[] = {VTERM_KEY_UP, VTERM_KEY_DOWN, VTERM_KEY_LEFT, VTERM_KEY_RIGHT};
        int i = k->type - K_UP;
        if ((k->mods & MOD_SHIFT) && !(k->mods & (MOD_CTRL | MOD_ALT))) { term_send(&run[i], 1); return; }
        vterm_keyboard_key(g_vt, vk[i], vm & ~VTERM_MOD_SHIFT);
        return;
    }
    case K_HOME: vterm_keyboard_key(g_vt, VTERM_KEY_HOME, vm); return;
    case K_END:  vterm_keyboard_key(g_vt, VTERM_KEY_END, vm); return;
    case K_PGUP: vterm_keyboard_key(g_vt, VTERM_KEY_PAGEUP, vm); return;
    case K_PGDN: vterm_keyboard_key(g_vt, VTERM_KEY_PAGEDOWN, vm); return;
    case K_DEL:  vterm_keyboard_key(g_vt, VTERM_KEY_DEL, vm); return;
    }
}

/* ---------- terminal rendering ---------- */
static const font_t *view_font(view_t v)
{
    return v == V_FIT ? &font_small : v == V_MEDIUM ? &font_medium : v == V_LARGE ? &font_large : &font_xl;
}
static int view_cell_h(view_t v) { return v == V_FIT ? 7 : view_font(v)->h; }

static void render_term_cell(const font_t *f, int cw, int chh, int px, int py, int row, int col)
{
    VTermScreenCell cell;
    VTermPos pos = {.row = row, .col = col};
    vterm_screen_get_cell(g_vs, pos, &cell);
    uint32_t fg = vcolor_rgb(cell.fg, 1), bg = vcolor_rgb(cell.bg, 0);
    if (cell.attrs.reverse) { uint32_t t = fg; fg = bg; bg = t; }
    int is_cursor = g_cursor_visible && row == g_cursor.row && col == g_cursor.col;
    if (is_cursor) { bg = fg == C_BG ? C_FG : fg; fg = C_BG; if (bg == C_BG) bg = C_FG; }
    uint32_t cp = cell.chars[0] ? cell.chars[0] : ' ';
    draw_cell(f, px, py, cw, chh, cp, fg, bg, cell.attrs.underline && !is_cursor);
}

/* ---------- Crawl screen layout ----------
 * At 80x24 Crawl's console UI is: the map viewport at the top left (33x17,
 * always centred on the player), the stats panel to its right (starting at
 * the "Health:" column), and the message window below (rows 17..23). Full
 * screen menus (inventory, character creation, help) replace all of it.
 */
static uint32_t cell_ch(int r, int c)
{
    VTermScreenCell cell;
    vterm_screen_get_cell(g_vs, (VTermPos){.row = r, .col = c}, &cell);
    return cell.chars[0] ? cell.chars[0] : ' ';
}

static int match_at(int r, int c, const char *s)
{
    for (; *s; s++, c++)
        if (c >= TERM_COLS || cell_ch(r, c) != (unsigned char)*s) return 0;
    return 1;
}

typedef struct { int hud_x, hud_top, map_w, map_h, msg_top; } layout_t;

static int detect_game(layout_t *L)
{
    for (int r = 0; r < 6; r++)
        for (int c = 20; c < 60; c++) {
            int hp = match_at(r, c, "Health:") ? 1 : match_at(r, c, "HP:") ? 2 : 0;
            if (!hp) continue;
            if (!(match_at(r + 1, c, "Magic:") || match_at(r + 1, c, "MP:"))) continue;
            L->hud_x = c;
            L->hud_top = 0;
            L->map_w = c - 4 > 9 ? c - 4 : c;
            L->msg_top = TERM_ROWS - 7;
            L->map_h = L->msg_top;
            return 1;
        }
    return 0;
}

/* A panel line: cells taken from one terminal row (not necessarily
 * contiguous, since long runs of spaces are squeezed). */
typedef struct { short row, n, indent; short col[TERM_COLS]; } pline_t;

static int is_bar(uint32_t c) { return c == '=' || c == '-' || c == ' ' || c == '.' || c == 0xB7; }

/* Turn terminal row `row`, columns c0..c1-1, into lines of at most `width`
 * cells: runs of 3+ spaces shrink to 2, a trailing bar (====, -----) that
 * doesn't fit is cut, anything else word-wraps with a 2-cell indent. */
static int panel_row(int row, int c0, int c1, int width, int squeeze, pline_t *out, int max)
{
    uint32_t ch[TERM_COLS];
    short cols[TERM_COLS];
    int n = 0, sp = 0;
    for (int c = c0; c < c1 && c < TERM_COLS; c++) {
        ch[c] = cell_ch(row, c);
        if (ch[c] == ' ') { if (++sp <= 2 || !squeeze) cols[n++] = (short)c; }
        else { sp = 0; cols[n++] = (short)c; }
    }
    int keep_cursor = g_cursor_visible && g_cursor.row == row;
    while (n > 0 && ch[cols[n - 1]] == ' ' && !(keep_cursor && cols[n - 1] == g_cursor.col)) n--;
    if (n == 0) return 0;
    if (n > width) {
        int bar = 1;
        for (int i = width; i < n; i++) if (!is_bar(ch[cols[i]])) { bar = 0; break; }
        if (bar) n = width;
    }
    int k = 0, pos = 0, ind = 0;
    while (pos < n && k < max) {
        int w = width - ind, len = n - pos;
        if (len > w) {
            len = w;
            for (int j = w; j > w / 2; j--) if (ch[cols[pos + j]] == ' ') { len = j; break; }
        }
        out[k].row = (short)row;
        out[k].indent = (short)ind;
        out[k].n = (short)len;
        memcpy(out[k].col, cols + pos, sizeof(short) * (size_t)len);
        k++;
        pos += len;
        while (pos < n && ch[cols[pos]] == ' ') pos++;
        ind = 2;
    }
    return k;
}

static void draw_pline(const font_t *f, int cw, int chh, int x, int y, const pline_t *L)
{
    for (int i = 0; i < L->n; i++)
        render_term_cell(f, cw, chh, x + (L->indent + i) * cw, y, L->row, L->col[i]);
}

/* The newest message lines, wrapped to `width`; fills out[] in order and
 * returns how many (at most max, keeping the newest). */
static int message_lines(const layout_t *L, int width, pline_t *out, int max)
{
    static pline_t tmp[TERM_ROWS * 3];
    int last = L->msg_top - 1;
    for (int r = L->msg_top; r < TERM_ROWS; r++) {
        int blank = 1;
        for (int c = 0; c < TERM_COLS && blank; c++) if (cell_ch(r, c) != ' ') blank = 0;
        if (!blank || (g_cursor_visible && g_cursor.row == r)) last = r;
    }
    int n = 0;
    for (int r = L->msg_top; r <= last; r++) {
        int got = panel_row(r, 0, TERM_COLS, width, 0, tmp + n, 3);
        if (got == 0) tmp[n++] = (pline_t){.row = (short)r, .n = 0};
        else n += got;
    }
    int from = n > max ? n - max : 0;
    for (int i = from; i < n; i++) out[i - from] = tmp[i];
    return n - from;
}

static void draw_map(const layout_t *L, const font_t *f, int cw, int chh, int x0, int y0, int r0, int rows)
{
    for (int r = 0; r < rows; r++)
        for (int c = 0; c < L->map_w; c++)
            render_term_cell(f, cw, chh, x0 + c * cw, y0 + r * chh, r0 + r, c);
}

#define C_RULE 0x262a36

/* Medium: map at 5x8, the full stats panel beside it, 4 message lines. */
static void render_game_medium(const layout_t *L)
{
    const int cw = 5, chh = 8;
    draw_map(L, &font_medium, cw, chh, 0, 0, 0, L->map_h);
    int px = L->map_w * cw + 3, pcols = (SCREEN_W - px) / 4;
    int map_bottom = L->map_h * chh;
    fb_rect(&g_fb, px - 2, 0, 1, map_bottom, C_RULE);
    static pline_t pl[TERM_ROWS * 2];
    int y = 1;
    for (int r = L->hud_top; r < L->map_h && y + 7 <= map_bottom; r++) {
        int got = panel_row(r, L->hud_x, TERM_COLS, pcols, 1, pl, 2);
        for (int i = 0; i < got && y + 7 <= map_bottom; i++, y += 7) draw_pline(&font_small, 4, 7, px, y, &pl[i]);
        if (!got) y += 7;
    }
    int nmsg = (SCREEN_H - map_bottom - 2) / 7;
    int got = message_lines(L, TERM_COLS, pl, nmsg);
    fb_rect(&g_fb, 0, map_bottom, SCREEN_W, 1, C_RULE);
    y = SCREEN_H - got * 7;
    for (int i = 0; i < got; i++, y += 7) draw_pline(&font_small, 4, 7, 0, y, &pl[i]);
}

/* Large: map at 6x10 (fills the height), a squeezed stats panel and the
 * newest messages, word-wrapped, in the column to the right, in 5x8 text. */
static void render_game_large(const layout_t *L)
{
    const int cw = 6, chh = 10, tw = 5, th = 9;
    int map_rows = L->map_h * chh <= SCREEN_H ? L->map_h : SCREEN_H / chh;
    int r0 = (L->map_h - map_rows) / 2;
    draw_map(L, &font_large, cw, chh, 0, (SCREEN_H - map_rows * chh) / 2, r0, map_rows);
    int px = L->map_w * cw + 3, pcols = (SCREEN_W - px) / tw;
    const int total = SCREEN_H / th, min_msg = 5;
    fb_rect(&g_fb, px - 2, 0, 1, SCREEN_H, C_RULE);
    static pline_t hud[TERM_ROWS * 3], msg[TERM_ROWS * 3];
    int nh = 0;
    for (int r = L->hud_top; r < L->map_h && nh < total - min_msg; r++)
        nh += panel_row(r, L->hud_x, TERM_COLS, pcols, 1, hud + nh, total - min_msg - nh);
    int nm = message_lines(L, pcols, msg, total - nh);
    int y = 0;
    for (int i = 0; i < nh; i++, y += th) draw_pline(&font_medium, tw, th, px, y, &hud[i]);
    int my = SCREEN_H - nm * th;
    if (nm) fb_rect(&g_fb, px, my - 2, SCREEN_W - px, 1, C_RULE);
    for (int i = 0; i < nm; i++, my += th) draw_pline(&font_medium, tw, th, px, my, &msg[i]);
}

/* Extra large: the map at 8x13 around the player (11x29), key stats down
 * the right edge and the two newest message lines along the bottom, all
 * text in the 6x10 font. */
#define XL_TW 6
#define XL_TH 10
static void draw_stat(int x, int *y, const char *label, int r, int c, int maxw)
{
    int w = draw_text(&font_large, x, *y, label, C_DIM, C_BG);
    int n = 0;
    while (c < TERM_COLS && cell_ch(r, c) == ' ') c++;
    for (; c < TERM_COLS && cell_ch(r, c) != ' ' && n < maxw - (int)strlen(label); c++, n++)
        render_term_cell(&font_large, XL_TW, XL_TH, w + n * XL_TW, *y, r, c);
    *y += XL_TH;
}

static void render_game_xl(const layout_t *L)
{
    const int cw = 8, chh = 13, msg_n = 2, pcols = 13;
    const int pw = pcols * XL_TW + 3;                 /* stats panel width */
    int map_rows = (SCREEN_H - msg_n * XL_TH - 2) / chh;
    int map_cols = (SCREEN_W - pw) / cw;
    if (map_cols > L->map_w) map_cols = L->map_w;
    int pr = L->map_h / 2, pc = L->map_w / 2;        /* Crawl keeps the player centred */
    if (g_cursor.row < L->map_h && g_cursor.col < L->map_w) { pr = g_cursor.row; pc = g_cursor.col; } /* targeting */
    int r0 = pr - map_rows / 2, c0 = pc - map_cols / 2;
    if (r0 > L->map_h - map_rows) r0 = L->map_h - map_rows;
    if (r0 < 0) r0 = 0;
    if (c0 > L->map_w - map_cols) c0 = L->map_w - map_cols;
    if (c0 < 0) c0 = 0;
    for (int r = 0; r < map_rows; r++)
        for (int c = 0; c < map_cols; c++)
            render_term_cell(&font_xl, cw, chh, c * cw, r * chh, r0 + r, c0 + c);
    int px = map_cols * cw + 3;
    int map_bottom = map_rows * chh;
    fb_rect(&g_fb, px - 2, 0, 1, map_bottom, C_RULE);
    static const struct { const char *find, *label; } stats[] = {
        {"Health:", "HP "}, {"HP:", "HP "}, {"Magic:", "MP "}, {"MP:", "MP "},
        {"AC:", "AC "}, {"EV:", "EV "}, {"SH:", "SH "}, {"XL:", "XL "},
        {"Str:", "Str "}, {"Int:", "Int "}, {"Dex:", "Dex "}, {"Place:", ""},
    };
    int y = 1;
    int last_stat_row = L->hud_top;
    for (size_t i = 0; i < sizeof stats / sizeof stats[0] && y + XL_TH <= map_bottom; i++)
        for (int r = L->hud_top; r < L->map_h; r++) {
            int found = 0;
            for (int c = L->hud_x; c < TERM_COLS - 3; c++)
                if (match_at(r, c, stats[i].find)) {
                    draw_stat(px, &y, stats[i].label, r, c + (int)strlen(stats[i].find), pcols);
                    if (r > last_stat_row) last_stat_row = r;
                    found = 1;
                    break;
                }
            if (found) break;
        }
    /* below the stats: status lights and the visible-monster list */
    static pline_t pl[TERM_ROWS * 3];
    int r = last_stat_row + 1;          /* skip the weapon / quiver lines */
    while (r < L->map_h && panel_row(r, L->hud_x, TERM_COLS, pcols, 1, pl, 1)) r++;
    for (; r < L->map_h && y + XL_TH <= map_bottom; r++) {
        int got = panel_row(r, L->hud_x, TERM_COLS, pcols, 1, pl, 1);
        if (got) { draw_pline(&font_large, XL_TW, XL_TH, px, y, &pl[0]); y += XL_TH; }
    }
    int got = message_lines(L, SCREEN_W / XL_TW, pl, msg_n);
    fb_rect(&g_fb, 0, map_bottom, SCREEN_W, 1, C_RULE);
    y = SCREEN_H - got * XL_TH;
    for (int i = 0; i < got; i++, y += XL_TH) draw_pline(&font_large, XL_TW, XL_TH, 0, y, &pl[i]);
}

/* Full-screen text (menus, inventory, character creation, help, the death
 * screen) in a readable font. The screen is cut into blocks at blank rows.
 * In each block, columns that are blank on every row shrink to 2, so
 * tables (the species and background lists) keep their columns but get
 * narrower. Prose that Crawl wrapped at 80 columns is joined and re-wrapped
 * to the screen width. If it's still too tall it scrolls: Up / Down (when
 * there's no highlighted menu item to follow) and Fn+K / Fn+L. */
#define TL_MAX (TERM_COLS * 2)
typedef struct { short n, indent, hl, cur; short r[TL_MAX], c[TL_MAX]; } tline_t;
static int g_win_scroll, g_win_max_scroll, g_win_shown, g_win_page = 4, g_win_follow;
static int g_win_passed;         /* Up (-1) / Down (1) went on to Crawl at our edge */
static uint32_t g_win_sig;

static int tcell_blank(int r, int c)
{
    return cell_ch(r, c) == ' ' && !(g_cursor_visible && g_cursor.row == r && g_cursor.col == c);
}

static int tcell_hl(int r, int c)
{
    VTermScreenCell cell;
    vterm_screen_get_cell(g_vs, (VTermPos){.row = r, .col = c}, &cell);
    if (cell.attrs.reverse) return 1;
    uint32_t bg = vcolor_rgb(cell.bg, 0);       /* an explicit black is no highlight */
    return bg != C_BG && (bg & 0xe0e0e0) != 0;
}

static int row_first(int r) { for (int c = 0; c < TERM_COLS; c++) if (!tcell_blank(r, c)) return c; return -1; }
static int row_last(int r) { for (int c = TERM_COLS - 1; c >= 0; c--) if (!tcell_blank(r, c)) return c; return -1; }
static int word_len(int r, int c) { int n = 0; while (c + n < TERM_COLS && cell_ch(r, c + n) != ' ') n++; return n; }

/* Word-wrap one logical line (cells lr/lc, n of them) into out[]. */
static int wrap_cells(const short *lr, const short *lc, int n, int width, int cont_indent,
                      tline_t *out, int max)
{
    if (n > width) {            /* a ruler (----, ====) that doesn't fit is cut */
        int bar = 1;
        for (int i = width; i < n && bar; i++) if (lr[i] >= 0 && !is_bar(cell_ch(lr[i], lc[i]))) bar = 0;
        if (bar) n = width;
    }
    int k = 0, pos = 0, ind = 0;
    while (pos < n && k < max) {
        int w = width - ind, len = n - pos;
        if (len > w) {
            len = w;
            for (int j = w; j > w / 2; j--)
                if (lr[pos + j] < 0 || cell_ch(lr[pos + j], lc[pos + j]) == ' ') { len = j; break; }
        }
        tline_t *t = &out[k++];
        t->n = (short)len; t->indent = (short)ind; t->hl = 0; t->cur = 0;
        for (int i = 0; i < len; i++) {
            t->r[i] = lr[pos + i]; t->c[i] = lc[pos + i];
            if (lr[pos + i] >= 0) {
                if (tcell_hl(lr[pos + i], lc[pos + i]) && cell_ch(lr[pos + i], lc[pos + i]) != ' ') t->hl = 1;
                if (g_cursor_visible && g_cursor.row == lr[pos + i] && g_cursor.col == lc[pos + i]) t->cur = 1;
            }
        }
        pos += len;
        while (pos < n && (lr[pos] < 0 || cell_ch(lr[pos], lc[pos]) == ' ')) pos++;
        ind = cont_indent;
    }
    return k;
}

static int layout_text(int width, tline_t *out, int max)
{
    static short lr[TERM_COLS * TERM_ROWS], lc[TERM_COLS * TERM_ROWS];
    int nl = 0, prev_blank = 1;
    g_table_wrapped = 0;
    for (int r = 0; r < TERM_ROWS && nl < max;) {
        if (row_last(r) < 0) {
            if (!prev_blank) out[nl++] = (tline_t){.n = 0};
            prev_blank = 1;
            r++;
            continue;
        }
        int e = r;
        while (e < TERM_ROWS && row_last(e) >= 0) e++;
        /* columns to keep: runs of columns blank on every row shrink to 2 */
        char keep[TERM_COLS];
        int run = 0;
        for (int c = 0; c < TERM_COLS; c++) {
            int blank = 1;
            for (int rr = r; rr < e && blank; rr++) if (!tcell_blank(rr, c)) blank = 0;
            run = blank ? run + 1 : 0;
            keep[c] = !blank || run <= 2;
        }
        for (int rr = r; rr < e && nl < max;) {
            int n = 0, joined = 0, first = row_first(rr);
            for (;;) {
                int last = row_last(rr);
                for (int c = 0; c <= last; c++) if (keep[c]) { lr[n] = (short)rr; lc[n] = (short)c; n++; }
                /* Crawl wrapped this prose at 80 columns: carry on with the next row */
                /* (the next row's first word wouldn't have fitted on this one) */
                if (rr + 1 < e && row_first(rr + 1) == first &&
                    last + 2 + word_len(rr + 1, first) > 74 &&
                    cell_ch(rr, last) != '-' && cell_ch(rr, last) != '=') {
                    lr[n] = -1; lc[n] = -1; n++;
                    rr++;
                    joined = 1;
                    continue;
                }
                rr++;
                break;
            }
            if (e - r == 1) joined = 1;     /* a lone row is prose, not a table */
            int got = wrap_cells(lr, lc, n, width, joined ? 0 : 2, out + nl, max - nl);
            if (got > 1 && !joined) {
                /* a table row has a wide gap (3+ blank cells) between columns */
                int gap = 0, seen = 0;
                for (int i = 0; i < n && !g_table_wrapped; i++) {
                    if (i > 0 && lr[i] == lr[i - 1] && lc[i] - lc[i - 1] > 3 && seen) g_table_wrapped = 1;
                    if (cell_ch(lr[i], lc[i]) == ' ') { if (++gap >= 3 && seen) g_table_wrapped = 1; }
                    else { gap = 0; seen = 1; }
                }
            }
            nl += got;
        }
        prev_blank = 0;
        r = e;
    }
    while (nl > 0 && out[nl - 1].n == 0) nl--;
    return nl;
}

static void render_text_view(const font_t *f, int chh)
{
    int cw = f->w;
    const int ox = 2;
    int cols = (SCREEN_W - ox - 3) / cw, rows_avail = SCREEN_H / chh;
    static tline_t lines[TERM_ROWS * 4];
    int nl = layout_text(cols, lines, TERM_ROWS * 4);
    uint32_t sig = 2166136261u;
    for (int r = 0; r < 3; r++)
        for (int c = 0; c < TERM_COLS; c++) sig = (sig ^ cell_ch(r, c)) * 16777619u;
    if (sig != g_win_sig) {
        /* new text; if Crawl scrolled its own page on from our edge, stay at that edge */
        g_win_sig = sig;
        g_win_scroll = g_win_passed > 0 ? 1 << 20 : 0;
        g_win_follow = -2;
    }
    g_win_passed = 0;
    g_win_page = rows_avail > 2 ? rows_avail - 1 : 1;
    g_win_max_scroll = nl > rows_avail ? nl - rows_avail : 0;
    /* keep the text cursor, or else the highlighted menu item, in view
     * (only when it moves, so Up/Down scrolling isn't undone) */
    int target = -1, hl = 0;
    for (int i = 0; i < nl; i++) if (lines[i].cur) { target = i; break; }
    for (int i = 0; i < nl; i++) if (lines[i].hl) { hl = 1; if (target < 0) target = i; }
    g_win_shown = hl ? 2 : 1;
    if (target >= 0 && target != g_win_follow) {
        if (target < g_win_scroll) g_win_scroll = target;
        if (target >= g_win_scroll + rows_avail) g_win_scroll = target - rows_avail + 1;
    }
    g_win_follow = target;
    if (g_win_scroll > g_win_max_scroll) g_win_scroll = g_win_max_scroll;
    if (g_win_scroll < 0) g_win_scroll = 0;
    int shown = nl - g_win_scroll < rows_avail ? nl - g_win_scroll : rows_avail;
    int y = g_win_max_scroll ? 0 : (SCREEN_H - shown * chh) / 2;
    for (int i = 0; i < shown; i++, y += chh) {
        const tline_t *t = &lines[g_win_scroll + i];
        for (int j = 0; j < t->n; j++) {
            int x = ox + (t->indent + j) * cw;
            if (t->r[j] < 0) draw_cell(f, x, y, cw, chh, ' ', C_FG, C_BG, 0);
            else render_term_cell(f, cw, chh, x, y, t->r[j], t->c[j]);
        }
    }
    if (g_win_max_scroll) {
        int bh = SCREEN_H * rows_avail / nl;
        if (bh < 6) bh = 6;
        int by = (SCREEN_H - bh) * g_win_scroll / g_win_max_scroll;
        fb_rect(&g_fb, SCREEN_W - 2, 0, 2, SCREEN_H, 0x202020);
        fb_rect(&g_fb, SCREEN_W - 2, by, 2, bh, C_ACCENT);
    }
}

static void render_text_zoom(void) { render_text_view(view_font(g_view), view_cell_h(g_view)); }

static void render_term(void)
{
    if (g_tiles) {
        tiles_render(&g_fb, (int)g_view);
        if (!tiles_ready()) draw_text_center(&font_medium, 80, "Starting Crawl tiles...", C_DIM, C_BG);
        return;
    }
    const font_t *f = view_font(g_view);
    int cw = f->w, chh = view_cell_h(g_view);
    fb_clear(&g_fb, C_BG);
    g_win_shown = 0;
    layout_t L;
    int game = detect_game(&L);
    if (game) g_seen_game = 1;
    /* Until the game itself appears (the start menu, species and background
     * choice), Fit shows text screens readable instead of at 4x7. */
    if (g_view == V_FIT && !game && !g_seen_game) {
        /* the 6x10 font, unless that would break a table's rows; prose
         * just wraps, and anything too tall scrolls */
        static tline_t probe[TERM_ROWS * 4];
        layout_text((SCREEN_W - 5) / font_large.w, probe, TERM_ROWS * 4);
        const font_t *tf = g_table_wrapped ? &font_medium : &font_large;
        render_text_view(tf, tf->h);
        return;
    }
    if (g_view == V_FIT) {
        int oy = (SCREEN_H - TERM_ROWS * chh) / 2;
        for (int r = 0; r < TERM_ROWS; r++)
            for (int c = 0; c < TERM_COLS; c++)
                render_term_cell(f, cw, chh, c * cw, oy + r * chh, r, c);
        return;
    }
    if (!game) { render_text_zoom(); return; }
    if (g_view == V_MEDIUM) render_game_medium(&L);
    else if (g_view == V_LARGE) render_game_large(&L);
    else render_game_xl(&L);
}

/* ---------- menu / help / overlay ---------- */
typedef struct { const char *label; const char *hint; int id; } item_t;
enum { M_PLAY, M_TILES, M_HELP, M_QUIT };

static int menu_items(item_t *items)
{
    int n = 0;
    items[n++] = (item_t){"Play Crawl", "text, fast", M_PLAY};
    items[n++] = (item_t){"Play with tiles", tiles_missing() ? "not installed, Enter to install" : "graphics, slower", M_TILES};
    items[n++] = (item_t){"Keys & help", "", M_HELP};
    items[n++] = (item_t){"Exit", "back to launcher", M_QUIT};
    return n;
}

static const char *logo[] = {
    "  ____                    _ ",
    " / ___|_ __ __ ___      _| |",
    "| |   | '__/ _` \\ \\ /\\ / / |",
    "| |___| | | (_| |\\ V  V /| |",
    " \\____|_|  \\__,_| \\_/\\_/ |_|",
};

static void render_menu(void)
{
    fb_clear(&g_fb, C_BG);
    for (int i = 0; i < 5; i++)
        draw_text_center(&font_small, 4 + i * 7, logo[i], C_ACCENT, C_BG);
    draw_text_center(&font_small, 42, "Dungeon Crawl Stone Soup for CardputerZero  v" CZ_VERSION, C_DIM, C_BG);

    item_t items[8];
    int n = menu_items(items);
    if (g_menu_sel >= n) g_menu_sel = n - 1;
    const font_t *f = &font_large;
    int y = 62;
    for (int i = 0; i < n; i++) {
        int sel = i == g_menu_sel;
        uint32_t bg = sel ? C_SEL : C_BG;
        fb_rect(&g_fb, 8, y - 1, SCREEN_W - 16, f->h + 2, bg);
        if (sel) fb_rect(&g_fb, 8, y - 1, 2, f->h + 2, C_ACCENT);
        char num[4] = {(char)('1' + i), ' ', 0};
        int x = draw_text(f, 14, y, num, sel ? C_ACCENT : C_DIM, bg);
        x = draw_text(f, x, y, items[i].label, sel ? 0xffffff : C_FG, bg);
        if (items[i].hint[0]) draw_text(&font_medium, x + 6, y + 1, items[i].hint, C_DIM, bg);
        y += f->h + 4;
    }
    if (g_status_msg[0]) {
        fb_rect(&g_fb, 0, SCREEN_H - 10, SCREEN_W, 10, 0x401010);
        draw_text_center(&font_small, SCREEN_H - 8, g_status_msg, 0xffd0d0, 0x401010);
    } else {
        char hint[64];
        snprintf(hint, sizeof hint, "F/X (up/down) or 1-%d to choose, Enter to start", n);
        draw_text_center(&font_small, SCREEN_H - 8, hint, C_DIM, C_BG);
    }
}

/* Lines starting with '#' are section headings. Two-column rows are
 * laid out as 31 + 31 characters so they fit the 64-column medium font. */
static const char *help_lines[] = {
    "#MOVING AND FIGHTING",
    "Fn+F/Z/X/C   move up / left / down / right",
    "y u b n      move diagonally (NW NE SW SE)",
    "Shift+arrow  run until something happens",
    "Tab (tap)    auto-fight the nearest monster",
    "o            auto-explore the level",
    ".            wait one turn",
    "5            rest until healed",
    "Move into a monster to attack it.",
    "#THIS APP",
    "Hold Esc     pause menu: zoom, this help, save",
    "Hold Tab     zoom: Fit / Medium / Large / XL",
    "Fn+K / Fn+L  page up / down (long menus too)",
    "Up / Down    scroll long text pages (Crawl's help)",
    "Fn+N / Fn+M  Home / End",
    "Esc (tap)    cancel, close Crawl's menus",
    "Sym + key    the symbol printed on the key",
    "Ctrl + key   control keys, e.g. Ctrl+P",
    "Alt + key    Meta (Alt) keys",
    "#ITEMS",
    "g or ,  pick up                d  drop",
    "i  inventory                   w  wield a weapon",
    "W  wear armour                 T  take off armour",
    "P  put on jewellery            R  remove jewellery",
    "q  quaff a potion              r  read a scroll",
    "f  fire / throw                Q  choose ammo",
    "v  evoke a wand                V  inspect an item",
    "#MAGIC AND GODS",
    "z  cast a spell                I  list spells",
    "M  memorise a spell            a  use an ability",
    "p  pray at an altar            ^  your god, piety",
    "#LOOKING AROUND",
    "x  look around                 X  level map",
    "G  travel to a place           <  >  use stairs",
    "@  character status            %  character overview",
    "m  skills                      A  mutations",
    "Ctrl+F  find items             Ctrl+O  dungeon map",
    "Ctrl+P  message log            ?  Crawl's own help",
    "#SAVING",
    "Ctrl+S  save and quit (or pause menu > Save and exit)",
    "Games save in ~/.crawl, shared by text and tiles.",
    "Ctrl+Q  quit for good: the character is lost!",
    "#ABOUT",
    "Tiles mode needs crawl-tiles + xvfb; it offers to install.",
    "Dungeon Crawl Stone Soup from Debian (GPL-2.0+).",
    "This launcher is an unofficial port (MIT).",
};
#define HELP_N ((int)(sizeof help_lines / sizeof help_lines[0]))
#define HELP_TOP 13
#define HELP_PITCH 10
#define HELP_ROWS 14
static int g_help_scroll;
static screen_t g_help_back = S_MENU;

static void open_help(screen_t back)
{
    g_help_back = back;
    g_help_scroll = 0;
    g_screen = S_HELP;
}

static void help_scroll_by(int d)
{
    int max = HELP_N - HELP_ROWS;
    if (max < 0) max = 0;
    g_help_scroll += d;
    if (g_help_scroll > max) g_help_scroll = max;
    if (g_help_scroll < 0) g_help_scroll = 0;
}

static void render_help(void)
{
    fb_clear(&g_fb, C_BG);
    const font_t *f = &font_medium;
    fb_rect(&g_fb, 0, 0, SCREEN_W, 11, C_PANEL);
    draw_text(f, 4, 2, "KEYS & HELP", C_ACCENT, C_PANEL);
    char pos[40];
    int last = g_help_scroll + HELP_ROWS < HELP_N ? g_help_scroll + HELP_ROWS : HELP_N;
    snprintf(pos, sizeof pos, "%d-%d of %d", g_help_scroll + 1, last, HELP_N);
    draw_text(&font_small, SCREEN_W - 4 - (int)strlen(pos) * font_small.w, 3, pos, C_DIM, C_PANEL);
    for (int r = 0; r < HELP_ROWS; r++) {
        int i = g_help_scroll + r;
        if (i >= HELP_N) break;
        int y = HELP_TOP + r * HELP_PITCH;
        const char *l = help_lines[i];
        if (l[0] == '#') {
            draw_text(f, 4, y, l + 1, C_ACCENT, C_BG);
            fb_rect(&g_fb, 4 + (int)strlen(l + 1) * f->w + 4, y + 4, SCREEN_W - 16 - (int)strlen(l + 1) * f->w, 1, C_PANEL);
        } else {
            draw_text(f, 8, y, l, C_FG, C_BG);
        }
    }
    /* scroll bar */
    if (HELP_N > HELP_ROWS) {
        int th = HELP_ROWS * HELP_PITCH;
        int bh = th * HELP_ROWS / HELP_N;
        int by = HELP_TOP + (th - bh) * g_help_scroll / (HELP_N - HELP_ROWS);
        fb_rect(&g_fb, SCREEN_W - 3, HELP_TOP, 2, th, C_PANEL);
        fb_rect(&g_fb, SCREEN_W - 3, by, 2, bh, C_ACCENT);
    }
    draw_text_center(&font_small, SCREEN_H - 8,
                     "F/X scroll   Fn+K/L or Space page   Esc/Enter back", C_DIM, C_BG);
}

static const char *view_names[V_COUNT] = {"Fit 80x24", "Medium", "Large", "Extra large"};
enum { O_RESUME, O_ZOOM, O_HELP, O_SAVE, O_COUNT };

static void render_overlay(void)
{
    render_term();
    /* dim background */
    for (int i = 0; i < SCREEN_W * SCREEN_H; i++) g_fb.px[i] = (g_fb.px[i] >> 2) & 0x3f3f3f;
    const font_t *f = &font_large;
    int w = 200, h = 16 + O_COUNT * (f->h + 6) + 6;
    int x = (SCREEN_W - w) / 2, y = (SCREEN_H - h) / 2;
    fb_rect(&g_fb, x, y, w, h, C_PANEL);
    fb_rect(&g_fb, x, y, w, 1, C_ACCENT);
    draw_text(&font_medium, x + 8, y + 4, "Paused", C_ACCENT, C_PANEL);
    char zoom[48];
    snprintf(zoom, sizeof zoom, "Zoom: %s", view_names[g_view]);
    const char *labels[O_COUNT] = {"Resume", zoom, "Keys & help", "Save and exit"};
    int yy = y + 16;
    for (int i = 0; i < O_COUNT; i++, yy += f->h + 6) {
        int sel = i == g_overlay_sel;
        uint32_t bg = sel ? C_SEL : C_PANEL;
        fb_rect(&g_fb, x + 6, yy - 2, w - 12, f->h + 4, bg);
        draw_text(f, x + 12, yy, labels[i], sel ? 0xffffff : C_FG, bg);
    }
}

static void render(void)
{
    switch (g_screen) {
    case S_MENU: render_menu(); break;
    case S_HELP: render_help(); break;
    case S_INSTALL: render_install(); break;
    case S_TERM:
        render_term();
        if (g_ended) {
            const char *msg = "Session ended - press any key";
            int w = (int)strlen(msg) * font_medium.w + 12;
            int x = (SCREEN_W - w) / 2, y = SCREEN_H - font_medium.h - 6;
            fb_rect(&g_fb, x, y - 2, w, font_medium.h + 4, C_ACCENT);
            draw_text(&font_medium, x + 6, y, msg, C_BG, C_ACCENT);
        }
        break;
    case S_OVERLAY: render_overlay(); break;
    }
    if (g_toast[0] && now_ms() < g_toast_until) {
        const font_t *f = &font_medium;
        int w = (int)strlen(g_toast) * f->w + 10;
        int x = (SCREEN_W - w) / 2, y = g_screen == S_TERM ? 12 : SCREEN_H - f->h - 8;
        fb_rect(&g_fb, x, y, w, f->h + 4, C_PANEL);
        fb_rect(&g_fb, x, y, 1, f->h + 4, C_ACCENT);
        draw_text(f, x + 5, y + 2, g_toast, 0xffffff, C_PANEL);
    }
    fb_flush(&g_fb);
}

/* ---------- input dispatch ---------- */
static void cycle_view(void)
{
    g_view = (view_t)((g_view + 1) % V_COUNT);
    toast("Zoom: %s", view_names[g_view]);
}

static void menu_activate(int id)
{
    g_status_msg[0] = 0;
    switch (id) {
    case M_PLAY: launch_crawl(); break;
    case M_TILES: launch_tiles(); break;
    case M_HELP: open_help(S_MENU); break;
    case M_QUIT: g_quit = 1; break;
    }
    g_dirty = 1;
}

static void handle_key(const key_event_t *k)
{
    g_dirty = 1;
    /* Tab releases only matter while playing (hold Tab = zoom) */
    if (k->type == K_TAB && !k->pressed && g_screen != S_TERM) return;
    if (k->type == K_ESC) {
        if (!k->pressed) { g_esc_down_at = -1; if (g_esc_hold_fired) { g_esc_hold_fired = 0; return; } return; }
        if (!k->repeat) { g_esc_down_at = now_ms(); g_esc_hold_fired = 0; }
        if (g_esc_hold_fired) return;
    }
    switch (g_screen) {
    case S_MENU: {
        item_t items[8];
        int n = menu_items(items);
        /* The Cardputer's printed arrows are on F, X, Z and C (Fn layer);
         * accept them without Fn here. Left/right also move through the list. */
        if (k->type == K_UP || k->type == K_LEFT ||
            (k->type == K_CHAR && (k->ch == 'k' || k->ch == 'w' || k->ch == 'f' || k->ch == 'z')))
            g_menu_sel = (g_menu_sel + n - 1) % n;
        else if (k->type == K_DOWN || k->type == K_RIGHT ||
                 (k->type == K_CHAR && (k->ch == 'j' || k->ch == 's' || k->ch == 'x' || k->ch == 'c')))
            g_menu_sel = (g_menu_sel + 1) % n;
        else if (k->type == K_ENTER || (k->type == K_CHAR && k->ch == ' '))
            menu_activate(items[g_menu_sel].id);
        else if (k->type == K_CHAR && k->ch >= '1' && k->ch < (uint32_t)('1' + n)) {
            g_menu_sel = (int)(k->ch - '1');
            menu_activate(items[g_menu_sel].id);
        } else if (k->type == K_ESC && !k->repeat)
            g_quit = 1;
        break;
    }
    case S_INSTALL:
        if (k->repeat) break;
        if (!can_install()) { if (k->type == K_ENTER || k->type == K_ESC || k->type == K_CHAR) g_screen = S_MENU; }
        else if (k->type == K_ENTER || (k->type == K_CHAR && (k->ch == 'y' || k->ch == ' '))) run_install();
        else if (k->type == K_ESC || (k->type == K_CHAR && k->ch == 'n')) g_screen = S_MENU;
        break;
    case S_HELP:
        if (k->type == K_UP || (k->type == K_CHAR && (k->ch == 'k' || k->ch == 'f' || k->ch == 'w')))
            help_scroll_by(-1);
        else if (k->type == K_DOWN || (k->type == K_CHAR && (k->ch == 'j' || k->ch == 'x' || k->ch == 's')))
            help_scroll_by(1);
        else if (k->type == K_PGUP || k->type == K_LEFT || (k->type == K_CHAR && (k->ch == 'z' || k->ch == 'b')))
            help_scroll_by(-(HELP_ROWS - 1));
        else if (k->type == K_PGDN || k->type == K_RIGHT || (k->type == K_CHAR && (k->ch == ' ' || k->ch == 'c')))
            help_scroll_by(HELP_ROWS - 1);
        else if (k->type == K_HOME) g_help_scroll = 0;
        else if (k->type == K_END) help_scroll_by(HELP_N);
        else if (!k->repeat && k->type != K_TAB) {
            /* back where we came from, unless the game ended meanwhile */
            int live = g_child >= 0 || g_tiles;
            g_screen = g_help_back == S_OVERLAY && live && !g_ended ? S_OVERLAY : S_MENU;
        }
        break;
    case S_TERM:
        if (g_ended) {
            if (k->pressed && !k->repeat) {
                g_ended = 0; g_screen = S_MENU; g_esc_down_at = -1;
                if (g_install_running) install_finished();
            }
            break;
        }
        /* Tab is Crawl's auto-fight, so zoom is Fn+Tab, or holding Tab:
         * a quick tap is sent to Crawl when it's released. */
        if (k->type == K_TAB && (k->mods & MOD_FN)) { if (k->pressed && !k->repeat) cycle_view(); break; }
        if (k->type == K_TAB && !(k->mods & (MOD_CTRL | MOD_ALT))) {
            if (k->pressed) {
                if (!k->repeat && g_tab_down_at < 0) { g_tab_down_at = now_ms(); g_tab_hold_fired = 0; }
                break;
            }
            int fired = g_tab_hold_fired;
            g_tab_down_at = -1;
            g_tab_hold_fired = 0;
            if (fired) break;
            key_event_t t = *k;
            t.pressed = 1;
            if (g_tiles) tiles_key(&t); else send_key_to_term(&t);
            break;
        }
        if (k->type == K_ESC && k->repeat) break;   /* held Esc: wait for the hold timer */
        if (g_tiles) {
            if ((k->type == K_PGUP || k->type == K_PGDN) && g_view != V_FIT &&
                tiles_scroll(k->type == K_PGDN ? 1 : -1)) break;
            tiles_key(k);
            break;
        }
        /* Up/Down scroll a long text screen that has no highlighted item;
         * at either end they go to Crawl as usual. */
        if (g_win_shown == 1 && g_win_max_scroll && !(k->mods & (MOD_SHIFT | MOD_CTRL | MOD_ALT)) &&
            ((k->type == K_UP && g_win_scroll > 0) || (k->type == K_DOWN && g_win_scroll < g_win_max_scroll))) {
            g_win_scroll += k->type == K_DOWN ? 1 : -1;
            break;
        }
        if (g_win_shown == 1 && g_win_max_scroll && (k->type == K_UP || k->type == K_DOWN))
            g_win_passed = k->type == K_DOWN ? 1 : -1;
        if (g_win_shown && g_win_max_scroll && (k->type == K_PGUP || k->type == K_PGDN) &&
            ((k->type == K_PGUP && g_win_scroll > 0) || (k->type == K_PGDN && g_win_scroll < g_win_max_scroll))) {
            int step = g_win_page;
            g_win_scroll += k->type == K_PGDN ? step : -step;
            break;
        }
        send_key_to_term(k);
        break;
    case S_OVERLAY:
        if (k->type == K_UP || k->type == K_LEFT ||
            (k->type == K_CHAR && (k->ch == 'k' || k->ch == 'f' || k->ch == 'z')))
            g_overlay_sel = (g_overlay_sel + O_COUNT - 1) % O_COUNT;
        else if (k->type == K_DOWN || k->type == K_RIGHT ||
                 (k->type == K_CHAR && (k->ch == 'j' || k->ch == 'x' || k->ch == 'c')))
            g_overlay_sel = (g_overlay_sel + 1) % O_COUNT;
        else if (k->type == K_TAB && k->pressed && !k->repeat) cycle_view();
        else if (k->type == K_ESC && !k->repeat) g_screen = S_TERM;
        else if (k->type == K_ENTER || (k->type == K_CHAR && k->ch == ' ')) {
            if (g_overlay_sel == O_RESUME) g_screen = S_TERM;
            else if (g_overlay_sel == O_ZOOM) cycle_view();
            else if (g_overlay_sel == O_HELP) open_help(S_OVERLAY);
            else end_session(1);
        }
        break;
    }
}

static void check_tab_hold(void)
{
    if (g_tab_down_at < 0 || g_tab_hold_fired || g_screen != S_TERM) return;
    if (now_ms() - g_tab_down_at < TAB_HOLD_MS) return;
    g_tab_hold_fired = 1;
    cycle_view();
}

static void check_esc_hold(void)
{
    if (g_esc_down_at < 0 || g_esc_hold_fired || g_ended) return;
    if (now_ms() - g_esc_down_at < ESC_HOLD_MS) return;
    g_esc_hold_fired = 1;
    if (g_screen == S_TERM) { g_screen = S_OVERLAY; g_overlay_sel = 0; g_dirty = 1; }
}

/* ---------- scripted mode (testing & store screenshots) ----------
 * CZ_SCRIPT="wait 1500; type abc\r; key tab; snap /tmp/a.ppm; quit"
 * keys: enter esc tab up down left right bs; type supports \r \e \t \n.
 */
static char *g_script, *g_script_pos;
static long g_script_next;

static key_event_t key_named(const char *s)
{
    key_event_t k = {.pressed = 1};
    if (!strcmp(s, "enter")) k.type = K_ENTER;
    else if (!strcmp(s, "esc")) k.type = K_ESC;
    else if (!strcmp(s, "tab")) k.type = K_TAB;
    else if (!strcmp(s, "up")) k.type = K_UP;
    else if (!strcmp(s, "down")) k.type = K_DOWN;
    else if (!strcmp(s, "left")) k.type = K_LEFT;
    else if (!strcmp(s, "right")) k.type = K_RIGHT;
    else if (!strcmp(s, "bs")) k.type = K_BACKSPACE;
    else if (!strcmp(s, "pgup")) k.type = K_PGUP;
    else if (!strcmp(s, "pgdn")) k.type = K_PGDN;
    else if (!strcmp(s, "holdesc")) k.type = -1;
    else if (!strcmp(s, "zoom")) { k.type = K_TAB; k.mods = MOD_FN; }
    else if (!strcmp(s, "tabdown")) { k.type = K_TAB; }
    else if (!strcmp(s, "tabup")) { k.type = K_TAB; k.pressed = 0; }
    return k;
}

static void script_step(void)
{
    if (!g_script_pos || now_ms() < g_script_next) return;
    while (*g_script_pos == ' ' || *g_script_pos == ';') g_script_pos++;
    if (!*g_script_pos) { g_script_pos = NULL; return; }
    char *end = strchr(g_script_pos, ';');
    char cmd[512];
    size_t len = end ? (size_t)(end - g_script_pos) : strlen(g_script_pos);
    if (len >= sizeof cmd) len = sizeof cmd - 1;
    memcpy(cmd, g_script_pos, len);
    cmd[len] = 0;
    g_script_pos = end ? end + 1 : g_script_pos + strlen(g_script_pos);
    g_script_next = now_ms() + 60;

    if (!strncmp(cmd, "wait ", 5)) g_script_next = now_ms() + atol(cmd + 5);
    else if (!strncmp(cmd, "snap ", 5)) { render(); fb_write_ppm(&g_fb, cmd + 5); }
    else if (!strcmp(cmd, "quit")) g_quit = 1;
    else if (!strncmp(cmd, "dump ", 5)) {
        FILE *df = fopen(cmd + 5, "w");
        if (df) {
            for (int r = 0; r < TERM_ROWS; r++) {
                for (int c = 0; c < TERM_COLS; c++) { uint32_t ch = cell_ch(r, c); fputc(ch < 128 ? (int)ch : '#', df); }
                fputc('\n', df);
            }
            fprintf(df, "cursor %d,%d vis %d\n", g_cursor.row, g_cursor.col, g_cursor_visible);
            fclose(df);
        }
    }
    else if (!strncmp(cmd, "key ", 4)) {
        key_event_t k = key_named(cmd + 4);
        if (k.type == -1) { g_screen = g_screen == S_TERM ? S_OVERLAY : g_screen; g_overlay_sel = 0; g_dirty = 1; }
        else if (k.type) {
            handle_key(&k);
            if (!strcmp(cmd + 4, "tab")) { k.pressed = 0; handle_key(&k); }
        }
    } else if (!strncmp(cmd, "type ", 5)) {
        for (const char *p = cmd + 5; *p; p++) {
            key_event_t k = {.type = K_CHAR, .pressed = 1, .ch = (unsigned char)*p};
            if (*p == '\\' && p[1]) {
                p++;
                if (*p == 'r' || *p == 'n') { k.type = K_ENTER; }
                else if (*p == 'e') { k.type = K_ESC; }
                else if (*p == 't') { k.type = K_TAB; }
                else k.ch = (unsigned char)*p;
            }
            handle_key(&k);
            if (k.type == K_ESC || k.type == K_TAB) { k.pressed = 0; handle_key(&k); }
        }
    }
}

/* ---------- main ---------- */
static void on_signal(int s) { (void)s; g_quit = 1; }

static void pump_pty(void)
{
    char buf[8192];
    for (;;) {
        ssize_t n = read(g_pty, buf, sizeof buf);
        if (n > 0) {
            vterm_input_write(g_vt, buf, (size_t)n); g_dirty = 1; continue;
        }
        if (n < 0 && (errno == EAGAIN || errno == EINTR)) return;
        /* EOF / EIO: the program exited */
        int status = 0;
        pid_t done = waitpid(g_child, &status, WNOHANG);
        if (done == g_child) g_child = -1;
        end_session(1);
        /* Keep the last screen (tombstone, ssh error...) until a key press. */
        g_screen = S_TERM;
        g_ended = 1;
        g_dirty = 1;
        return;
    }
}

int main(int argc, char **argv)
{
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--version")) { puts("crawl-cz " CZ_VERSION); return 0; }
        if (!strcmp(argv[i], "--play")) setenv("CZ_AUTOSTART", "play", 1);
    }
    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);
    signal(SIGHUP, on_signal);
    signal(SIGPIPE, SIG_IGN);

    const char *fbdev = getenv("CZ_FBDEV") ? getenv("CZ_FBDEV") : "/dev/fb0";
    g_headless = getenv("CZ_HEADLESS") != NULL;
    if (!g_headless && fb_open(&g_fb, fbdev) != 0) {
        fprintf(stderr, "crawl-cz: cannot open %s (%s); running headless\n", fbdev, strerror(errno));
        g_headless = 1;
    }
    if (!g_headless) input_open(&g_in);
    term_init();

    if ((g_script = getenv("CZ_SCRIPT"))) { g_script = strdup(g_script); g_script_pos = g_script; }
    if (getenv("CZ_AUTOSTART")) {
        if (!strcmp(getenv("CZ_AUTOSTART"), "tiles")) launch_tiles(); else launch_crawl();
    }

    long last_render = 0;
    while (!g_quit) {
        struct pollfd pfd[INPUT_MAX_FDS + 1];
        int n = 0, pty_idx = -1;
        for (int i = 0; i < g_in.nfds; i++) pfd[n++] = (struct pollfd){.fd = g_in.fds[i], .events = POLLIN};
        if (g_pty >= 0) { pty_idx = n; pfd[n++] = (struct pollfd){.fd = g_pty, .events = POLLIN}; }
        if (g_tiles && tiles_fd() >= 0) pfd[n++] = (struct pollfd){.fd = tiles_fd(), .events = POLLIN};
        int timeout = g_tiles ? 35 : (g_esc_down_at >= 0 || g_tab_down_at >= 0 || g_toast_until > now_ms() || g_script_pos) ? 30 : 250;
        if (poll(pfd, (nfds_t)n, timeout) < 0 && errno != EINTR) break;

        for (int i = 0; i < g_in.nfds; i++) {
            if (!(pfd[i].revents & POLLIN)) continue;
            key_event_t evs[32];
            int m = input_read(&g_in, i, evs, 32);
            for (int j = 0; j < m; j++) handle_key(&evs[j]);
        }
        if (pty_idx >= 0 && (pfd[pty_idx].revents & (POLLIN | POLLHUP | POLLERR))) pump_pty();
        if (g_tiles) {
            if (tiles_update()) g_dirty = 1;
            if (!tiles_running()) {
                tiles_stop();
                g_tiles = 0;
                if (g_screen == S_TERM || g_screen == S_OVERLAY) g_screen = S_MENU;
                snprintf(g_status_msg, sizeof g_status_msg, "Crawl tiles exited");
                g_dirty = 1;
            }
        }
        check_esc_hold();
        check_tab_hold();
        script_step();
        if (g_toast[0] && g_toast_until && now_ms() >= g_toast_until) { g_toast[0] = 0; g_toast_until = 0; g_dirty = 1; }

        long t = now_ms();
        if (g_dirty && t - last_render >= 33) {
            render();
            g_dirty = 0;
            last_render = t;
        }
    }

    if (g_child > 0 || g_tiles) end_session(1);
    fb_clear(&g_fb, C_BG);
    fb_flush(&g_fb);
    input_close(&g_in);
    fb_close(&g_fb);
    vterm_free(g_vt);
    free(g_script);
    return 0;
}
