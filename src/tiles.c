/* SPDX-License-Identifier: MIT
 *
 * Tiles mode for crawl-cz. See tiles.h.
 */
#define _DEFAULT_SOURCE
#define _XOPEN_SOURCE 700
#include "tiles.h"

#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ipc.h>
#include <sys/shm.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>
#include <X11/extensions/XShm.h>
#include <X11/extensions/XTest.h>

#define VW 1280
#define VH 680
#define FONT_PT 26
#define TILES_BIN "/usr/games/crawl-tiles"
#define XVFB_BIN "/usr/bin/Xvfb"
#define FRAME_MS 70

/* ---------- X libraries, loaded at run time ---------- */
#define XFN(name) static __typeof__(name) *p_##name
XFN(XOpenDisplay); XFN(XCloseDisplay); XFN(XFlush); XFN(XSync); XFN(XFree);
XFN(XGetImage); XFN(XGetKeyboardMapping); XFN(XDisplayKeycodes);
XFN(XChangeKeyboardMapping); XFN(XKeysymToKeycode); XFN(XConnectionNumber);
XFN(XPending); XFN(XNextEvent); XFN(XSetErrorHandler);
XFN(XShmQueryExtension); XFN(XShmCreateImage); XFN(XShmAttach); XFN(XShmDetach);
XFN(XShmGetImage);
XFN(XTestFakeKeyEvent); XFN(XTestQueryExtension);

static int g_libs_ok = -1;

static int load_libs(void)
{
    if (g_libs_ok > 0) return 1;      /* retry failures: they may get installed */
    void *x11 = dlopen("libX11.so.6", RTLD_NOW | RTLD_GLOBAL);
    void *xext = dlopen("libXext.so.6", RTLD_NOW | RTLD_GLOBAL);
    void *xtst = dlopen("libXtst.so.6", RTLD_NOW | RTLD_GLOBAL);
    g_libs_ok = 0;
    if (!x11 || !xext || !xtst) return 0;
#define LOAD(lib, name) if (!(p_##name = (__typeof__(name) *)dlsym(lib, #name))) return 0
    LOAD(x11, XOpenDisplay); LOAD(x11, XCloseDisplay); LOAD(x11, XFlush); LOAD(x11, XSync);
    LOAD(x11, XFree); LOAD(x11, XGetImage); LOAD(x11, XGetKeyboardMapping);
    LOAD(x11, XDisplayKeycodes); LOAD(x11, XChangeKeyboardMapping); LOAD(x11, XKeysymToKeycode);
    LOAD(x11, XConnectionNumber); LOAD(x11, XPending); LOAD(x11, XNextEvent);
    LOAD(x11, XSetErrorHandler);
    LOAD(xext, XShmQueryExtension); LOAD(xext, XShmCreateImage); LOAD(xext, XShmAttach);
    LOAD(xext, XShmDetach); LOAD(xext, XShmGetImage);
    LOAD(xtst, XTestFakeKeyEvent); LOAD(xtst, XTestQueryExtension);
#undef LOAD
    g_libs_ok = 1;
    return 1;
}

const char *tiles_missing(void)
{
    if (access(TILES_BIN, X_OK) != 0 || access(XVFB_BIN, X_OK) != 0)
        return "Tiles need: sudo apt install crawl-tiles xvfb";
    if (!load_libs()) return "Tiles need: sudo apt install libxtst6 libxext6";
    return NULL;
}

/* ---------- processes ---------- */
static pid_t g_xvfb = -1, g_crawl = -1;
static Display *g_dpy;
static int g_dispno = -1;
static XImage *g_img;
static XShmSegmentInfo g_shm;
static int g_use_shm;
static long g_last_cap;
static uint32_t g_frame_hash;
static int g_have_frame;
static int g_min_kc, g_max_kc, g_kpc;
static KeySym *g_keymap;
static int g_scratch_kc;

static long now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1000L + ts.tv_nsec / 1000000L;
}

static int x_error(Display *d, XErrorEvent *e) { (void)d; (void)e; return 0; }

