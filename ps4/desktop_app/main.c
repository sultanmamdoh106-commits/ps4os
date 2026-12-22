/*
 * ps4os - desktop test app (foreground fake PKG).
 *
 * Same ps4os desktop drawing as ../desktop_test (panel, icons, windows,
 * cursor), but built as a fake-signed application so the app owns the PS4
 * display (foreground VideoOut).
 *
 * Controls (DualShock 4):
 *   left stick / d-pad : move the mouse pointer
 *   X (cross)          : click: focus a window, close it with its red x,
 *                        open/focus an app icon
 *   O (circle)         : close the window under the pointer
 *
 * Only changed areas are copied to the VideoOut buffers, so moving the
 * pointer runs at about 60 FPS.
 *
 * It stays on the TV until the user closes it (PS button -> Close
 * Application). It does not exit by itself.
 *
 * Build: see README.md (needs the OpenOrbis PS4 toolchain).
 */

#include <dirent.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include <orbis/Pad.h>
#include <orbis/Rtc.h>
#include <orbis/SystemService.h>
#include <orbis/UserService.h>
#include <orbis/VideoOut.h>
#include <orbis/_types/kernel.h>
#include <orbis/_types/pad.h>
#include <orbis/_types/user.h>
#include <orbis/_types/video.h>
#include <orbis/libkernel.h>

#include "font.h"

#define LOGFILE "/data/ps4os-desktop.log"
static FILE *g_log;

static void log_open(void) {
    g_log = fopen(LOGFILE, "w");
}

static void log_line(const char *fmt, ...) {
    if (!g_log) return;
    va_list ap;
    va_start(ap, fmt);
    vfprintf(g_log, fmt, ap);
    va_end(ap);
    fputc('\n', g_log);
    fflush(g_log);
}

static void notify(const char *message) {
    OrbisNotificationRequest req;
    memset(&req, 0, sizeof(req));
    req.type = NotificationRequest;
    strncpy(req.message, message, sizeof(req.message) - 1);
    sceKernelSendNotificationRequest(0, &req, sizeof(req), 0);
}

#define BUS_MAIN 0
#define PIXEL_FORMAT_A8B8G8R8_SRGB 0x80002200u
#define TILING_MODE_LINEAR 1u
#define ASPECT_RATIO_NONE 0u
#define FLIP_60HZ 0
#define FLIP_VSYNC 1

#define BUFFER_COUNT 2
#define BYTES_PER_PIXEL 4
#define DMEM_ALIGNMENT (2u * 1024u * 1024u)
#define WC_GARLIC 3
#define PROT_CPU_RW_GPU_RW 0x33

/* ---- palette ---- */

#define RGB(r,g,b) ((uint32_t)(r) | ((uint32_t)(g) << 8) | ((uint32_t)(b) << 16) | 0xff000000u)
#define V6(v) (((v) * 255 + 31) / 63)

#define BLACK 0
#define WHITE 1
#define LGRAY 2
#define DGRAY 3
#define BG 4
#define BG2 5
#define PANEL 6
#define PANEL_HI 7
#define WIN 8
#define TITLE 9
#define TITLE_OFF 10
#define RED 11
#define INK 12
#define ACCENT 13
#define GREEN 14
#define YELLOW 15
#define CYAN 16
#define GOLD 17
#define TERM_BG 18
#define TERM_FG 19
#define SHADOW 20

static const uint32_t PALETTE_RGB[21] = {
    RGB(V6(0),V6(0),V6(0)),       /* 0 BLACK */
    RGB(V6(63),V6(63),V6(63)),    /* 1 WHITE */
    RGB(V6(48),V6(52),V6(56)),    /* 2 LGRAY */
    RGB(V6(24),V6(28),V6(36)),    /* 3 DGRAY */
    RGB(V6(10),V6(22),V6(44)),    /* 4 BG */
    RGB(V6(4),V6(12),V6(28)),     /* 5 BG2 */
    RGB(V6(20),V6(32),V6(52)),    /* 6 PANEL */
    RGB(V6(46),V6(62),V6(86)),    /* 7 PANEL_HI */
    RGB(V6(60),V6(60),V6(56)),    /* 8 WIN */
    RGB(V6(16),V6(44),V6(60)),    /* 9 TITLE */
    RGB(V6(34),V6(42),V6(52)),    /* 10 TITLE_OFF */
    RGB(V6(58),V6(18),V6(18)),    /* 11 RED */
    RGB(V6(6),V6(10),V6(16)),     /* 12 INK */
    RGB(V6(20),V6(58),V6(60)),    /* 13 ACCENT */
    RGB(V6(28),V6(58),V6(28)),    /* 14 GREEN */
    RGB(V6(60),V6(54),V6(18)),    /* 15 YELLOW */
    RGB(V6(24),V6(56),V6(60)),    /* 16 CYAN */
    RGB(V6(52),V6(40),V6(12)),    /* 17 GOLD */
    RGB(V6(4),V6(6),V6(10)),      /* 18 TERM_BG */
    RGB(V6(40),V6(58),V6(36)),    /* 19 TERM_FG */
    RGB(V6(22),V6(26),V6(34)),    /* 20 SHADOW */
};

