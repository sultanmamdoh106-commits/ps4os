/* ps4os - desktop test payload (step 3: port the ps4os desktop to VideoOut). */

#include <dlfcn.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/types.h>

#include "font.h"

#define LOG(...) do { fprintf(stderr, __VA_ARGS__); fprintf(stderr, "\n"); fflush(stderr); } while (0)

/* ---- kernel / VideoOut types ---- */

typedef struct {
    char useless1[45];
    char message[3075];
} notify_request_t;

typedef struct {
    uintptr_t ident;
    int16_t filter;
    uint16_t flags;
    uint32_t fflags;
    int64_t data;
    uint64_t udata;
} kernel_event_t;

typedef struct {
    int32_t format;
    int32_t tmode;
    int32_t aspect;
    uint32_t width;
    uint32_t height;
    uint32_t pixelPitch;
    uint64_t reserved[2];
} video_out_attr_t;

typedef struct {
    uint32_t width;
    uint32_t height;
    uint32_t paneWidth;
    uint32_t paneHeight;
    int64_t refreshRate;
    float screenSize;
    uint16_t flags;
    uint16_t reserved0;
    uint32_t reserved1[3];
} video_out_res_t;

/* ---- libkernel ---- */

int sceKernelSendNotificationRequest(int, notify_request_t *, size_t, int);
off_t sceKernelGetDirectMemorySize(void);
int sceKernelAllocateDirectMemory(off_t, off_t, size_t, size_t, int, off_t *);
int sceKernelMapDirectMemory(void **, size_t, int, int, off_t, size_t);
int sceKernelReleaseDirectMemory(off_t, size_t);
typedef uint64_t SceKernelEqueue;
int sceKernelCreateEqueue(SceKernelEqueue *, const char *);
int sceKernelDeleteEqueue(SceKernelEqueue);
int sceKernelWaitEqueue(SceKernelEqueue, kernel_event_t *, int, int *, uint32_t *);

/* ---- libSceVideoOut (resolved at runtime) ---- */

static int32_t (*pVideoOutOpen)(int32_t, int32_t, int32_t, const void *);
static int32_t (*pVideoOutClose)(int32_t);
static int32_t (*pVideoOutRegisterBuffers)(int32_t, int32_t, void *const *, int32_t, const video_out_attr_t *);
static int32_t (*pVideoOutSubmitFlip)(int32_t, int32_t, uint32_t, int64_t);
static void (*pVideoOutSetBufferAttribute)(video_out_attr_t *, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t);
static int32_t (*pVideoOutSetFlipRate)(int32_t, int32_t);
static int32_t (*pVideoOutAddFlipEvent)(SceKernelEqueue, int32_t, void *);
static int32_t (*pVideoOutGetResolutionStatus)(int32_t, video_out_res_t *);

/* ---- libSceUserService (optional, used to obtain a valid userId) ---- */
static int32_t (*pUserServiceGetInitialUser)(int32_t *);

#define BUS_MAIN 0
#define PIXEL_FORMAT_A8B8G8R8_SRGB 0x80002200u
#define TILING_MODE_LINEAR 1u
#define ASPECT_RATIO_NONE 0u
#define FLIP_60HZ 0
#define FLIP_VSYNC 1

#define BUFFER_COUNT 2
#define BYTES_PER_PIXEL 4
#define DMEM_ALIGNMENT (64 * 1024)
#define WC_GARLIC 3
#define PROT_CPU_READ 0x01
#define PROT_CPU_RW 0x02
#define PROT_GPU_READ 0x10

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

/* ---- drawing ---- */

#define PANEL_H 14

static void draw_panel(void) {
    fill_rect(0, 0, W, PANEL_H, PANEL);
    fill_rect(0, PANEL_H - 1, W, 1, PANEL_HI);
    text(4, 3, "ps4os", WHITE);
    text(38, 3, "desktop", LGRAY);
    /* clock */
    char clock[6] = "00:00";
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
    text(w.x + 5, w.y + 17, "/", ACCENT);
}