static void kill_wait(pid_t *pid, int sig, int ms)
{
    if (*pid <= 0) return;
    kill(*pid, sig);
    for (int i = 0; i < ms / 50; i++) {
        if (waitpid(*pid, NULL, WNOHANG) == *pid) { *pid = -1; return; }
        usleep(50000);
    }
    kill(*pid, SIGKILL);
    waitpid(*pid, NULL, 0);
    *pid = -1;
}

static void free_capture(void)
{
    if (!g_img) return;
    if (g_use_shm) {
        p_XShmDetach(g_dpy, &g_shm);
        shmdt(g_shm.shmaddr);
        shmctl(g_shm.shmid, IPC_RMID, NULL);
    }
    g_img->f.destroy_image(g_img);
    g_img = NULL;
}

void tiles_stop(void)
{
    kill_wait(&g_crawl, SIGHUP, 4000);    /* Crawl saves the game on hangup */
    if (g_dpy) {
        free_capture();
        p_XCloseDisplay(g_dpy);
        g_dpy = NULL;
    }
    kill_wait(&g_xvfb, SIGTERM, 2000);
    free(g_keymap);
    g_keymap = NULL;
    g_have_frame = 0;
    g_dispno = -1;
}

int tiles_running(void)
{
    if (g_crawl <= 0) return 0;
    if (waitpid(g_crawl, NULL, WNOHANG) == g_crawl) { g_crawl = -1; return 0; }
    return 1;
}

int tiles_ready(void) { return g_have_frame; }
int tiles_fd(void) { return g_dpy ? p_XConnectionNumber(g_dpy) : -1; }

static const char *home_dir(void)
{
    const char *h = getenv("HOME");
    return h && *h ? h : "/tmp";
}