/* ---- 320x200 back buffer ---- */

#define W 320
#define H 200

static uint8_t BACK[W * H];

static void clearbuf(uint8_t color) {
    memset(BACK, color, sizeof(BACK));
}

static inline void pixel(int x, int y, uint8_t color) {
    if (x < 0 || y < 0 || x >= W || y >= H) return;
    BACK[y * W + x] = color;
}

static void fill_rect(int x, int y, int w, int h, uint8_t color) {
    if (w <= 0 || h <= 0) return;
    int x0 = x < 0 ? 0 : x;
    int y0 = y < 0 ? 0 : y;
    int x1 = x + w; if (x1 > W) x1 = W;
    int y1 = y + h; if (y1 > H) y1 = H;
    if (x0 >= x1 || y0 >= y1) return;
    for (int yy = y0; yy < y1; yy++)
        for (int xx = x0; xx < x1; xx++)
            BACK[yy * W + xx] = color;
}

static void rect(int x, int y, int w, int h, uint8_t color) {
    fill_rect(x, y, w, 1, color);
    fill_rect(x, y + h - 1, w, 1, color);
    fill_rect(x, y, 1, h, color);
    fill_rect(x + w - 1, y, 1, h, color);
}

static void put_char(int x, int y, unsigned char ch, uint8_t color) {
    int idx;
    if (ch >= 32 && ch <= 126) idx = ch - 32;
    else idx = '?' - 32;
    for (int col = 0; col < 5; col++) {
        uint8_t bits = PS4OS_FONT[idx][col];
        for (int row = 0; row < 7; row++) {
            if ((bits >> row) & 1) {
                pixel(x + col, y + row, color);
            }
        }
    }
}

static void text(int x, int y, const char *s, uint8_t color) {
    int cx = x;
    for (const char *p = s; *p; p++) {
        if (*p >= 0x20) put_char(cx, y, (unsigned char)*p, color);
        cx += 6;
    }
}

static int text_width(const char *s) {
    int n = 0;
    for (const char *p = s; *p; p++) n++;
    return n * 6;
}

/* ---- desktop state (mirrors ps4os desktop.rs) ---- */

#define WIN_COUNT 4
#define K_TERM 0
#define K_FILES 1
#define K_TASKS 2
#define K_ABOUT 3

typedef struct { int open, x, y, w, h; const char *title; } Win;

static Win WINS[WIN_COUNT];
static int ZORDER[WIN_COUNT] = {3, 2, 1, 0};
static int FOCUS = 0;

static const Win DEFAULT_WINS[WIN_COUNT] = {
    {0, 62, 22, 252, 146, "Terminal"},
    {0, 72, 28, 172, 120, "Files - RamFS /"},
    {0, 80, 30, 190, 130, "Tasks"},
    {0, 90, 40, 190, 100, "About ps4os"},
};

/* terminal buffer */
#define TERM_COLS 41
#define TERM_LINES 96
static char TERM[TERM_LINES][TERM_COLS];
static int TERM_ROW = 0, TERM_COL = 0;

static void term_reset(void) {
    for (int r = 0; r < TERM_LINES; r++)
        for (int c = 0; c < TERM_COLS; c++) TERM[r][c] = ' ';
    TERM_ROW = 0; TERM_COL = 0;
}