static void draw_tasks_win(Win w) {
    fill_rect(w.x + 1, w.y + 14, w.w - 2, w.h - 15, WIN);
    text(w.x + 5, w.y + 17, "ID NAME      STATE", ACCENT);
}

static void draw_about_win(Win w) {
    fill_rect(w.x + 1, w.y + 14, w.w - 2, w.h - 15, WIN);
    int x = w.x + 5, y = w.y + 17;
    text(x, y, "ps4os 0.1.0", ACCENT); y += 10;
    text(x, y, "Rust no_std kernel", INK); y += 9;
    text(x, y, "ported to PS4 VideoOut", INK);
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
    draw_cursor(W/2, H/2);
}

/* ---- notification helper ---- */

static void notify(const char *message) {
    notify_request_t req;
    memset(&req, 0, sizeof(req));
    strncpy(req.message, message, sizeof(req.message) - 1);
    sceKernelSendNotificationRequest(0, &req, sizeof(req), 0);
}

/* ---- video out setup (same as screen_test) ---- */

static void resolve_userservice(void) {
    static const char *paths[] = {
        "/system/common/lib/libSceUserService.sprx",
        "/system/priv/lib/libSceUserService.sprx",
    };
    void *lib = 0;
    for (unsigned i = 0; i < sizeof(paths) / sizeof(paths[0]) && !lib; i++)
        lib = dlopen(paths[i], RTLD_LAZY);
    if (!lib) return;
    pUserServiceGetInitialUser = dlsym(lib, "sceUserServiceGetInitialUser");
}

static int resolve_videoout(void) {
    static const char *paths[] = {
        "/system/common/lib/libSceVideoOut.sprx",
        "/system/priv/lib/libSceVideoOut.sprx",
    };
    void *lib = 0;
    for (unsigned i = 0; i < sizeof(paths)/sizeof(paths[0]) && !lib; i++)
        lib = dlopen(paths[i], RTLD_LAZY);
    if (!lib) { notify("ps4os desktop: cannot open libSceVideoOut.sprx"); return -1; }
#define LOAD(name) do { p##name = dlsym(lib, "sce" #name); if (!p##name) { notify("ps4os desktop: missing symbol sce" #name); return -1; } } while(0)
    LOAD(VideoOutOpen);
    LOAD(VideoOutClose);
    LOAD(VideoOutRegisterBuffers);
    LOAD(VideoOutSubmitFlip);
    LOAD(VideoOutSetBufferAttribute);
    LOAD(VideoOutSetFlipRate);
    LOAD(VideoOutAddFlipEvent);
    LOAD(VideoOutGetResolutionStatus);
#undef LOAD
    return 0;
}

static size_t align_up(size_t value, size_t alignment) {
    size_t rem = value % alignment;
    return rem == 0 ? value : value + (alignment - rem);
}

typedef struct {
    int handle;
    SceKernelEqueue equeue;
    off_t dmem;
    void *mapped;
    size_t mapped_size;
    uint32_t *buffers[BUFFER_COUNT];
    uint32_t width, height;
} screen_t;