int tiles_start(char *err, int errlen)
{
    const char *why = tiles_missing();
    if (why) { snprintf(err, (size_t)errlen, "%s", why); return -1; }
    char path[64];
    for (int n = 42; n < 90; n++) {
        snprintf(path, sizeof path, "/tmp/.X%d-lock", n);
        if (access(path, F_OK) == 0) continue;
        snprintf(path, sizeof path, "/tmp/.X11-unix/X%d", n);
        if (access(path, F_OK) == 0) continue;
        g_dispno = n;
        break;
    }
    if (g_dispno < 0) { snprintf(err, (size_t)errlen, "No free X display number"); return -1; }
    char disp[16], screen[32];
    snprintf(disp, sizeof disp, ":%d", g_dispno);
    snprintf(screen, sizeof screen, "%dx%dx24", VW, VH);

    g_xvfb = fork();
    if (g_xvfb == 0) {
        int fd = open("/dev/null", O_RDWR);
        if (fd >= 0) { dup2(fd, 0); dup2(fd, 1); dup2(fd, 2); }
        execl(XVFB_BIN, "Xvfb", disp, "-screen", "0", screen, "-nolisten", "tcp", "-noreset", (char *)NULL);
        _exit(127);
    }
    if (g_xvfb < 0) { snprintf(err, (size_t)errlen, "Could not start Xvfb"); return -1; }

    p_XSetErrorHandler(x_error);
    for (int i = 0; i < 100 && !g_dpy; i++) {   /* up to 10 s on a slow device */
        usleep(100000);
        if (waitpid(g_xvfb, NULL, WNOHANG) == g_xvfb) { g_xvfb = -1; break; }
        g_dpy = p_XOpenDisplay(disp);
    }
    if (!g_dpy) { tiles_stop(); snprintf(err, (size_t)errlen, "Xvfb did not start"); return -1; }
    int ev, er, maj, min;
    if (!p_XTestQueryExtension(g_dpy, &ev, &er, &maj, &min)) {
        tiles_stop(); snprintf(err, (size_t)errlen, "Xvfb has no XTest"); return -1;
    }

    /* keyboard map, for turning characters into key presses */
    p_XDisplayKeycodes(g_dpy, &g_min_kc, &g_max_kc);
    g_keymap = p_XGetKeyboardMapping(g_dpy, (KeyCode)g_min_kc, g_max_kc - g_min_kc + 1, &g_kpc);
    g_scratch_kc = 0;
    for (int kc = g_max_kc; kc >= g_min_kc && g_keymap; kc--) {
        int empty = 1;
        for (int j = 0; j < g_kpc; j++) if (g_keymap[(kc - g_min_kc) * g_kpc + j] != NoSymbol) empty = 0;
        if (empty) { g_scratch_kc = kc; break; }
    }

    /* capture image */
    Screen *scr = DefaultScreenOfDisplay(g_dpy);
    g_use_shm = p_XShmQueryExtension(g_dpy);
    if (g_use_shm) {
        g_img = p_XShmCreateImage(g_dpy, DefaultVisualOfScreen(scr), (unsigned)DefaultDepthOfScreen(scr),
                                  ZPixmap, NULL, &g_shm, VW, VH);
        if (g_img) {
            g_shm.shmid = shmget(IPC_PRIVATE, (size_t)g_img->bytes_per_line * VH, IPC_CREAT | 0600);
            g_shm.shmaddr = g_img->data = g_shm.shmid >= 0 ? shmat(g_shm.shmid, NULL, 0) : (char *)-1;
            g_shm.readOnly = False;
            if (g_shm.shmaddr == (char *)-1 || !p_XShmAttach(g_dpy, &g_shm)) {
                if (g_shm.shmid >= 0) shmctl(g_shm.shmid, IPC_RMID, NULL);
                g_img->data = NULL;
                g_img->f.destroy_image(g_img);
                g_img = NULL;
            } else {
                p_XSync(g_dpy, False);
            }
        }
        if (!g_img) g_use_shm = 0;
    }

    g_crawl = fork();
    if (g_crawl == 0) {
        setenv("DISPLAY", disp, 1);
        setenv("SDL_AUDIODRIVER", "dummy", 1);
        setenv("LIBGL_ALWAYS_SOFTWARE", "1", 1);
        int fd = open("/dev/null", O_RDWR);
        if (fd >= 0) { dup2(fd, 0); dup2(fd, 1); dup2(fd, 2); }
        if (chdir(home_dir()) != 0) { /* not fatal */ }
        char sz[8][48];
        snprintf(sz[0], 48, "tile_window_width=%d", VW);
        snprintf(sz[1], 48, "tile_window_height=%d", VH);
        static const char *fonts[] = {"crt", "stat", "msg", "tip", "lbl"};
        for (int i = 0; i < 5; i++) snprintf(sz[2 + i], 48, "tile_font_%s_size=%d", fonts[i], FONT_PT);
        char *argv[48];
        int a = 0;
        argv[a++] = TILES_BIN;
        const char *opts[] = {"tile_full_screen=false", sz[0], sz[1], "tile_window_ratio=0",
                              sz[2], sz[3], sz[4], sz[5], sz[6], "msg_min_height=5",
                              "tile_map_pixels=3", "game_scale=1",
                              /* opaque black message overlay, so its text can be read cell by cell */
                              "tile_overlay_col=#000000", "tile_overlay_alpha_percent=100"};
        for (size_t i = 0; i < sizeof opts / sizeof opts[0]; i++) {
            argv[a++] = "-extra-opt-last";
            argv[a++] = (char *)opts[i];
        }
        argv[a] = NULL;
        execv(TILES_BIN, argv);
        _exit(127);
    }
    if (g_crawl < 0) { tiles_stop(); snprintf(err, (size_t)errlen, "Could not start crawl-tiles"); return -1; }
    g_last_cap = 0;
    g_have_frame = 0;
    return 0;
}

/* ---------- capture ---------- */
static inline uint32_t px(int x, int y)
{
    if (!g_img || x < 0 || y < 0 || x >= VW || y >= VH) return 0;
    return *(uint32_t *)(g_img->data + (size_t)y * (size_t)g_img->bytes_per_line + (size_t)x * 4) & 0xffffff;
}