static void term_put(char b) {
    switch (b) {
        case '\n': TERM_COL = 0; TERM_ROW++; if (TERM_ROW >= TERM_LINES) {
            for (int r = 1; r < TERM_LINES; r++) memcpy(TERM[r-1], TERM[r], TERM_COLS);
            for (int c = 0; c < TERM_COLS; c++) TERM[TERM_LINES-1][c] = ' ';
            TERM_ROW = TERM_LINES - 1;
        } break;
        case '\r': TERM_COL = 0; break;
        case 0x08: if (TERM_COL > 0) { TERM_COL--; TERM[TERM_ROW][TERM_COL] = ' '; } break;
        default:
            if (b >= 0x20 && b < 0x7f) {
                TERM[TERM_ROW][TERM_COL] = b;
                TERM_COL++;
                if (TERM_COL >= TERM_COLS) { TERM_COL = 0; TERM_ROW++; if (TERM_ROW >= TERM_LINES) {
                    for (int r = 1; r < TERM_LINES; r++) memcpy(TERM[r-1], TERM[r], TERM_COLS);
                    for (int c = 0; c < TERM_COLS; c++) TERM[TERM_LINES-1][c] = ' ';
                    TERM_ROW = TERM_LINES - 1;
                } }
            }
    }
}

/* ---- live data: clock, FPS, files ---- */

static int g_hour = 0, g_min = 0, g_sec = 0;
static int g_fps = 0;
static time_t g_start_time = 0;

static void refresh_clock(void) {
    TimeTable t;
    memset(&t, 0, sizeof(t));
    if (sceRtcGetCurrentClockLocalTime(&t) == 0) {
        g_hour = t.hour;
        g_min = t.minute;
        g_sec = t.second;
    }
}

#define FILE_MAX 9
#define FILE_NAME_LEN 25
static char FILE_NAMES[FILE_MAX][FILE_NAME_LEN + 1];
static int FILE_COUNT = 0;

static void refresh_files(const char *dir) {
    FILE_COUNT = 0;
    DIR *d = opendir(dir);
    if (!d) {
        log_line("opendir(%s) failed", dir);
        return;
    }
    struct dirent *e;
    while ((e = readdir(d)) != NULL && FILE_COUNT < FILE_MAX) {
        const char *n = e->d_name;
        if (!n || !n[0]) continue;
        if (strcmp(n, ".") == 0 || strcmp(n, "..") == 0) continue;
        strncpy(FILE_NAMES[FILE_COUNT], n, FILE_NAME_LEN);
        FILE_NAMES[FILE_COUNT][FILE_NAME_LEN] = 0;
        FILE_COUNT++;
    }
    closedir(d);
    log_line("opendir(%s) -> %d entries", dir, FILE_COUNT);
}

/* ---- drawing ---- */

#define PANEL_H 14

static void draw_panel(void) {
    fill_rect(0, 0, W, PANEL_H, PANEL);
    fill_rect(0, PANEL_H - 1, W, 1, PANEL_HI);
    text(4, 3, "ps4os", WHITE);
    text(38, 3, "desktop", LGRAY);
    /* FPS */
    char fps[8];
    snprintf(fps, sizeof(fps), "%d fps", g_fps);
    text(W - 6 - 5 * 6 - 8 - 5 * 6, 3, fps, (g_fps >= 40) ? GREEN : YELLOW);
    /* real clock HH:MM */
    char clock[6];
    snprintf(clock, sizeof(clock), "%02d:%02d", g_hour, g_min);
    int cx = W - 6 - 5 * 6;
    for (int i = 0; i < 5; i++) put_char(cx + i * 6, 3, (unsigned char)clock[i], WHITE);
}

static void draw_icon(int ix, int iy, int kind, const char *label) {
    if (kind == K_TERM) {
        fill_rect(ix, iy, 24, 22, TERM_BG);
        rect(ix, iy, 24, 22, LGRAY);
        text(ix + 4, iy + 7, ">_", GREEN);
    } else if (kind == K_FILES) {
        fill_rect(ix + 1, iy + 3, 10, 4, GOLD);
        fill_rect(ix + 1, iy + 6, 22, 14, YELLOW);
        rect(ix, iy + 2, 24, 19, INK);
    } else if (kind == K_TASKS) {
        fill_rect(ix, iy, 24, 22, PANEL);
        rect(ix, iy, 24, 22, LGRAY);
        fill_rect(ix + 3, iy + 14, 4, 5, GREEN);
        fill_rect(ix + 9, iy + 9, 4, 10, CYAN);
        fill_rect(ix + 15, iy + 5, 4, 14, YELLOW);
    } else {
        fill_rect(ix, iy, 24, 22, TITLE);
        rect(ix, iy, 24, 22, LGRAY);
        text(ix + 10, iy + 7, "i", WHITE);
    }
    int lw = text_width(label);
    text(ix + 12 - lw / 2, iy + 24, label, LGRAY);
}