static int init_screen(screen_t *s) {
    memset(s, 0, sizeof(*s));
    s->handle = -1; s->equeue = 0; s->dmem = -1;
    s->handle = pVideoOutOpen(0xFF, BUS_MAIN, 0, 0);
    LOG("ps4os desktop: VideoOutOpen(0xff) -> 0x%x", (unsigned)s->handle);
    if (s->handle < 0) {
        s->handle = pVideoOutOpen(0, BUS_MAIN, 0, 0);
        LOG("ps4os desktop: VideoOutOpen(0) -> 0x%x", (unsigned)s->handle);
    }
    if (s->handle < 0) {
        resolve_userservice();
        if (pUserServiceGetInitialUser) {
            int32_t uid = 0;
            int ur = pUserServiceGetInitialUser(&uid);
            LOG("ps4os desktop: initial user -> 0x%x (uid=0x%x)", (unsigned)ur, (unsigned)uid);
            if (ur == 0) {
                s->handle = pVideoOutOpen(uid, BUS_MAIN, 0, 0);
                LOG("ps4os desktop: VideoOutOpen(0x%x) -> 0x%x", (unsigned)uid, (unsigned)s->handle);
            }
        }
    }
    if (s->handle < 0) {
        char msg[128]; snprintf(msg, sizeof(msg), "ps4os desktop: sceVideoOutOpen failed (0x%x)", (unsigned)s->handle);
        LOG("ps4os desktop: %s", msg);
        notify(msg); return -1;
    }
    video_out_res_t res; memset(&res, 0, sizeof(res));
    if (pVideoOutGetResolutionStatus(s->handle, &res) == 0 && res.width && res.height) {
        s->width = res.width; s->height = res.height;
    } else { s->width = 1920; s->height = 1080; }
    LOG("ps4os desktop: resolution %ux%u", s->width, s->height);

    size_t buffer_size = (size_t)s->width * s->height * BYTES_PER_PIXEL;
    size_t stride = align_up(buffer_size, DMEM_ALIGNMENT);
    s->mapped_size = stride * BUFFER_COUNT;

    int r = sceKernelAllocateDirectMemory(0, sceKernelGetDirectMemorySize(), s->mapped_size,
                                          DMEM_ALIGNMENT, WC_GARLIC, &s->dmem);
    LOG("ps4os desktop: AllocateDirectMemory -> 0x%x", (unsigned)r);
    if (r != 0) { char msg[128]; snprintf(msg, sizeof(msg), "ps4os desktop: AllocateDirectMemory failed (0x%x)", (unsigned)r); notify(msg); return -1; }

    int prot = PROT_CPU_READ | PROT_CPU_RW | PROT_GPU_READ;
    r = sceKernelMapDirectMemory(&s->mapped, s->mapped_size, prot, 0, s->dmem, DMEM_ALIGNMENT);
    LOG("ps4os desktop: MapDirectMemory -> 0x%x", (unsigned)r);
    if (r != 0) { char msg[128]; snprintf(msg, sizeof(msg), "ps4os desktop: MapDirectMemory failed (0x%x)", (unsigned)r); notify(msg); return -1; }

    for (unsigned i = 0; i < BUFFER_COUNT; i++)
        s->buffers[i] = (uint32_t *)((uint8_t *)s->mapped + i * stride);

    video_out_attr_t attr; memset(&attr, 0, sizeof(attr));
    pVideoOutSetBufferAttribute(&attr, PIXEL_FORMAT_A8B8G8R8_SRGB, TILING_MODE_LINEAR,
                                ASPECT_RATIO_NONE, s->width, s->height, s->width);

    void *addresses[BUFFER_COUNT] = {s->buffers[0], s->buffers[1]};
    r = pVideoOutRegisterBuffers(s->handle, 0, addresses, BUFFER_COUNT, &attr);
    LOG("ps4os desktop: RegisterBuffers -> 0x%x", (unsigned)r);
    if (r < 0) { char msg[128]; snprintf(msg, sizeof(msg), "ps4os desktop: RegisterBuffers failed (0x%x)", (unsigned)r); notify(msg); return -1; }

    r = sceKernelCreateEqueue(&s->equeue, "ps4os flips");
    LOG("ps4os desktop: CreateEqueue -> 0x%x (equeue=0x%llx)", (unsigned)r, (unsigned long long)s->equeue);
    if (r == 0) r = pVideoOutAddFlipEvent(s->equeue, s->handle, 0);
    LOG("ps4os desktop: AddFlipEvent -> 0x%x", (unsigned)r);
    if (r != 0) s->equeue = 0;
    pVideoOutSetFlipRate(s->handle, FLIP_60HZ);
    return 0;
}