int tiles_update(void)
{
    if (!g_dpy) return 0;
    while (p_XPending(g_dpy)) { XEvent e; p_XNextEvent(g_dpy, &e); }
    long t = now_ms();
    if (t - g_last_cap < FRAME_MS) return 0;
    g_last_cap = t;
    Window root = DefaultRootWindow(g_dpy);
    if (g_use_shm) {
        if (!p_XShmGetImage(g_dpy, root, g_img, 0, 0, AllPlanes)) return 0;
    } else {
        XImage *im = p_XGetImage(g_dpy, root, 0, 0, VW, VH, AllPlanes, ZPixmap);
        if (!im) return 0;
        if (g_img) g_img->f.destroy_image(g_img);
        g_img = im;
    }
    if (g_img->bits_per_pixel != 32) return 0;
    uint32_t h = 2166136261u;
    for (int y = 1; y < VH; y += 3)
        for (int x = (y * 7) % 5; x < VW; x += 5) h = (h ^ px(x, y)) * 16777619u;
    int changed = !g_have_frame || h != g_frame_hash;
    g_frame_hash = h;
    g_have_frame = 1;
    return changed;
}

/* ---------- keys ---------- */
static int find_keycode(KeySym ks, int *shift)
{
    if (!g_keymap) return 0;
    for (int kc = g_min_kc; kc <= g_max_kc; kc++)
        for (int j = 0; j < 2 && j < g_kpc; j++)
            if (g_keymap[(kc - g_min_kc) * g_kpc + j] == ks) { *shift = j; return kc; }
    if (!g_scratch_kc) return 0;
    KeySym syms[2] = {ks, ks};
    p_XChangeKeyboardMapping(g_dpy, g_scratch_kc, 2, syms, 1);
    p_XSync(g_dpy, False);
    *shift = 0;
    return g_scratch_kc;
}

static void tap(KeySym ks, int mods)
{
    int shift = 0;
    int kc = find_keycode(ks, &shift);
    if (!kc) return;
    if (mods & MOD_SHIFT) shift = 1;
    int kc_sh = p_XKeysymToKeycode(g_dpy, XK_Shift_L);
    int kc_ct = p_XKeysymToKeycode(g_dpy, XK_Control_L);
    int kc_al = p_XKeysymToKeycode(g_dpy, XK_Alt_L);
    if (shift) p_XTestFakeKeyEvent(g_dpy, (unsigned)kc_sh, True, 0);
    if (mods & MOD_CTRL) p_XTestFakeKeyEvent(g_dpy, (unsigned)kc_ct, True, 0);
    if (mods & MOD_ALT) p_XTestFakeKeyEvent(g_dpy, (unsigned)kc_al, True, 0);
    p_XTestFakeKeyEvent(g_dpy, (unsigned)kc, True, 0);
    p_XTestFakeKeyEvent(g_dpy, (unsigned)kc, False, 0);
    if (mods & MOD_ALT) p_XTestFakeKeyEvent(g_dpy, (unsigned)kc_al, False, 0);
    if (mods & MOD_CTRL) p_XTestFakeKeyEvent(g_dpy, (unsigned)kc_ct, False, 0);
    if (shift) p_XTestFakeKeyEvent(g_dpy, (unsigned)kc_sh, False, 0);
    p_XFlush(g_dpy);
    g_last_cap = 0;   /* capture soon */
}