static const char *ICON_LABELS[4] = {"Terminal", "Files", "Tasks", "About"};
static const int ICON_POS[4][2] = {{12,24},{12,58},{12,92},{12,126}};

static void draw_icons(void) {
    for (int k = 0; k < 4; k++) {
        draw_icon(ICON_POS[k][0], ICON_POS[k][1], k, ICON_LABELS[k]);
    }
}

static void draw_term_win(Win w) {
    int cx = w.x + 1;
    int cy = w.y + 14;
    int cw = w.w - 2;
    int chh = w.h - 15;
    fill_rect(cx, cy, cw, chh, TERM_BG);
    int vis_rows = (chh - 2) / 8;
    if (vis_rows < 1) vis_rows = 1;
    int start = (TERM_ROW + 1 >= vis_rows) ? (TERM_ROW + 1 - vis_rows) : 0;
    for (int r = start; r <= TERM_ROW; r++) {
        int row_y = cy + 2 + (r - start) * 8;
        int len = (r == TERM_ROW) ? TERM_COL : TERM_COLS;
        for (int c = 0; c < len; c++) {
            char ch = TERM[r][c];
            if (ch != ' ') put_char(cx + 3 + c * 6, row_y, (unsigned char)ch, TERM_FG);
        }
    }
    /* cursor */
    int cur_y = cy + 2 + (TERM_ROW - start) * 8;
    fill_rect(cx + 3 + TERM_COL * 6, cur_y + 7, 5, 1, TERM_FG);
}

static void draw_files_win(Win w) {
    fill_rect(w.x + 1, w.y + 14, w.w - 2, w.h - 15, WIN);
    int x = w.x + 5, y = w.y + 17;
    text(x, y, "/data", ACCENT);
    y += 10;
    if (FILE_COUNT == 0) {
        text(x, y, "(empty or no access)", DGRAY);
    }
    for (int i = 0; i < FILE_COUNT; i++) {
        text(x, y, FILE_NAMES[i], INK);
        y += 9;
    }
}

static void draw_tasks_win(Win w) {
    fill_rect(w.x + 1, w.y + 14, w.w - 2, w.h - 15, WIN);
    int x = w.x + 5, y = w.y + 17;
    text(x, y, "ID NAME      STATE", ACCENT); y += 10;
    text(x, y, "1  desktop   running", INK); y += 9;
    long up = (g_start_time > 0) ? (long)(time(NULL) - g_start_time) : 0;
    if (up < 0) up = 0;
    char line[32];
    snprintf(line, sizeof(line), "up  %02ld:%02ld:%02ld", up / 3600, (up / 60) % 60, up % 60);
    text(x, y, line, INK); y += 9;
    snprintf(line, sizeof(line), "fps %d", g_fps);
    text(x, y, line, INK); y += 9;
    snprintf(line, sizeof(line), "pad %s", "ok");
    text(x, y, line, INK); y += 9;
    snprintf(line, sizeof(line), "time %02d:%02d:%02d", g_hour, g_min, g_sec);
    text(x, y, line, INK);
}

static void draw_about_win(Win w) {
    fill_rect(w.x + 1, w.y + 14, w.w - 2, w.h - 15, WIN);
    int x = w.x + 5, y = w.y + 17;
    text(x, y, "ps4os 0.1.0", ACCENT); y += 10;
    text(x, y, "Rust no_std kernel", INK); y += 9;
    text(x, y, "ported to PS4 VideoOut", INK); y += 9;
    text(x, y, "PS4 Slim fw 9.00", INK);
}

static void draw_window(int k) {
    Win w = WINS[k];
    /* shadow */
    fill_rect(w.x + 3, w.y + 3, w.w, w.h, SHADOW);
    fill_rect(w.x, w.y, w.w, w.h, WIN);
    rect(w.x, w.y, w.w, w.h, INK);
    fill_rect(w.x + 1, w.y + 1, w.w - 2, 12, (FOCUS == k) ? TITLE : TITLE_OFF);
    text(w.x + 4, w.y + 4, w.title, WHITE);
    /* close button */
    fill_rect(w.x + w.w - 11, w.y + 3, 8, 8, RED);
    text(w.x + w.w - 9, w.y + 4, "x", WHITE);

    if (k == K_TERM) draw_term_win(w);
    else if (k == K_FILES) draw_files_win(w);
    else if (k == K_TASKS) draw_tasks_win(w);
    else draw_about_win(w);
}