static void shutdown_screen(screen_t *s) {
    if (s->equeue) sceKernelDeleteEqueue(s->equeue);
    if (s->handle >= 0) pVideoOutClose(s->handle);
    if (s->dmem >= 0 && s->mapped_size) sceKernelReleaseDirectMemory(s->dmem, s->mapped_size);
}

/* Present: blit 320x200 backbuffer scaled 5x, centered, into 1920x1080 buffer. */
static void present(screen_t *s, int index) {
    uint32_t *buf = s->buffers[index];
    uint32_t outw = s->width, outh = s->height;
    /* fill background with BG color */
    uint32_t bg = PALETTE_RGB[BG];
    for (size_t i = 0; i < (size_t)outw * outh; i++) buf[i] = bg;

    int scale = 5;
    int srcw = W, srch = H;
    int dstw = srcw * scale; /* 1600 */
    int dsth = srch * scale; /* 1000 */
    int offx = ((int)outw - dstw) / 2;
    int offy = ((int)outh - dsth) / 2;
    if (offx < 0) offx = 0;
    if (offy < 0) offy = 0;

    for (int sy = 0; sy < srch; sy++) {
        for (int sx = 0; sx < srcw; sx++) {
            uint32_t color = PALETTE_RGB[BACK[sy * srcw + sx]];
            for (int dy = 0; dy < scale; dy++) {
                uint32_t *row = buf + (offy + sy * scale + dy) * outw + offx + sx * scale;
                for (int dx = 0; dx < scale; dx++) row[dx] = color;
            }
        }
    }
}

int main(void) {
    setvbuf(stderr, NULL, _IONBF, 0);
    setvbuf(stdout, NULL, _IONBF, 0);
    LOG("ps4os desktop: start");
    /* init desktop state */
    term_reset();
    for (int i = 0; i < WIN_COUNT; i++) { WINS[i] = DEFAULT_WINS[i]; }
    WINS[K_TERM].open = 1;
    ZORDER[0]=3; ZORDER[1]=2; ZORDER[2]=1; ZORDER[3]=0;
    FOCUS = K_TERM;

    /* seed terminal with a welcome line */
    const char *welcome = "ps4os desktop on PS4 VideoOut";
    for (const char *p = welcome; *p; p++) term_put(*p);
    term_put('\n');
    const char *prompt = "ps4os> ";
    for (const char *p = prompt; *p; p++) term_put(*p);

    if (resolve_videoout() != 0) return 1;

    screen_t s;
    if (init_screen(&s) != 0) { LOG("ps4os desktop: init failed"); shutdown_screen(&s); return 1; }

    draw_scene();

    const int total_frames = 600;
    for (int frame = 0; frame < total_frames; frame++) {
        int index = frame % BUFFER_COUNT;
        present(&s, index);
        int r = pVideoOutSubmitFlip(s.handle, index, FLIP_VSYNC, frame);
        if (frame < 3 || frame == total_frames - 1) {
            LOG("ps4os desktop: SubmitFlip(frame=%d) -> 0x%x", frame, (unsigned)r);
        }
        if (r != 0) {
            char msg[128]; snprintf(msg, sizeof(msg), "ps4os desktop: SubmitFlip failed (0x%x)", (unsigned)r);
            notify(msg); break;
        }
        if (s.equeue) {
            kernel_event_t ev; int out = 0;
            if (sceKernelWaitEqueue(s.equeue, &ev, 1, &out, 0) != 0) s.equeue = -1;
        } else {
            for (volatile uint32_t spin = 0; spin < 0x2000000u; spin++) { }
        }
    }

    shutdown_screen(&s);
    notify("ps4os desktop test OK\nRendered ps4os desktop via VideoOut.");
    LOG("ps4os desktop: done");
    return 0;
}