void tiles_key(const key_event_t *k)
{
    if (!g_dpy || !k->pressed) return;
    int mods = k->mods & (MOD_CTRL | MOD_ALT);
    switch (k->type) {
    case K_CHAR: {
        uint32_t c = k->ch;
        KeySym ks = c == ' ' ? XK_space : c < 0x100 ? (KeySym)c : (KeySym)(0x01000000 | c);
        tap(ks, mods);
        return;
    }
    case K_ENTER: tap(XK_Return, mods); return;
    case K_BACKSPACE: tap(XK_BackSpace, mods); return;
    case K_ESC: tap(XK_Escape, mods); return;
    case K_TAB: tap(XK_Tab, mods | (k->mods & MOD_SHIFT)); return;
    case K_UP: tap(XK_Up, k->mods & (MOD_SHIFT | MOD_CTRL | MOD_ALT)); return;
    case K_DOWN: tap(XK_Down, k->mods & (MOD_SHIFT | MOD_CTRL | MOD_ALT)); return;
    case K_LEFT: tap(XK_Left, k->mods & (MOD_SHIFT | MOD_CTRL | MOD_ALT)); return;
    case K_RIGHT: tap(XK_Right, k->mods & (MOD_SHIFT | MOD_CTRL | MOD_ALT)); return;
    case K_HOME: tap(XK_Home, mods); return;
    case K_END: tap(XK_End, mods); return;
    case K_PGUP: tap(XK_Prior, mods); return;
    case K_PGDN: tap(XK_Next, mods); return;
    case K_DEL: tap(XK_Delete, mods); return;
    }
}

/* ---------- layout detection ----------
 * crawl-tiles at 1280x680 with 26 pt fonts: the dungeon view on the left
 * (centred on the player), the stats sidebar to its right with orange
 * labels on 32 px lines, the message overlay on top of the view. */
#define LINE 32
typedef struct { int sx, rx, mapw, nmsg; } tlayout_t;

static int is_label(uint32_t p)
{
    int r = (p >> 16) & 255, g = (p >> 8) & 255, b = p & 255;
    return r > 140 && g > 60 && g < 120 && b < 40 && r > g + 50;
}

static int detect_layout(tlayout_t *L)
{
    /* "Health:"/"HP:" label on line 2, "Magic:"/"MP:" on line 3, "AC:" on line 4 */
    int sx = -1;
    for (int x = 300; x < VW - 200 && sx < 0; x++)
        for (int y = 2 * LINE + 4; y < 3 * LINE - 4; y++)
            if (is_label(px(x, y))) { sx = x; break; }
    if (sx < 0) return 0;
    int need[2] = {3, 4};
    for (int i = 0; i < 2; i++) {
        int ok = 0;
        for (int x = sx; x < sx + 40 && !ok; x++)
            for (int y = need[i] * LINE + 4; y < (need[i] + 1) * LINE - 4; y++)
                if (is_label(px(x, y))) { ok = 1; break; }
        if (!ok) return 0;
    }
    /* right column ("Str:") on line 4 */
    int rx = -1;
    for (int x = sx + 120; x < VW && rx < 0; x++)
        for (int y = 4 * LINE + 4; y < 5 * LINE - 4; y++)
            if (is_label(px(x, y))) { rx = x; break; }
    L->sx = sx - 2;
    L->rx = rx > 0 ? rx - 2 : sx + 288;
    L->mapw = sx - 4;
    L->nmsg = 5;
    return 1;
}

/* ---------- composing ---------- */
/* Scale the virtual-screen rectangle starting at (sx, sy), at s screen
 * pixels per virtual pixel, into the screen rectangle (dx, dy, dw, dh),
 * averaging the covered pixels. Outside the clip box (cx0..cx1) is black. */
static void blit(fb_t *fb, double sx, double sy, double s, int dx, int dy, int dw, int dh,
                 int cx0, int cy0, int cx1, int cy1)
{
    for (int y = 0; y < dh; y++) {
        int Y = dy + y;
        if (Y < 0 || Y >= SCREEN_H) continue;
        int y0 = (int)(sy + y / s), y1 = (int)(sy + (y + 1) / s);
        if (y1 <= y0) y1 = y0 + 1;
        for (int x = 0; x < dw; x++) {
            int X = dx + x;
            if (X < 0 || X >= SCREEN_W) continue;
            int x0 = (int)(sx + x / s), x1 = (int)(sx + (x + 1) / s);
            if (x1 <= x0) x1 = x0 + 1;
            unsigned r = 0, g = 0, b = 0, n = 0;
            for (int yy = y0; yy < y1; yy++)
                for (int xx = x0; xx < x1; xx++) {
                    uint32_t p = (xx < cx0 || xx >= cx1 || yy < cy0 || yy >= cy1) ? 0 : px(xx, yy);
                    r += p >> 16 & 255; g += p >> 8 & 255; b += p & 255; n++;
                }
            fb->px[Y * SCREEN_W + X] = ((r / n) << 16) | ((g / n) << 8) | (b / n);
        }
    }
}