static const char *CURSOR[17] = {
    "X          ",
    "XX         ",
    "X.X        ",
    "X..X       ",
    "X...X      ",
    "X....X     ",
    "X.....X    ",
    "X......X   ",
    "X.......X  ",
    "X........X ",
    "X.....XXXXX",
    "X..X..X    ",
    "X.X X..X   ",
    "XX  X..X   ",
    "X    X..X  ",
    "     X..X  ",
    "      XX   ",
};

static void draw_cursor(int mx, int my) {
    for (int row = 0; row < 17; row++) {
        for (int col = 0; col < 11; col++) {
            char ch = CURSOR[row][col];
            if (ch == 'X') pixel(mx + col, my + row, BLACK);
            else if (ch == '.') pixel(mx + col, my + row, WHITE);
        }
    }
}

static int MOUSE_X = W / 2;
static int MOUSE_Y = H / 2;

static void draw_scene(void) {
    clearbuf(BG);
    /* darker band at bottom of wallpaper */
    fill_rect(0, 150, W, 50, BG2);
    fill_rect(0, 18, W, 1, BG2);
    draw_icons();
    for (int pos = 0; pos < WIN_COUNT; pos++) {
        int k = ZORDER[pos];
        if (WINS[k].open) draw_window(k);
    }
    draw_panel();
    draw_cursor(MOUSE_X, MOUSE_Y);
}

/* ---- window / icon interaction ---- */

static int window_at(int mx, int my) {
    /* topmost first: last entry in ZORDER is drawn last (in front) */
    for (int i = WIN_COUNT - 1; i >= 0; i--) {
        int k = ZORDER[i];
        if (!WINS[k].open) continue;
        Win *w = &WINS[k];
        if (mx >= w->x && mx < w->x + w->w && my >= w->y && my < w->y + w->h) return k;
    }
    return -1;
}

static void bring_to_front(int k) {
    int pos = -1;
    for (int i = 0; i < WIN_COUNT; i++) {
        if (ZORDER[i] == k) { pos = i; break; }
    }
    if (pos < 0) return;
    for (int i = pos; i < WIN_COUNT - 1; i++) ZORDER[i] = ZORDER[i + 1];
    ZORDER[WIN_COUNT - 1] = k;
    FOCUS = k;
}

static void close_window(int k) {
    WINS[k].open = 0;
    if (FOCUS == k) {
        for (int i = WIN_COUNT - 1; i >= 0; i--) {
            int j = ZORDER[i];
            if (WINS[j].open) { FOCUS = j; break; }
        }
    }
}

static void click_at(int mx, int my) {
    int k = window_at(mx, my);
    if (k >= 0) {
        Win w = WINS[k];
        /* close button (red square with x) at the top right of the title bar */
        if (mx >= w.x + w.w - 11 && mx < w.x + w.w - 3 && my >= w.y + 3 && my < w.y + 11) {
            close_window(k);
        } else {
            bring_to_front(k);
        }
        return;
    }
    for (int i = 0; i < 4; i++) {
        int ix = ICON_POS[i][0], iy = ICON_POS[i][1];
        if (mx >= ix && mx < ix + 24 && my >= iy && my < iy + 34) {
            if (!WINS[i].open) {
                WINS[i] = DEFAULT_WINS[i];
                WINS[i].open = 1;
                if (i == K_FILES) refresh_files("/data");
            }
            bring_to_front(i);
            return;
        }
    }
}

/* ---- screen / VideoOut ---- */

typedef struct {
    int handle;
    OrbisKernelEqueue equeue;
    int use_equeue;
    off_t dmem;
    void *mapped;
    size_t mapped_size;
    uint32_t *buffers[BUFFER_COUNT];
    uint32_t width;
    uint32_t height;
} screen_t;

/* last frame copied to the VideoOut buffers (for dirty rectangle tracking) */
static uint8_t SHOWN[W * H];

static size_t align_up(size_t value, size_t alignment) {
    size_t rem = value % alignment;
    return rem == 0 ? value : value + (alignment - rem);
}