/* right edge of the text in a band, or x0 if it's empty */
static int band_end(int x0, int x1, int y0)
{
    int end = x0;
    for (int x = x0; x < x1; x += 1)
        for (int y = y0 + 2; y < y0 + LINE - 2; y += 2) {
            uint32_t p = px(x, y);
            int mx = (int)((p >> 16) & 255);
            if (((p >> 8) & 255) > (unsigned)mx) mx = (int)((p >> 8) & 255);
            if ((p & 255) > (unsigned)mx) mx = (int)(p & 255);
            if (mx > 110) { end = x + 1; break; }
        }
    return end;
}

#define S_TEXT (10.0 / LINE)   /* stats / message lines become 10 px tall */

/* Draw text band (x0..x1, line) at (dx, dy), at most maxw wide. Returns height. */
static int draw_band(fb_t *fb, int x0, int x1, int line, int dx, int dy, int maxw)
{
    int e = band_end(x0, x1, line * LINE);
    if (e <= x0) return 0;
    int w = (int)((e - x0) * S_TEXT + 1);
    if (w > maxw) w = maxw;
    blit(fb, x0, line * LINE, S_TEXT, dx, dy, w, 10, 0, 0, VW, VH);
    return 10;
}

/* ---- messages ----
 * The message overlay uses a monospaced font (VeraMono 26 pt): 16x32 px
 * cells on a black background, column 0 holding the turn marker '_'.
 * Its lines are rebuilt as cell lists, lines Crawl wrapped are joined, and
 * the result is re-wrapped to the width of the screen area, so messages
 * are read as text at 5x10 px per character. */
#define CELL_W 16
#define MAX_CELLS 256
typedef struct { short row, col; } cref_t;
typedef struct { short n; cref_t c[MAX_CELLS]; } mline_t;

static int cell_ink(int row, int col)
{
    for (int y = row * LINE + 3; y < (row + 1) * LINE - 2; y += 1)
        for (int x = col * CELL_W + 1; x < (col + 1) * CELL_W - 1; x += 1) {
            uint32_t p = px(x, y);
            if (((p >> 16) & 255) > 90 || ((p >> 8) & 255) > 90 || (p & 255) > 110) return 1;
        }
    return 0;
}

/* a message row: mostly pure black (the opaque overlay) with some text */
static int msg_row_len(const tlayout_t *L, int row)
{
    int black = 0, total = 0;
    for (int y = row * LINE + 1; y < (row + 1) * LINE; y += 3)
        for (int x = 0; x < L->mapw; x += 3, total++) if (px(x, y) == 0) black++;
    if (black * 100 < total * 80) return -1;          /* map tiles, not the overlay */
    int cells = L->mapw / CELL_W, len = 0;
    for (int c = 0; c < cells; c++) if (cell_ink(row, c)) len = c + 1;
    return len;
}