static int init_screen(screen_t *s) {
    memset(s, 0, sizeof(*s));
    s->handle = -1;
    s->dmem = -1;

    s->handle = sceVideoOutOpen(ORBIS_VIDEO_USER_MAIN, BUS_MAIN, 0, 0);
    log_line("VideoOutOpen(0x%x) -> %d (0x%x)", (unsigned)ORBIS_VIDEO_USER_MAIN, s->handle, (unsigned)s->handle);
    if (s->handle < 0) {
        s->handle = sceVideoOutOpen(0, BUS_MAIN, 0, 0);
        log_line("VideoOutOpen(0) -> %d (0x%x)", s->handle, (unsigned)s->handle);
    }
    if (s->handle < 0) {
        char msg[128];
        snprintf(msg, sizeof(msg), "ps4os desktop: sceVideoOutOpen failed (0x%x)", (unsigned)s->handle);
        log_line("%s", msg);
        notify(msg);
        return -1;
    }

    OrbisVideoOutResolutionStatus res;
    memset(&res, 0, sizeof(res));
    int rr = sceVideoOutGetResolutionStatus(s->handle, &res);
    log_line("GetResolutionStatus -> 0x%x, %ux%u", (unsigned)rr, (unsigned)res.width, (unsigned)res.height);
    if (rr == 0 && res.width && res.height) {
        s->width = res.width;
        s->height = res.height;
    } else {
        s->width = 1920;
        s->height = 1080;
    }

    size_t buffer_size = (size_t)s->width * s->height * BYTES_PER_PIXEL;
    size_t stride = align_up(buffer_size, DMEM_ALIGNMENT);
    s->mapped_size = stride * BUFFER_COUNT;

    int r = sceKernelAllocateDirectMemory(0, (off_t)sceKernelGetDirectMemorySize(), s->mapped_size,
                                          DMEM_ALIGNMENT, WC_GARLIC, &s->dmem);
    log_line("AllocateDirectMemory(%u) -> 0x%x", (unsigned)s->mapped_size, (unsigned)r);
    if (r != 0) {
        char msg[128];
        snprintf(msg, sizeof(msg), "ps4os desktop: AllocateDirectMemory failed (0x%x)", (unsigned)r);
        notify(msg);
        return -1;
    }

    r = sceKernelMapDirectMemory(&s->mapped, s->mapped_size, PROT_CPU_RW_GPU_RW, 0, s->dmem, DMEM_ALIGNMENT);
    log_line("MapDirectMemory -> 0x%x (addr %p)", (unsigned)r, s->mapped);
    if (r != 0) {
        char msg[128];
        snprintf(msg, sizeof(msg), "ps4os desktop: MapDirectMemory failed (0x%x)", (unsigned)r);
        notify(msg);
        return -1;
    }

    for (unsigned i = 0; i < BUFFER_COUNT; i++) {
        s->buffers[i] = (uint32_t *)((uint8_t *)s->mapped + i * stride);
    }

    OrbisVideoOutBufferAttribute attr;
    memset(&attr, 0, sizeof(attr));
    sceVideoOutSetBufferAttribute(&attr, PIXEL_FORMAT_A8B8G8R8_SRGB, TILING_MODE_LINEAR,
                                  ASPECT_RATIO_NONE, s->width, s->height, s->width);

    void *addresses[BUFFER_COUNT] = {s->buffers[0], s->buffers[1]};
    r = sceVideoOutRegisterBuffers(s->handle, 0, addresses, BUFFER_COUNT, &attr);
    log_line("RegisterBuffers -> 0x%x", (unsigned)r);
    if (r < 0) {
        char msg[128];
        snprintf(msg, sizeof(msg), "ps4os desktop: RegisterBuffers failed (0x%x)", (unsigned)r);
        notify(msg);
        return -1;
    }

    r = sceKernelCreateEqueue(&s->equeue, "ps4os flips");
    log_line("CreateEqueue -> 0x%x (equeue=0x%llx)", (unsigned)r, (unsigned long long)s->equeue);
    if (r == 0) {
        r = sceVideoOutAddFlipEvent(s->equeue, s->handle, 0);
        log_line("AddFlipEvent -> 0x%x", (unsigned)r);
        s->use_equeue = (r == 0);
    }
    if (!s->use_equeue) {
        log_line("flip event queue unavailable; using usleep pacing");
    }
    sceVideoOutSetFlipRate(s->handle, FLIP_60HZ);
    return 0;
}

static void shutdown_screen(screen_t *s) {
    if (s->use_equeue && s->equeue) sceKernelDeleteEqueue(s->equeue);
    if (s->handle >= 0) sceVideoOutClose(s->handle);
    if (s->dmem >= 0 && s->mapped_size) sceKernelReleaseDirectMemory(s->dmem, s->mapped_size);
}