/* Fill out[] with up to max display lines of at most width cells, newest last. */
static int message_lines(const tlayout_t *L, int width, mline_t *out, int max)
{
    static mline_t logical[8];
    int nl = 0, cells = L->mapw / CELL_W, prev_len = 0;
    for (int r = 0; r < 8; r++) {
        int len = msg_row_len(L, r);
        if (len < 0) break;
        if (len == 0) { prev_len = 0; continue; }
        int cont = nl > 0 && prev_len >= cells - 4 && !cell_ink(r, 0);
        mline_t *m = cont ? &logical[nl - 1] : &logical[nl++];
        if (!cont) m->n = 0;
        int c0 = cont ? 1 : 0;
        if (cont && m->n < MAX_CELLS) m->c[m->n++] = (cref_t){-1, -1};   /* space */
        for (int c = c0; c < len && m->n < MAX_CELLS; c++) m->c[m->n++] = (cref_t){(short)r, (short)c};
        prev_len = len;
    }
    static mline_t disp[32];
    int nd = 0;
    for (int i = 0; i < nl; i++) {
        mline_t *m = &logical[i];
        int pos = 0, first = 1;
        while (pos < m->n && nd < 32) {
            int ind = first ? 0 : 2, w = width - ind, len = m->n - pos;
            if (len > w) {
                len = w;
                for (int j = w; j > w / 2; j--) {
                    cref_t c = m->c[pos + j];
                    if (c.row < 0 || !cell_ink(c.row, c.col)) { len = j; break; }
                }
            }
            mline_t *d = &disp[nd++];
            d->n = 0;
            for (int j = 0; j < ind; j++) d->c[d->n++] = (cref_t){-1, -1};
            for (int j = 0; j < len; j++) d->c[d->n++] = m->c[pos + j];
            pos += len;
            while (pos < m->n && (m->c[pos].row < 0 || !cell_ink(m->c[pos].row, m->c[pos].col))) pos++;
            first = 0;
        }
    }
    int from = nd > max ? nd - max : 0;
    for (int i = from; i < nd; i++) out[i - from] = disp[i];
    return nd - from;
}

/* newest messages, bottom-aligned at `bottom`, in a box (dx, w) */
static void draw_messages(fb_t *fb, const tlayout_t *L, int n, int dx, int bottom, int w)
{
    static mline_t ml[8];
    if (n > 8) n = 8;
    int k = message_lines(L, (w - 2) / 5, ml, n);
    if (!k) return;
    int y = bottom - k * 10;
    fb_rect(fb, dx, y - 2, w, k * 10 + 2, 0x000000);
    fb_rect(fb, dx, y - 2, w, 1, 0x262a36);
    for (int i = 0; i < k; i++, y += 10)
        for (int j = 0; j < ml[i].n; j++) {
            cref_t c = ml[i].c[j];
            if (c.row < 0) continue;
            blit(fb, c.col * CELL_W, c.row * LINE, S_TEXT, dx + 1 + j * 5, y, 5, 10, 0, 0, L->mapw, VH);
        }
}

static void map_view(fb_t *fb, const tlayout_t *L, double s, int dx, int dw)
{
    double cw = dw / s, ch = SCREEN_H / s;
    double cx = L->mapw / 2.0, cy = VH / 2.0;   /* crawl centres the view on the player */
    blit(fb, cx - cw / 2, cy - ch / 2, s, dx, 0, dw, SCREEN_H, 0, 0, L->mapw, VH);
}

static void stats_box(fb_t *fb, const tlayout_t *L, int x, int y, int w, int lines_l, const int *ll,
                      int lines_r, const int *rl)
{
    int h = 0;
    for (int i = 0; i < lines_l; i++) h += band_end(L->sx, L->rx, ll[i] * LINE) > L->sx ? 10 : 0;
    for (int i = 0; i < lines_r; i++) h += band_end(L->rx, VW, rl[i] * LINE) > L->rx ? 10 : 0;
    fb_rect(fb, x, y, w, h + 2, 0x101216);
    y += 1;
    for (int i = 0; i < lines_l; i++) y += draw_band(fb, L->sx, L->rx, ll[i], x + 2, y, w - 3);
    for (int i = 0; i < lines_r; i++) y += draw_band(fb, L->rx, VW, rl[i], x + 2, y, w - 3);
}

/* menus, popups and other screens without the sidebar */
static int g_scroll, g_scroll_max;
static int g_bb[4] = {-1, -1, -1, -1};