/* Copy rectangle [rx0,rx1) x [ry0,ry1) of the 320x200 back buffer into a
   VideoOut buffer, scaled and centered. */
static void blit_rect(screen_t *s, int index, int rx0, int ry0, int rx1, int ry1) {
    uint32_t *buf = s->buffers[index];
    uint32_t outw = s->width, outh = s->height;

    if (rx0 < 0) rx0 = 0;
    if (ry0 < 0) ry0 = 0;
    if (rx1 > W) rx1 = W;
    if (ry1 > H) ry1 = H;
    if (rx0 >= rx1 || ry0 >= ry1) return;

    int scale = (int)(outw / W);
    int sy = (int)(outh / H);
    if (sy < scale) scale = sy;
    if (scale < 1) scale = 1;
    int dstw = W * scale;
    int dsth = H * scale;
    int offx = ((int)outw - dstw) / 2;
    int offy = ((int)outh - dsth) / 2;
    if (offx < 0) offx = 0;
    if (offy < 0) offy = 0;

    for (int y = ry0; y < ry1; y++) {
        for (int x = rx0; x < rx1; x++) {
            uint32_t color = PALETTE_RGB[BACK[y * W + x]];
            for (int dy = 0; dy < scale; dy++) {
                uint32_t *row = buf + (offy + y * scale + dy) * outw + offx + x * scale;
                for (int dx = 0; dx < scale; dx++) row[dx] = color;
            }
        }
    }
}

/* ---- controller ---- */

static int open_pad(void) {
    OrbisUserServiceInitializeParams up;
    memset(&up, 0, sizeof(up));
    up.priority = ORBIS_KERNEL_PRIO_FIFO_LOWEST;
    sceUserServiceInitialize(&up);
    int32_t user = -1;
    int ur = sceUserServiceGetInitialUser(&user);
    log_line("initial user -> 0x%x (user=%d)", (unsigned)ur, user);
    int pr = scePadInit();
    log_line("PadInit -> 0x%x", (unsigned)pr);
    int pad = scePadOpen(user, 0, 0, 0);
    log_line("PadOpen -> %d (0x%x)", pad, (unsigned)pad);
    return pad;
}

static void move_pointer(int lx, int ly, uint32_t buttons) {
    const int dz = 32;
    int stepx = 0, stepy = 0;
    if (lx < 128 - dz) stepx = -(((128 - dz) - lx) / 24 + 1);
    else if (lx > 128 + dz) stepx = ((lx - (128 + dz)) / 24 + 1);
    if (ly < 128 - dz) stepy = -(((128 - dz) - ly) / 24 + 1);
    else if (ly > 128 + dz) stepy = ((ly - (128 + dz)) / 24 + 1);
    if (buttons & ORBIS_PAD_BUTTON_LEFT) stepx -= 2;
    if (buttons & ORBIS_PAD_BUTTON_RIGHT) stepx += 2;
    if (buttons & ORBIS_PAD_BUTTON_UP) stepy -= 2;
    if (buttons & ORBIS_PAD_BUTTON_DOWN) stepy += 2;
    MOUSE_X += stepx;
    MOUSE_Y += stepy;
    if (MOUSE_X < 0) MOUSE_X = 0;
    if (MOUSE_Y < 0) MOUSE_Y = 0;
    if (MOUSE_X > W - 12) MOUSE_X = W - 12;
    if (MOUSE_Y > H - 18) MOUSE_Y = H - 18;
}

int main(void) {
    log_open();
    log_line("ps4os desktop app: start");

    /* init desktop state */
    term_reset();
    for (int i = 0; i < WIN_COUNT; i++) { WINS[i] = DEFAULT_WINS[i]; }
    WINS[K_TERM].open = 1;
    ZORDER[0] = 3; ZORDER[1] = 2; ZORDER[2] = 1; ZORDER[3] = 0;
    FOCUS = K_TERM;

    /* seed terminal with a welcome line */
    const char *welcome = "ps4os desktop on PS4 VideoOut";
    for (const char *p = welcome; *p; p++) term_put(*p);
    term_put('\n');
    const char *prompt = "ps4os> ";
    for (const char *p = prompt; *p; p++) term_put(*p);

    g_start_time = time(NULL);
    refresh_clock();
    refresh_files("/data");
    log_line("clock %02d:%02d:%02d, files %d", g_hour, g_min, g_sec, FILE_COUNT);

    int pad = open_pad();

    screen_t s;
    if (init_screen(&s) != 0) {
        log_line("ps4os desktop app: init failed");
        shutdown_screen(&s);
        return 1;
    }

    memset(SHOWN, 0xFF, sizeof(SHOWN)); /* nothing shown yet */
    draw_scene();

    /* Show the desktop until the user closes the app (PS button).
       Returning from main is not needed: the system ends the app. */
    int frame = 0;
    uint32_t prev_buttons = 0;
    int pad_errors = 0;
    time_t last_sec = g_start_time;
    int frames_this_sec = 0;

    for (;;) {
        time_t now = time(NULL);
        if (now != last_sec) {
            int dt = (int)(now - last_sec);
            if (dt < 1) dt = 1;
            g_fps = frames_this_sec / dt;
            frames_this_sec = 0;
            last_sec = now;
            refresh_clock();
        }
        if (pad >= 0) {
            OrbisPadData pd;
            memset(&pd, 0, sizeof(pd));
            if (scePadReadState(pad, &pd) == 0) {
                move_pointer(pd.leftStick.x, pd.leftStick.y, pd.buttons);
                uint32_t newly = pd.buttons & ~prev_buttons;
                prev_buttons = pd.buttons;
                if (newly & ORBIS_PAD_BUTTON_CROSS) {
                    click_at(MOUSE_X + 5, MOUSE_Y + 8);
                }
                if (newly & ORBIS_PAD_BUTTON_CIRCLE) {
                    int k = window_at(MOUSE_X + 5, MOUSE_Y + 8);
                    if (k >= 0) close_window(k);
                }
            } else if (++pad_errors == 1) {
                log_line("scePadReadState failed (no controller?)");
            }
        }

        draw_scene();
        frames_this_sec++;

        /* find the bounding box of pixels that changed since the last frame */
        int dx0 = W, dy0 = H, dx1 = -1, dy1 = -1;
        for (int y = 0; y < H; y++) {
            const uint8_t *a = BACK + y * W;
            const uint8_t *b = SHOWN + y * W;
            for (int x = 0; x < W; x++) {
                if (a[x] != b[x]) {
                    if (x < dx0) dx0 = x;
                    if (x > dx1) dx1 = x;
                    if (y < dy0) dy0 = y;
                    if (y > dy1) dy1 = y;
                }
            }
        }

        if (dx1 >= dx0) {
            /* copy only the changed rectangle into both VideoOut buffers */
            blit_rect(&s, 0, dx0, dy0, dx1 + 1, dy1 + 1);
            blit_rect(&s, 1, dx0, dy0, dx1 + 1, dy1 + 1);
            for (int y = dy0; y <= dy1; y++) {
                memcpy(SHOWN + y * W + dx0, BACK + y * W + dx0, (size_t)(dx1 - dx0 + 1));
            }

            int index = frame & 1;
            __sync_synchronize();
            int r = sceVideoOutSubmitFlip(s.handle, index, FLIP_VSYNC, frame);
            if (frame < 3 || r != 0) {
                log_line("SubmitFlip(frame=%d, buf=%d, rect=%d,%d-%d,%d) -> 0x%x",
                         frame, index, dx0, dy0, dx1, dy1, (unsigned)r);
            }
            if (r != 0) {
                char msg[128];
                snprintf(msg, sizeof(msg), "ps4os desktop: SubmitFlip failed (0x%x)", (unsigned)frame);
                notify(msg);
                break;
            }
            frame++;
            if (frame == 1) {
                sceSystemServiceHideSplashScreen();
                log_line("HideSplashScreen");
            }
            if (s.use_equeue) {
                OrbisKernelEvent ev;
                int out = 0;
                OrbisKernelUseconds timeout_us = 250000; /* 0.25 s: never hang */
                if (sceKernelWaitEqueue(s.equeue, &ev, 1, &out, &timeout_us) != 0 || out == 0) {
                    log_line("WaitEqueue timed out/failed at frame %d; switching to usleep", frame);
                    s.use_equeue = 0;
                    sceKernelUsleep(16667);
                }
            } else {
                sceKernelUsleep(16667);
            }
        } else {
            /* nothing changed: no flip needed, just poll input again */
            sceKernelUsleep(8000);
        }
    }

    shutdown_screen(&s);
    log_line("ps4os desktop app: loop stopped");
    if (g_log) fclose(g_log);
    for (;;) sceKernelUsleep(500000);
    return 0;
}