static void text_view(fb_t *fb, double s)
{
    int x0 = VW, y0 = VH, x1 = 0, y1 = 0;
    for (int y = 0; y < VH; y += 2)
        for (int x = 0; x < VW; x += 2) {
            uint32_t p = px(x, y);
            /* bright pixels only: crawl dims whatever is behind a popup */
            if (((p >> 16) & 255) > 190 || ((p >> 8) & 255) > 190 || (p & 255) > 220) {
                if (x < x0) x0 = x;
                if (x > x1) x1 = x;
                if (y < y0) y0 = y;
                if (y > y1) y1 = y;
            }
        }
    if (x1 < x0) { x0 = 0; x1 = VW - 1; y0 = 0; y1 = VH - 1; }
    x0 -= 4; y0 -= 4; x1 += 4; y1 += 4;
    if (abs(x0 - g_bb[0]) > 40 || abs(y0 - g_bb[1]) > 40 || abs(x1 - g_bb[2]) > 40) g_scroll = 0;
    g_bb[0] = x0; g_bb[1] = y0; g_bb[2] = x1; g_bb[3] = y1;
    if ((x1 - x0) * s > SCREEN_W) s = (double)SCREEN_W / (x1 - x0);   /* fit the width */
    if (s < 0.25) s = 0.25;
    double cw = SCREEN_W / s, ch = SCREEN_H / s;
    double sx = (x1 - x0) <= cw ? (x0 + x1) / 2.0 - cw / 2 : x0;
    double sy;
    if ((y1 - y0) <= ch) { sy = (y0 + y1) / 2.0 - ch / 2; g_scroll_max = 0; }
    else {
        g_scroll_max = (int)((y1 - y0) - ch);
        if (g_scroll > g_scroll_max) g_scroll = g_scroll_max;
        sy = y0 + g_scroll;
    }
    blit(fb, sx, sy, s, 0, 0, SCREEN_W, SCREEN_H, 0, 0, VW, VH);
    if (g_scroll_max) {
        int bh = (int)(SCREEN_H * ch / (y1 - y0));
        int by = (SCREEN_H - bh) * g_scroll / g_scroll_max;
        fb_rect(fb, SCREEN_W - 2, 0, 2, SCREEN_H, 0x202020);
        fb_rect(fb, SCREEN_W - 2, by, 2, bh, 0xffb000);
    }
}

int tiles_scroll(int dir)
{
    if (!g_scroll_max) return 0;
    if ((dir < 0 && g_scroll == 0) || (dir > 0 && g_scroll >= g_scroll_max)) return 0;
    g_scroll += dir * 200;
    if (g_scroll < 0) g_scroll = 0;
    if (g_scroll > g_scroll_max) g_scroll = g_scroll_max;
    return 1;
}

void tiles_render(fb_t *fb, int view)
{
    fb_clear(fb, 0);
    if (!g_have_frame) return;
    if (view == TV_FIT) { g_scroll_max = 0; blit(fb, 0, 0, 0.25, 0, 0, SCREEN_W, SCREEN_H, 0, 0, VW, VH); return; }
    tlayout_t L;
    if (!detect_layout(&L)) {
        text_view(fb, view == TV_MEDIUM ? 0.4 : view == TV_LARGE ? 0.5 : 0.625);
        return;
    }
    g_scroll_max = 0;
    static const int hpmp[] = {2, 3};
    if (view == TV_MEDIUM) {
        const int mw = 206;
        map_view(fb, &L, 0.42, 0, mw);
        static const int left[] = {0, 2, 3, 4, 5, 6, 7, 9}, right[] = {4, 5, 6, 7, 8};
        fb_rect(fb, mw, 0, 1, SCREEN_H, 0x262a36);
        stats_box(fb, &L, mw + 1, 0, SCREEN_W - mw - 1, 8, left, 5, right);
        draw_messages(fb, &L, 3, 0, SCREEN_H, SCREEN_W);
    } else {
        map_view(fb, &L, view == TV_LARGE ? 0.6 : 1.0, 0, SCREEN_W);
        stats_box(fb, &L, SCREEN_W - 96, 0, 96, 2, hpmp, 0, NULL);
        draw_messages(fb, &L, view == TV_LARGE ? 3 : 2, 0, SCREEN_H, SCREEN_W);
    }
}
