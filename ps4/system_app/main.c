/*
 * ps4os - system application (foreground fake PKG) for PS4.
 *
 * This is the whole ps4os system as one app:
 *   - boot screen with logo, boot log and progress bar
 *   - desktop: top panel (clock, FPS), icons, status bar
 *   - window manager: open / focus / close windows
 *   - Terminal: interactive shell on an in-RAM filesystem, typed with an
 *     on-screen keyboard (DualShock 4)
 *   - Files: browse the filesystem, open directories and files
 *   - Tasks: live task list (desktop, terminal, files, workers)
 *   - Settings: cursor speed, clock UTC offset, FPS display
 *   - About
 *
 * It stays on the TV until the user closes it (PS button -> Close
 * Application). It never exits by itself.
 *
 * Only proven calls are used: VideoOut, Pad, UserService, SystemService,
 * kernel sleep, stdio for the log file and sceRtcGetCurrentTick for time.
 * libc time()/opendir()/readdir() are not used (the previous build crashed).
 */

#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <orbis/Pad.h>
#include <orbis/Rtc.h>
#include <orbis/SystemService.h>
#include <orbis/UserService.h>
#include <orbis/VideoOut.h>
#include <orbis/_types/kernel.h>
#include <orbis/_types/pad.h>
#include <orbis/_types/rtc.h>
#include <orbis/_types/user.h>
#include <orbis/_types/video.h>
#include <orbis/libkernel.h>

#include "font.h"

#define LOGFILE "/data/ps4os.log"
static FILE *g_log;

static void log_open(void) { g_log = fopen(LOGFILE, "w"); }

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

/* ---- VideoOut constants ---- */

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

static void clearbuf(uint8_t color) { memset(BACK, color, sizeof(BACK)); }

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
            if ((bits >> row) & 1) pixel(x + col, y + row, color);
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

static void text_centered(int cx, int y, const char *s, uint8_t color) {
    text(cx - text_width(s) / 2, y, s, color);
}

static void text_scaled(int x, int y, const char *s, uint8_t color, int scale) {
    int cx = x;
    for (const char *p = s; *p; p++) {
        unsigned char ch = (unsigned char)*p;
        int idx = (ch >= 32 && ch <= 126) ? ch - 32 : '?' - 32;
        for (int col = 0; col < 5; col++) {
            uint8_t bits = PS4OS_FONT[idx][col];
            for (int row = 0; row < 7; row++) {
                if ((bits >> row) & 1) fill_rect(cx + col * scale, y + row * scale, scale, scale, color);
            }
        }
        cx += 6 * scale;
    }
}

/* ---- live data: clock (sceRtcGetCurrentTick), fps, uptime ---- */

static uint64_t g_tick_start = 0;
static uint64_t g_tick_prev = 0;
static int g_tick_ok = 0;
static int g_hour = 0, g_min = 0, g_sec = 0;
static int g_year = 0, g_mon = 0, g_day = 0;
static int g_fps = 0;
static int g_frames_sec = 0;
static int g_frame_id = 0;

static int g_cursor_speed = 1; /* 0 slow, 1 normal, 2 fast */
static int g_tz = 3;           /* clock offset from UTC, hours */
static int g_show_fps = 1;

static uint64_t rtc_now_ticks(void) {
    OrbisRtcTick t;
    t.Ticks = 0;
    sceRtcGetCurrentTick(&t);
    return t.Ticks;
}

/* PS4 RTC tick = 1 microsecond, epoch 0001-01-01. Convert to local time. */
static void clock_update(void) {
    if (!g_tick_ok) return;
    uint64_t now = rtc_now_ticks();
    if (now < g_tick_start) return;
    uint64_t secs = g_tick_start / 1000000ULL + (now - g_tick_start) / 1000000ULL;
    secs += (int64_t)g_tz * 3600;
    uint64_t days = secs / 86400ULL;
    uint64_t rem = secs % 86400ULL;
    g_sec = (int)(rem % 60);
    g_min = (int)((rem / 60) % 60);
    g_hour = (int)(rem / 3600);

    /* civil date from days since 0001-01-01 (proleptic Gregorian) */
    int64_t z = (int64_t)days - 719162 + 719468;
    int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    unsigned doe = (unsigned)(z - era * 146097);
    unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    int64_t y = (int64_t)yoe + era * 400;
    unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    unsigned mp = (5 * doy + 2) / 153;
    unsigned d = doy - (153 * mp + 2) / 5 + 1;
    unsigned m = mp + (mp < 10 ? 3 : -9);
    y += (m <= 2);
    g_year = (int)y;
    g_mon = (int)m;
    g_day = (int)d;
}

static unsigned long long rtc_uptime(void) {
    if (!g_tick_ok) return 0;
    uint64_t now = rtc_now_ticks();
    if (now < g_tick_start) return 0;
    return (now - g_tick_start) / 1000000ULL;
}

/* ---- RamFS: in-memory filesystem (32 nodes, 24-char names, 2 KiB files) ---- */

#define RFS_NODES 32
#define RFS_NAME 24
#define RFS_DATA 2048

typedef struct {
    int used;
    int is_dir;
    int parent;
    int len;
    char name[RFS_NAME];
} RfsNode;

static RfsNode RFS[RFS_NODES];
static char RFS_BUF[RFS_NODES][RFS_DATA];
static int RFS_USED = 0;

static void rfs_init(void) {
    memset(RFS, 0, sizeof(RFS));
    memset(RFS_BUF, 0, sizeof(RFS_BUF));
    RFS_USED = 1;
    RFS[0].used = 1;
    RFS[0].is_dir = 1;
    RFS[0].parent = 0;
    strcpy(RFS[0].name, "/");
}

static int rfs_is_dir(int idx) { return idx >= 0 && idx < RFS_NODES && RFS[idx].used && RFS[idx].is_dir; }
static const char *rfs_name(int idx) { return RFS[idx].name; }
static int rfs_parent(int idx) { return RFS[idx].parent; }

static int rfs_find_child(int parent, const char *name) {
    for (int i = 1; i < RFS_NODES; i++) {
        if (RFS[i].used && RFS[i].parent == parent && strcmp(RFS[i].name, name) == 0) return i;
    }
    return -1;
}

static int rfs_nth_child(int parent, int n) {
    int count = 0;
    for (int i = 1; i < RFS_NODES; i++) {
        if (RFS[i].used && RFS[i].parent == parent) {
            if (count == n) return i;
            count++;
        }
    }
    return -1;
}

static int rfs_create(int parent, const char *name, int is_dir, const char **err) {
    *err = NULL;
    if (!name || !name[0]) { *err = "empty name"; return -1; }
    if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0) { *err = "invalid name"; return -1; }
    if (strlen(name) >= RFS_NAME) { *err = "name too long"; return -1; }
    if (strchr(name, '/')) { *err = "name contains '/'"; return -1; }
    if (!rfs_is_dir(parent)) { *err = "not a directory"; return -1; }
    if (rfs_find_child(parent, name) >= 0) { *err = "already exists"; return -1; }
    for (int i = 1; i < RFS_NODES; i++) {
        if (!RFS[i].used) {
            RFS[i].used = 1;
            RFS[i].is_dir = is_dir;
            RFS[i].parent = parent;
            RFS[i].len = 0;
            memset(RFS_BUF[i], 0, RFS_DATA);
            strncpy(RFS[i].name, name, RFS_NAME - 1);
            RFS[i].name[RFS_NAME - 1] = 0;
            RFS_USED++;
            return i;
        }
    }
    *err = "filesystem full";
    return -1;
}

static int rfs_remove(int parent, const char *name, const char **err) {
    *err = NULL;
    if (!name || !name[0]) { *err = "empty name"; return -1; }
    int node = rfs_find_child(parent, name);
    if (node < 0) { *err = "no such file or directory"; return -1; }
    if (RFS[node].is_dir) {
        for (int i = 1; i < RFS_NODES; i++) {
            if (RFS[i].used && RFS[i].parent == node) { *err = "directory not empty"; return -1; }
        }
    }
    RFS[node].used = 0;
    RFS_USED--;
    return node;
}

/* Resolve path from cwd. Returns node index or -1. */
static int rfs_resolve(int cwd, const char *path) {
    int cur = (path[0] == '/') ? 0 : cwd;
    char part[RFS_NAME];
    const char *p = path;
    while (*p) {
        while (*p == '/') p++;
        if (!*p) break;
        int n = 0;
        while (*p && *p != '/' && n < RFS_NAME - 1) part[n++] = *p++;
        part[n] = 0;
        if (part[0] == '.' && part[1] == 0) continue;
        if (part[0] == '.' && part[1] == '.' && part[2] == 0) { cur = RFS[cur].parent; continue; }
        cur = rfs_find_child(cur, part);
        if (cur < 0) return -1;
    }
    return cur;
}

/* Split path into parent dir and final name. 0 ok, -1 bad. */
static int rfs_resolve_parent(int cwd, const char *path, int *parent, char *base, int base_size) {
    char tmp[64];
    size_t len = strlen(path);
    while (len > 0 && path[len - 1] == '/') len--;
    if (len == 0 || len >= sizeof(tmp)) return -1;
    memcpy(tmp, path, len);
    tmp[len] = 0;
    char *slash = strrchr(tmp, '/');
    if (!slash) {
        *parent = cwd;
        if ((int)strlen(tmp) >= base_size) return -1;
        strcpy(base, tmp);
        return 0;
    }
    if (slash == tmp) {
        *parent = 0;
    } else {
        *slash = 0;
        *parent = rfs_resolve(cwd, tmp);
        if (*parent < 0) return -1;
        slash++;
    }
    if ((int)strlen(slash) >= base_size) return -1;
    strcpy(base, slash);
    return 0;
}

static void rfs_path(int node, char *buf, int size) {
    if (node <= 0 || size < 2) { strcpy(buf, "/"); return; }
    char tmp[128];
    int pos = sizeof(tmp) - 1;
    tmp[pos] = 0;
    int cur = node;
    while (cur > 0) {
        const char *n = RFS[cur].name;
        int nl = (int)strlen(n);
        if (nl + 1 > pos) break;
        pos -= nl;
        memcpy(tmp + pos, n, nl);
        pos--;
        tmp[pos] = '/';
        cur = RFS[cur].parent;
    }
    const char *res = tmp + pos;
    if ((int)strlen(res) >= size) {
        int rl = size - 1;
        memcpy(buf, res + strlen(res) - rl, rl);
        buf[rl] = 0;
    } else {
        strcpy(buf, res);
    }
}

static void rfs_seed(void) {
    const char *err;
    rfs_init();
    int home = rfs_create(0, "home", 1, &err);
    int etc = rfs_create(0, "etc", 1, &err);
    rfs_create(0, "tmp", 1, &err);
    int readme = rfs_create(home, "readme.txt", 0, &err);
    int ver = rfs_create(etc, "version", 0, &err);
    if (readme >= 0) {
        const char *t = "Welcome to ps4os.\nThis filesystem lives in RAM.\nTry: write notes.txt hello\n";
        int l = (int)strlen(t);
        if (l > RFS_DATA) l = RFS_DATA;
        memcpy(RFS_BUF[readme], t, l);
        RFS[readme].len = l;
    }
    if (ver >= 0) {
        const char *t = "ps4os 0.2.0\n";
        int l = (int)strlen(t);
        memcpy(RFS_BUF[ver], t, l);
        RFS[ver].len = l;
    }
}

/* ---- tasks ---- */

#define MAX_TASKS 8
#define T_UNUSED 0
#define T_READY 1
#define T_RUNNING 2
#define T_DEAD 3

typedef struct {
    int used;
    int state;
    unsigned long long ticks;
    char name[14];
} Task;

static Task TASKS[MAX_TASKS];
static unsigned long long g_switches = 0;

static void tasks_init(void) {
    static const char *names[3] = {"desktop", "terminal", "files"};
    memset(TASKS, 0, sizeof(TASKS));
    for (int i = 0; i < 3; i++) {
        TASKS[i].used = 1;
        TASKS[i].state = (i == 0) ? T_RUNNING : T_READY;
        TASKS[i].ticks = 0;
        strcpy(TASKS[i].name, names[i]);
    }
}

static int task_spawn(const char *name) {
    for (int i = 3; i < MAX_TASKS; i++) {
        if (!TASKS[i].used) {
            TASKS[i].used = 1;
            TASKS[i].state = T_READY;
            TASKS[i].ticks = 0;
            strncpy(TASKS[i].name, name, sizeof(TASKS[i].name) - 1);
            TASKS[i].name[sizeof(TASKS[i].name) - 1] = 0;
            return i;
        }
    }
    return -1;
}

static int task_kill(int id) {
    if (id < 3 || id >= MAX_TASKS || !TASKS[id].used) return 0;
    TASKS[id].used = 0;
    return 1;
}

static void tasks_tick(void) {
    for (int i = 0; i < MAX_TASKS; i++) {
        if (TASKS[i].used && TASKS[i].state != T_DEAD) TASKS[i].ticks += (unsigned)(i + 1);
    }
}

static const char *task_state_name(int st) {
    switch (st) {
        case T_READY: return "ready";
        case T_RUNNING: return "running";
        case T_DEAD: return "dead";
        default: return "unused";
    }
}

/* ---- terminal ---- */

#define TERM_COLS 41
#define TERM_LINES 96
static char TERM[TERM_LINES][TERM_COLS];
static int TERM_ROW = 0, TERM_COL = 0;
static char TERM_LINE[TERM_COLS + 1];
static int TERM_LINE_LEN = 0;
static int TERM_CWD = 0;
static int TERM_INPUT_MAX = 32;

static void term_reset(void) {
    for (int r = 0; r < TERM_LINES; r++)
        for (int c = 0; c < TERM_COLS; c++) TERM[r][c] = ' ';
    TERM_ROW = 0;
    TERM_COL = 0;
}

static void term_scroll(void) {
    for (int r = 1; r < TERM_LINES; r++) memcpy(TERM[r - 1], TERM[r], TERM_COLS);
    for (int c = 0; c < TERM_COLS; c++) TERM[TERM_LINES - 1][c] = ' ';
    TERM_ROW = TERM_LINES - 1;
}

static void term_put(char b) {
    switch (b) {
        case '\n':
            TERM_COL = 0;
            TERM_ROW++;
            if (TERM_ROW >= TERM_LINES) term_scroll();
            break;
        case '\r':
            TERM_COL = 0;
            break;
        case 0x08:
            if (TERM_COL > 0) {
                TERM_COL--;
                TERM[TERM_ROW][TERM_COL] = ' ';
            }
            break;
        default:
            if (b >= 0x20 && b < 0x7f) {
                TERM[TERM_ROW][TERM_COL] = b;
                TERM_COL++;
                if (TERM_COL >= TERM_COLS) {
                    TERM_COL = 0;
                    TERM_ROW++;
                    if (TERM_ROW >= TERM_LINES) term_scroll();
                }
            }
    }
}

static void term_puts(const char *s) {
    while (*s) term_put(*s++);
}

static void term_printf(const char *fmt, ...) {
    char buf[256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    term_puts(buf);
}

static void term_prompt(void) {
    term_puts("ps4os> ");
}

static void term_input_char(char c) {
    if (TERM_LINE_LEN >= TERM_INPUT_MAX) return;
    TERM_LINE[TERM_LINE_LEN++] = c;
    term_put(c);
}

static void term_input_bsp(void) {
    if (TERM_LINE_LEN <= 0) return;
    TERM_LINE_LEN--;
    term_put(0x08);
}

static void term_input_clear(void) {
    while (TERM_LINE_LEN > 0) term_input_bsp();
}

/* forward */
static void exec_line(const char *line);

static void term_input_enter(void) {
    TERM_LINE[TERM_LINE_LEN] = 0;
    term_put('\n');
    exec_line(TERM_LINE);
    TERM_LINE_LEN = 0;
    term_prompt();
}

/* ---- shell commands ---- */

static void cmd_help(void) {
    term_puts("ps4os shell commands\n");
    term_puts("help clear echo date uptime\n");
    term_puts("info uname mem ticks version\n");
    term_puts("tasks spawn <name> kill <id>\n");
    term_puts("ls [path] cd <dir> pwd\n");
    term_puts("mkdir <dir> touch <file>\n");
    term_puts("write <file> <text> cat <file>\n");
    term_puts("rm <name>\n");
}

static void cmd_echo(const char *rest) {
    term_puts(rest);
    term_put('\n');
}

static void cmd_date(void) {
    if (!g_tick_ok) {
        term_puts("rtc unavailable\n");
        return;
    }
    clock_update();
    term_printf("%04d-%02d-%02d %02d:%02d:%02d UTC%+d\n",
                g_year, g_mon, g_day, g_hour, g_min, g_sec, g_tz);
}

static void cmd_uptime(void) {
    if (!g_tick_ok) {
        term_puts("rtc unavailable\n");
        return;
    }
    unsigned long long up = rtc_uptime();
    term_printf("up %02llu:%02llu:%02llu\n",
                up / 3600, (up / 60) % 60, up % 60);
}

static int g_vw = 1920, g_vh = 1080;

static void cmd_info(void) {
    term_puts("ps4os 0.2.0 - PS4 system\n");
    term_puts("cpu: x86_64 (PS4 Slim)\n");
    term_printf("video: %dx%d RGBA, 2 buffers\n", g_vw, g_vh);
    term_printf("ramfs: %d/%d nodes\n", RFS_USED, RFS_NODES);
    term_puts("input: DualShock 4 (scePad)\n");
    {
        int used = 0;
        for (int i = 0; i < MAX_TASKS; i++) if (TASKS[i].used) used++;
        term_printf("tasks: %d/%d used\n", used, MAX_TASKS);
    }
}

static void cmd_mem(void) {
    unsigned long long vb = 2ULL * (unsigned long long)g_vw * (unsigned long long)g_vh * 4ULL;
    term_puts("memory\n");
    term_printf("ramfs nodes: %d/%d, data 64 KiB\n", RFS_USED, RFS_NODES);
    term_printf("videoout: %llu MiB direct\n", vb / (1024ULL * 1024ULL));
    term_puts("frame buffer: 320x200 8bpp\n");
}

static void cmd_version(void) {
    term_puts("ps4os 0.2.0 (build 2026-12)\n");
}

static void cmd_tasks(void) {
    term_puts("ID STATE   TICKS    NAME\n");
    for (int i = 0; i < MAX_TASKS; i++) {
        if (!TASKS[i].used) continue;
        term_printf("%d  %-7s %-8llu %s\n", i, task_state_name(TASKS[i].state),
                    TASKS[i].ticks, TASKS[i].name);
    }
    term_printf("switches: %llu\n", g_switches);
}

static void cmd_ls(const char *rest) {
    int target = TERM_CWD;
    if (rest && rest[0]) {
        target = rfs_resolve(TERM_CWD, rest);
        if (target < 0) {
            term_printf("ls: %s: no such directory\n", rest);
            return;
        }
    }
    if (!rfs_is_dir(target)) {
        term_printf("%s\n", rfs_name(target));
        return;
    }
    int count = 0;
    for (int i = 0; ; i++) {
        int child = rfs_nth_child(target, i);
        if (child < 0) break;
        term_printf("%s%s\n", rfs_name(child), rfs_is_dir(child) ? "/" : "");
        count++;
    }
    if (count == 0) term_puts("(empty)\n");
}

static void cmd_cd(const char *rest) {
    if (!rest || !rest[0]) {
        TERM_CWD = 0;
        return;
    }
    int n = rfs_resolve(TERM_CWD, rest);
    if (n < 0) {
        term_printf("cd: %s: no such directory\n", rest);
    } else if (!rfs_is_dir(n)) {
        term_printf("cd: %s: not a directory\n", rest);
    } else {
        TERM_CWD = n;
    }
}

static void cmd_pwd(void) {
    char buf[96];
    rfs_path(TERM_CWD, buf, sizeof(buf));
    term_printf("%s\n", buf);
}

static void cmd_mkdir(const char *rest) {
    if (!rest || !rest[0]) {
        term_puts("usage: mkdir <name>\n");
        return;
    }
    int parent;
    char base[RFS_NAME];
    if (rfs_resolve_parent(TERM_CWD, rest, &parent, base, sizeof(base)) != 0) {
        term_printf("mkdir: %s: invalid path\n", rest);
        return;
    }
    const char *err;
    if (rfs_create(parent, base, 1, &err) < 0) term_printf("mkdir: %s: %s\n", rest, err);
}

static void cmd_touch(const char *rest) {
    if (!rest || !rest[0]) {
        term_puts("usage: touch <file>\n");
        return;
    }
    int parent;
    char base[RFS_NAME];
    if (rfs_resolve_parent(TERM_CWD, rest, &parent, base, sizeof(base)) != 0) {
        term_printf("touch: %s: invalid path\n", rest);
        return;
    }
    int n = rfs_find_child(parent, base);
    if (n >= 0) {
        if (rfs_is_dir(n)) term_printf("touch: %s: is a directory\n", rest);
        else { RFS[n].len = 0; memset(RFS_BUF[n], 0, RFS_DATA); }
        return;
    }
    const char *err;
    if (rfs_create(parent, base, 0, &err) < 0) term_printf("touch: %s: %s\n", rest, err);
}

static void cmd_rm(const char *rest) {
    if (!rest || !rest[0]) {
        term_puts("usage: rm <name>\n");
        return;
    }
    int parent;
    char base[RFS_NAME];
    if (rfs_resolve_parent(TERM_CWD, rest, &parent, base, sizeof(base)) != 0) {
        term_printf("rm: %s: invalid path\n", rest);
        return;
    }
    const char *err;
    if (rfs_remove(parent, base, &err) < 0) term_printf("rm: %s: %s\n", rest, err);
}

static void cmd_cat(const char *rest) {
    if (!rest || !rest[0]) {
        term_puts("usage: cat <file>\n");
        return;
    }
    int n = rfs_resolve(TERM_CWD, rest);
    if (n < 0) {
        term_printf("cat: %s: no such file\n", rest);
        return;
    }
    if (rfs_is_dir(n)) {
        term_printf("cat: %s: is a directory\n", rest);
        return;
    }
    int len = RFS[n].len;
    if (len > RFS_DATA) len = RFS_DATA;
    for (int i = 0; i < len; i++) {
        char c = RFS_BUF[n][i];
        if (c == '\n') term_put('\n');
        else if (c >= 0x20 && c < 0x7f) term_put(c);
        else term_put('?');
    }
    if (len > 0 && RFS_BUF[n][len - 1] != '\n') term_put('\n');
}

static void cmd_write(const char *rest) {
    if (!rest || !rest[0]) {
        term_puts("usage: write <file> <text>\n");
        return;
    }
    char name[64];
    const char *p = rest;
    int n = 0;
    while (*p && *p != ' ' && n < (int)sizeof(name) - 1) name[n++] = *p++;
    name[n] = 0;
    while (*p == ' ') p++;
    int parent;
    char base[RFS_NAME];
    if (rfs_resolve_parent(TERM_CWD, name, &parent, base, sizeof(base)) != 0) {
        term_printf("write: %s: invalid path\n", name);
        return;
    }
    int node = rfs_find_child(parent, base);
    const char *err;
    if (node >= 0) {
        if (rfs_is_dir(node)) {
            term_printf("write: %s: is a directory\n", name);
            return;
        }
    } else {
        node = rfs_create(parent, base, 0, &err);
        if (node < 0) {
            term_printf("write: %s: %s\n", name, err);
            return;
        }
    }
    int len = (int)strlen(p);
    int had_nl = (len > 0 && p[len - 1] == '\n');
    if (len > RFS_DATA - (had_nl ? 0 : 1)) len = RFS_DATA - (had_nl ? 0 : 1);
    memcpy(RFS_BUF[node], p, len);
    if (!had_nl) RFS_BUF[node][len++] = '\n';
    RFS[node].len = len;
    term_printf("wrote %d bytes to %s\n", len, name);
}

static void exec_line(const char *line) {
    char buf[96];
    strncpy(buf, line, sizeof(buf) - 1);
    buf[sizeof(buf) - 1] = 0;
    char *s = buf;
    while (*s == ' ') s++;
    if (!*s) return;
    char *cmd = s;
    char *rest = "";
    char *sp = strchr(s, ' ');
    if (sp) {
        *sp = 0;
        rest = sp + 1;
        while (*rest == ' ') rest++;
    }
    if (strcmp(cmd, "help") == 0) cmd_help();
    else if (strcmp(cmd, "clear") == 0) { term_reset(); }
    else if (strcmp(cmd, "echo") == 0) cmd_echo(rest);
    else if (strcmp(cmd, "date") == 0) cmd_date();
    else if (strcmp(cmd, "uptime") == 0) cmd_uptime();
    else if (strcmp(cmd, "info") == 0) cmd_info();
    else if (strcmp(cmd, "uname") == 0) term_puts("ps4os 0.2.0 PS4 x86_64\n");
    else if (strcmp(cmd, "mem") == 0) cmd_mem();
    else if (strcmp(cmd, "ticks") == 0) term_printf("ticks = %d\n", g_frame_id);
    else if (strcmp(cmd, "version") == 0) cmd_version();
    else if (strcmp(cmd, "tasks") == 0) cmd_tasks();
    else if (strcmp(cmd, "spawn") == 0) {
        int id = task_spawn(rest[0] ? rest : "worker");
        if (id < 0) term_puts("spawn failed: no free task slots\n");
        else term_printf("spawned task %d '%s'\n", id, TASKS[id].name);
    }
    else if (strcmp(cmd, "kill") == 0) {
        int id = -1;
        if (rest[0] >= '0' && rest[0] <= '9') {
            id = 0;
            for (const char *q = rest; *q >= '0' && *q <= '9'; q++) id = id * 10 + (*q - '0');
        }
        if (task_kill(id)) term_printf("killed task %d\n", id);
        else term_puts("kill failed: invalid task id\n");
    }
    else if (strcmp(cmd, "ls") == 0) cmd_ls(rest);
    else if (strcmp(cmd, "cd") == 0) cmd_cd(rest);
    else if (strcmp(cmd, "pwd") == 0) cmd_pwd();
    else if (strcmp(cmd, "mkdir") == 0) cmd_mkdir(rest);
    else if (strcmp(cmd, "touch") == 0) cmd_touch(rest);
    else if (strcmp(cmd, "rm") == 0) cmd_rm(rest);
    else if (strcmp(cmd, "cat") == 0) cmd_cat(rest);
    else if (strcmp(cmd, "write") == 0) cmd_write(rest);
    else if (strcmp(cmd, "poweroff") == 0 || strcmp(cmd, "halt") == 0)
        term_puts("ps4os: use PS button -> Close Application\n");
    else term_printf("unknown command: '%s' (try 'help')\n", cmd);
}

/* ---- window manager state ---- */

#define WIN_COUNT 5
#define K_TERM 0
#define K_FILES 1
#define K_TASKS 2
#define K_SET 3
#define K_ABOUT 4

typedef struct { int open, x, y, w, h; const char *title; } Win;

static Win WINS[WIN_COUNT];
static int ZORDER[WIN_COUNT] = {4, 3, 2, 1, 0};
static int FOCUS = 0;

static const Win DEFAULT_WINS[WIN_COUNT] = {
    {0, 58, 20, 256, 150, "Terminal"},
    {0, 70, 26, 200, 132, "Files"},
    {0, 78, 28, 196, 128, "Tasks"},
    {0, 84, 34, 190, 116, "Settings"},
    {0, 90, 42, 196, 92, "About ps4os"},
};

static const char *ICON_LABELS[5] = {"Terminal", "Files", "Tasks", "Settings", "About"};
static const int ICON_POS[5][2] = {{12,20},{12,52},{12,84},{12,116},{12,148}};

/* files app state */
static int FILE_CWD = 0;
static int FILE_VIEW = -1;

/* on-screen keyboard state */
static int KB_OPEN = 0;
static int KB_ROW = 2;
static int KB_COL = 0;
static int KB_SHIFT = 0;
static int KB_MOVE_TIMER = 0;

/* ---- on-screen keyboard layout ---- */

#define KB_X 24
#define KB_Y 58
#define KB_W 272
#define KB_H 109
#define KB_KEY_W 26
#define KB_KEY_H 14
#define KB_KEY_STEP 15

enum { KA_CHAR = 0, KA_SHIFT, KA_SPACE, KA_BSP, KA_CLR, KA_ENTER };

typedef struct { const char *label; const char *out; int w; int action; } KbKey;

static const KbKey KB_R0[] = {
    {"1","1",1,KA_CHAR},{"2","2",1,KA_CHAR},{"3","3",1,KA_CHAR},{"4","4",1,KA_CHAR},{"5","5",1,KA_CHAR},
    {"6","6",1,KA_CHAR},{"7","7",1,KA_CHAR},{"8","8",1,KA_CHAR},{"9","9",1,KA_CHAR},{"0","0",1,KA_CHAR},
};
static const KbKey KB_R1[] = {
    {"q","q",1,KA_CHAR},{"w","w",1,KA_CHAR},{"e","e",1,KA_CHAR},{"r","r",1,KA_CHAR},{"t","t",1,KA_CHAR},
    {"y","y",1,KA_CHAR},{"u","u",1,KA_CHAR},{"i","i",1,KA_CHAR},{"o","o",1,KA_CHAR},{"p","p",1,KA_CHAR},
};
static const KbKey KB_R2[] = {
    {"a","a",1,KA_CHAR},{"s","s",1,KA_CHAR},{"d","d",1,KA_CHAR},{"f","f",1,KA_CHAR},{"g","g",1,KA_CHAR},
    {"h","h",1,KA_CHAR},{"j","j",1,KA_CHAR},{"k","k",1,KA_CHAR},{"l","l",1,KA_CHAR},{";",";",1,KA_CHAR},
};
static const KbKey KB_R3[] = {
    {"z","z",1,KA_CHAR},{"x","x",1,KA_CHAR},{"c","c",1,KA_CHAR},{"v","v",1,KA_CHAR},{"b","b",1,KA_CHAR},
    {"n","n",1,KA_CHAR},{"m","m",1,KA_CHAR},{",",",",1,KA_CHAR},{".",".",1,KA_CHAR},{"/","/",1,KA_CHAR},
};
static const KbKey KB_R4[] = {
    {"-","-",1,KA_CHAR},{"_","_",1,KA_CHAR},{"=","=",1,KA_CHAR},{"+","+",1,KA_CHAR},{":",":",1,KA_CHAR},
    {"'","'",1,KA_CHAR},{" "," ",1,KA_SPACE},{"(","(",1,KA_CHAR},{")",")",1,KA_CHAR},{"@","@",1,KA_CHAR},
};
static const KbKey KB_R5[] = {
    {"SHIFT","",2,KA_SHIFT},{"SPACE","",3,KA_SPACE},{"BSP","",2,KA_BSP},{"CLR","",1,KA_CLR},{"OK","",2,KA_ENTER},
};

static const KbKey *KB_ROWS[6] = {KB_R0, KB_R1, KB_R2, KB_R3, KB_R4, KB_R5};
static const int KB_ROW_LEN[6] = {10, 10, 10, 10, 10, 5};

static int kb_key_x(int r, int c) {
    int x = KB_X + 6;
    for (int i = 0; i < c; i++) x += KB_ROWS[r][i].w * KB_KEY_W;
    return x;
}

static void kb_open(void) {
    KB_OPEN = 1;
    KB_MOVE_TIMER = 0;
}

static void kb_close(void) {
    KB_OPEN = 0;
}

static void kb_press(void) {
    const KbKey *k = &KB_ROWS[KB_ROW][KB_COL];
    switch (k->action) {
        case KA_CHAR: {
            char c = k->out[0];
            if (KB_SHIFT && c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
            term_input_char(c);
            break;
        }
        case KA_SPACE:
            term_input_char(' ');
            break;
        case KA_SHIFT:
            KB_SHIFT = !KB_SHIFT;
            break;
        case KA_BSP:
            term_input_bsp();
            break;
        case KA_CLR:
            term_input_clear();
            break;
        case KA_ENTER:
            term_input_enter();
            break;
    }
}

static void kb_move(int dx, int dy) {
    int r = KB_ROW, c = KB_COL;
    if (dy != 0) {
        r += dy;
        if (r < 0) r = 0;
        if (r > 5) r = 5;
        if (c >= KB_ROW_LEN[r]) c = KB_ROW_LEN[r] - 1;
    }
    if (dx != 0) {
        c += dx;
        if (c < 0) c = 0;
        if (c >= KB_ROW_LEN[r]) c = KB_ROW_LEN[r] - 1;
    }
    KB_ROW = r;
    KB_COL = c;
}

/* ---- drawing: panel / status bar / icons ---- */

#define PANEL_H 14
#define STATUS_Y 188
#define STATUS_H 12

static void draw_panel(void) {
    fill_rect(0, 0, W, PANEL_H, PANEL);
    fill_rect(0, PANEL_H - 1, W, 1, PANEL_HI);
    text(4, 3, "ps4os", WHITE);
    text(38, 3, "system", LGRAY);

    char clock[6] = "--:--";
    if (g_tick_ok) snprintf(clock, sizeof(clock), "%02d:%02d", g_hour, g_min);
    int cx = W - 6 - 5 * 6;
    for (int i = 0; i < 5; i++) put_char(cx + i * 6, 3, (unsigned char)clock[i], WHITE);

    if (g_show_fps) {
        char fps[10];
        snprintf(fps, sizeof(fps), "%d fps", g_fps);
        text(cx - 8 - 5 * 6, 3, fps, (g_fps >= 40) ? GREEN : YELLOW);
    }
}

static void draw_status(void) {
    fill_rect(0, STATUS_Y, W, STATUS_H, PANEL);
    fill_rect(0, STATUS_Y, W, 1, PANEL_HI);
    const char *hint;
    if (KB_OPEN) hint = "X=type  O=close keyboard";
    else if (FOCUS == K_TERM) hint = "X=click  T=type  O=close";
    else hint = "X=click  O=close  T=type";
    text(4, STATUS_Y + 3, hint, LGRAY);

    char ram[24];
    snprintf(ram, sizeof(ram), "ram %d/%d", RFS_USED, RFS_NODES);
    text(W - 4 - text_width(ram), STATUS_Y + 3, ram, ACCENT);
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
    } else if (kind == K_SET) {
        fill_rect(ix, iy, 24, 22, PANEL);
        rect(ix, iy, 24, 22, LGRAY);
        fill_rect(ix + 3, iy + 5, 18, 2, LGRAY);
        fill_rect(ix + 3, iy + 10, 18, 2, LGRAY);
        fill_rect(ix + 3, iy + 15, 18, 2, LGRAY);
        fill_rect(ix + 12, iy + 3, 4, 6, ACCENT);
        fill_rect(ix + 6, iy + 8, 4, 6, GREEN);
        fill_rect(ix + 15, iy + 13, 4, 6, YELLOW);
    } else {
        fill_rect(ix, iy, 24, 22, TITLE);
        rect(ix, iy, 24, 22, LGRAY);
        text(ix + 10, iy + 7, "i", WHITE);
    }
    int lw = text_width(label);
    text(ix + 12 - lw / 2, iy + 23, label, LGRAY);
}

static void draw_icons(void) {
    for (int k = 0; k < 5; k++) draw_icon(ICON_POS[k][0], ICON_POS[k][1], k, ICON_LABELS[k]);
}

/* ---- drawing: windows ---- */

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
    if (FOCUS == K_TERM) {
        int cur_y = cy + 2 + (TERM_ROW - start) * 8;
        fill_rect(cx + 3 + TERM_COL * 6, cur_y + 7, 5, 1, TERM_FG);
    }
}

static void draw_files_win(Win w) {
    fill_rect(w.x + 1, w.y + 14, w.w - 2, w.h - 15, WIN);
    int x = w.x + 5, y = w.y + 17;
    if (FILE_VIEW >= 0) {
        int len = RFS[FILE_VIEW].len;
        if (len > RFS_DATA) len = RFS_DATA;
        int cols = (w.w - 10) / 6;
        if (cols < 1) cols = 1;
        int rows = (w.h - 30) / 8;
        if (rows < 1) rows = 1;
        int r = 0, c = 0;
        int used_rows = 1;
        for (int i = 0; i < len && r < rows; i++) {
            char ch = RFS_BUF[FILE_VIEW][i];
            if (ch == '\n') {
                r++;
                c = 0;
                used_rows = r + 1;
                continue;
            }
            if (ch < 0x20 || ch >= 0x7f) ch = '?';
            put_char(x + c * 6, y + r * 8, (unsigned char)ch, INK);
            c++;
            if (c >= cols) {
                c = 0;
                r++;
                used_rows = r + 1;
            }
        }
        if (used_rows > rows) text(x, y + (w.h - 30) - 6, "...", DGRAY);
        return;
    }
    int count = 0;
    for (int i = 0; ; i++) {
        int c = rfs_nth_child(FILE_CWD, i);
        if (c < 0) break;
        count++;
    }
    int rows = (w.h - 30) / 9;
    if (rows < 1) rows = 1;
    int row = 0;
    if (FILE_CWD != 0) {
        int hot = 0; /* hover computed in draw_scene_after? keep simple: no hover */
        (void)hot;
        text(x, y + row * 9, "..", DGRAY);
        row++;
    }
    for (int i = 0; i < count && row < rows; i++) {
        int c = rfs_nth_child(FILE_CWD, i);
        char name[RFS_NAME + 2];
        snprintf(name, sizeof(name), "%s%s", rfs_name(c), rfs_is_dir(c) ? "/" : "");
        text(x, y + row * 9, name, rfs_is_dir(c) ? TITLE : INK);
        row++;
    }
    if (count == 0 && FILE_CWD == 0) text(x, y, "(empty)", DGRAY);
}

static void draw_tasks_win(Win w) {
    fill_rect(w.x + 1, w.y + 14, w.w - 2, w.h - 15, WIN);
    int x = w.x + 5, y = w.y + 17;
    text(x, y, "ID NAME     STATE  TICKS", ACCENT);
    y += 10;
    int rows = (w.h - 42) / 8;
    if (rows < 1) rows = 1;
    int row = 0;
    for (int i = 0; i < MAX_TASKS && row < rows; i++) {
        if (!TASKS[i].used) continue;
        char line[40];
        snprintf(line, sizeof(line), "%d  %-8s %-6s %llu", i, TASKS[i].name,
                 task_state_name(TASKS[i].state), TASKS[i].ticks % 100000ULL);
        text(x, y, line, INK);
        y += 8;
        row++;
    }
    y += 2;
    unsigned long long up = rtc_uptime();
    char line[40];
    if (g_tick_ok) snprintf(line, sizeof(line), "up %02llu:%02llu:%02llu", up / 3600, (up / 60) % 60, up % 60);
    else snprintf(line, sizeof(line), "frames %d", g_frame_id);
    text(x, y, line, INK);
    y += 8;
    snprintf(line, sizeof(line), "switches %llu", g_switches);
    text(x, y, line, INK);
    y += 8;
    snprintf(line, sizeof(line), "fps %d  frames %d", g_fps, g_frame_id);
    text(x, y, line, INK);
}

static const char *SPEED_NAMES[3] = {"slow", "normal", "fast"};

static void draw_set_win(Win w) {
    fill_rect(w.x + 1, w.y + 14, w.w - 2, w.h - 15, WIN);
    int x = w.x + 5, y = w.y + 17;
    char line[40];
    snprintf(line, sizeof(line), "cursor speed: %s", SPEED_NAMES[g_cursor_speed]);
    text(x, y, line, INK);
    y += 12;
    snprintf(line, sizeof(line), "clock: UTC%+d", g_tz);
    text(x, y, line, INK);
    y += 12;
    snprintf(line, sizeof(line), "show fps: %s", g_show_fps ? "on" : "off");
    text(x, y, line, INK);
    y += 14;
    text(x, y, "click a line to change it", DGRAY);
}

static void draw_about_win(Win w) {
    fill_rect(w.x + 1, w.y + 14, w.w - 2, w.h - 15, WIN);
    int x = w.x + 5, y = w.y + 17;
    text(x, y, "ps4os 0.2.0", ACCENT); y += 10;
    text(x, y, "PS4 port - full system", INK); y += 9;
    text(x, y, "shell + ramfs + tasks", INK); y += 9;
    text(x, y, "PS4 Slim fw 9.00", INK);
}

static void draw_window(int k) {
    Win w = WINS[k];
    static char file_title[64];
    const char *title = w.title;
    if (k == K_FILES) {
        if (FILE_VIEW >= 0) {
            snprintf(file_title, sizeof(file_title), "Files - %s", rfs_name(FILE_VIEW));
        } else {
            char p[48];
            rfs_path(FILE_CWD, p, sizeof(p));
            snprintf(file_title, sizeof(file_title), "Files - %s", p);
        }
        title = file_title;
    }
    fill_rect(w.x + 3, w.y + 3, w.w, w.h, SHADOW);
    fill_rect(w.x, w.y, w.w, w.h, WIN);
    rect(w.x, w.y, w.w, w.h, INK);
    fill_rect(w.x + 1, w.y + 1, w.w - 2, 12, (FOCUS == k) ? TITLE : TITLE_OFF);
    text(w.x + 4, w.y + 4, title, WHITE);
    fill_rect(w.x + w.w - 11, w.y + 3, 8, 8, RED);
    text(w.x + w.w - 9, w.y + 4, "x", WHITE);

    if (k == K_TERM) draw_term_win(w);
    else if (k == K_FILES) draw_files_win(w);
    else if (k == K_TASKS) draw_tasks_win(w);
    else if (k == K_SET) draw_set_win(w);
    else draw_about_win(w);
}

static void draw_keyboard(void) {
    if (!KB_OPEN) return;
    fill_rect(KB_X + 3, KB_Y + 3, KB_W, KB_H, SHADOW);
    fill_rect(KB_X, KB_Y, KB_W, KB_H, WIN);
    rect(KB_X, KB_Y, KB_W, KB_H, INK);
    fill_rect(KB_X + 1, KB_Y + 1, KB_W - 2, 12, TITLE);
    text(KB_X + 4, KB_Y + 4, KB_SHIFT ? "keyboard  SHIFT on" : "keyboard  a-z", WHITE);
    fill_rect(KB_X + KB_W - 11, KB_Y + 3, 8, 8, RED);
    text(KB_X + KB_W - 9, KB_Y + 4, "x", WHITE);
    for (int r = 0; r < 6; r++) {
        int ky = KB_Y + 16 + r * KB_KEY_STEP;
        for (int c = 0; c < KB_ROW_LEN[r]; c++) {
            const KbKey *k = &KB_ROWS[r][c];
            int kx = kb_key_x(r, c);
            int kw = k->w * KB_KEY_W - 1;
            int sel = (r == KB_ROW && c == KB_COL);
            fill_rect(kx, ky, kw, KB_KEY_H, sel ? ACCENT : PANEL);
            if (sel) rect(kx, ky, kw, KB_KEY_H, WHITE);
            const char *lab = k->label;
            if (k->action == KA_CHAR && KB_SHIFT && lab[0] >= 'a' && lab[0] <= 'z') {
                char up[2] = {(char)(lab[0] - 'a' + 'A'), 0};
                text(kx + (kw - 6) / 2, ky + 4, up, WHITE);
            } else {
                text(kx + (kw - text_width(lab)) / 2, ky + 4, lab, sel ? WHITE : INK);
            }
        }
    }
}

/* ---- cursor ---- */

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

static int MOUSE_X = W / 2;
static int MOUSE_Y = H / 2;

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
    fill_rect(0, 150, W, 50, BG2);
    fill_rect(0, 18, W, 1, BG2);
    draw_icons();
    for (int pos = 0; pos < WIN_COUNT; pos++) {
        int k = ZORDER[pos];
        if (WINS[k].open) draw_window(k);
    }
    draw_panel();
    draw_status();
    draw_keyboard();
    if (!KB_OPEN) draw_cursor(MOUSE_X, MOUSE_Y);
}

/* ---- window / icon interaction ---- */

static int window_at(int mx, int my) {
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
    if (FOCUS != k) g_switches++;
    FOCUS = k;
}

static void close_window(int k) {
    WINS[k].open = 0;
    if (k == K_TERM) kb_close();
    if (FOCUS == k) {
        for (int i = WIN_COUNT - 1; i >= 0; i--) {
            int j = ZORDER[i];
            if (WINS[j].open) { FOCUS = j; break; }
        }
    }
}

static void open_window(int k) {
    if (!WINS[k].open) {
        WINS[k] = DEFAULT_WINS[k];
        WINS[k].open = 1;
        if (k == K_FILES) {
            FILE_CWD = 0;
            FILE_VIEW = -1;
        }
    }
    bring_to_front(k);
}

static void files_click(Win w, int mx, int my) {
    if (FILE_VIEW >= 0) {
        FILE_VIEW = -1;
        return;
    }
    int x = w.x + 5, y = w.y + 17;
    int rows = (w.h - 30) / 9;
    if (rows < 1) rows = 1;
    if (mx < x || mx > w.x + w.w - 4) return;
    int row = (my - y) / 9;
    if (row < 0 || row > rows) return;
    int r = 0;
    if (FILE_CWD != 0) {
        if (row == 0) {
            FILE_CWD = rfs_parent(FILE_CWD);
            return;
        }
        r = 1;
    }
    int c = rfs_nth_child(FILE_CWD, row - r);
    if (c < 0) return;
    if (rfs_is_dir(c)) {
        FILE_CWD = c;
        FILE_VIEW = -1;
    } else {
        FILE_VIEW = c;
    }
}

static void settings_click(Win w, int mx, int my) {
    (void)mx;
    int y = w.y + 17;
    int row = (my - y) / 12;
    if (row < 0 || row > 2) return;
    if (row == 0) g_cursor_speed = (g_cursor_speed + 1) % 3;
    else if (row == 1) {
        g_tz++;
        if (g_tz > 12) g_tz = -12;
        clock_update();
    } else g_show_fps = !g_show_fps;
}

static void click_at(int mx, int my) {
    int k = window_at(mx, my);
    if (k >= 0) {
        Win w = WINS[k];
        if (mx >= w.x + w.w - 11 && mx < w.x + w.w - 3 && my >= w.y + 3 && my < w.y + 11) {
            close_window(k);
            return;
        }
        bring_to_front(k);
        if (k == K_FILES) files_click(w, mx, my);
        else if (k == K_SET) settings_click(w, mx, my);
        else if (k == K_TERM) kb_open();
        return;
    }
    for (int i = 0; i < 5; i++) {
        int ix = ICON_POS[i][0], iy = ICON_POS[i][1];
        if (mx >= ix && mx < ix + 24 && my >= iy && my < iy + 32) {
            open_window(i);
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
    log_line("VideoOutOpen(MAIN) -> %d (0x%x)", s->handle, (unsigned)s->handle);
    if (s->handle < 0) {
        s->handle = sceVideoOutOpen(0, BUS_MAIN, 0, 0);
        log_line("VideoOutOpen(0) -> %d (0x%x)", s->handle, (unsigned)s->handle);
    }
    if (s->handle < 0) {
        char msg[128];
        snprintf(msg, sizeof(msg), "ps4os: sceVideoOutOpen failed (0x%x)", (unsigned)s->handle);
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
    g_vw = (int)s->width;
    g_vh = (int)s->height;

    size_t buffer_size = (size_t)s->width * s->height * BYTES_PER_PIXEL;
    size_t stride = align_up(buffer_size, DMEM_ALIGNMENT);
    s->mapped_size = stride * BUFFER_COUNT;

    int r = sceKernelAllocateDirectMemory(0, (off_t)sceKernelGetDirectMemorySize(), s->mapped_size,
                                          DMEM_ALIGNMENT, WC_GARLIC, &s->dmem);
    log_line("AllocateDirectMemory(%u) -> 0x%x", (unsigned)s->mapped_size, (unsigned)r);
    if (r != 0) {
        char msg[128];
        snprintf(msg, sizeof(msg), "ps4os: AllocateDirectMemory failed (0x%x)", (unsigned)r);
        notify(msg);
        return -1;
    }

    r = sceKernelMapDirectMemory(&s->mapped, s->mapped_size, PROT_CPU_RW_GPU_RW, 0, s->dmem, DMEM_ALIGNMENT);
    log_line("MapDirectMemory -> 0x%x (addr %p)", (unsigned)r, s->mapped);
    if (r != 0) {
        char msg[128];
        snprintf(msg, sizeof(msg), "ps4os: MapDirectMemory failed (0x%x)", (unsigned)r);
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
        snprintf(msg, sizeof(msg), "ps4os: RegisterBuffers failed (0x%x)", (unsigned)r);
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
    sceVideoOutSetFlipRate(s->handle, FLIP_60HZ);
    return 0;
}

static void shutdown_screen(screen_t *s) {
    if (s->use_equeue && s->equeue) sceKernelDeleteEqueue(s->equeue);
    if (s->handle >= 0) sceVideoOutClose(s->handle);
    if (s->dmem >= 0 && s->mapped_size) sceKernelReleaseDirectMemory(s->dmem, s->mapped_size);
}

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

static void wait_flip(screen_t *s) {
    if (s->use_equeue) {
        OrbisKernelEvent ev;
        int out = 0;
        OrbisKernelUseconds timeout_us = 250000;
        if (sceKernelWaitEqueue(s->equeue, &ev, 1, &out, &timeout_us) != 0 || out == 0) {
            s->use_equeue = 0;
            sceKernelUsleep(16667);
        }
    } else {
        sceKernelUsleep(16667);
    }
}

/* Present the whole frame (boot screen). Returns 0 ok, -1 flip failed. */
static int present_full(screen_t *s, int frame) {
    blit_rect(s, 0, 0, 0, W, H);
    blit_rect(s, 1, 0, 0, W, H);
    int index = frame & 1;
    __sync_synchronize();
    int r = sceVideoOutSubmitFlip(s->handle, index, FLIP_VSYNC, frame);
    if (r != 0) return -1;
    wait_flip(s);
    return 0;
}

/* ---- boot screen ---- */

#define BOOT_FRAMES 150

static void draw_boot(int f) {
    clearbuf(BG);
    fill_rect(0, 0, W, 10, BG2);
    fill_rect(0, H - 10, W, 10, BG2);
    text_scaled((W - 5 * 6 * 2) / 2, 42, "ps4os", WHITE, 2);
    text_centered(W / 2, 70, "system 0.2.0  (PS4 port)", LGRAY);

    static const char *lines[7] = {
        "cpu: x86_64 (PS4 Slim)        OK",
        "memory: direct memory         OK",
        "video: 1920x1080 RGBA         OK",
        "input: DualShock 4 (scePad)   OK",
        "ramfs: 32 nodes, 64 KiB       OK",
        "shell: built-in commands      OK",
        "starting desktop ...",
    };
    int shown = f / 16 + 1;
    if (shown > 7) shown = 7;
    for (int i = 0; i < shown; i++) {
        text(34, 96 + i * 9, lines[i], TERM_FG);
    }
    fill_rect(50, 168, 220, 10, PANEL);
    rect(50, 168, 220, 10, PANEL_HI);
    int p = f * 216 / BOOT_FRAMES;
    if (p > 216) p = 216;
    if (p > 0) fill_rect(52, 170, p, 6, ACCENT);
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
    int div = (g_cursor_speed == 0) ? 40 : (g_cursor_speed == 2 ? 14 : 24);
    int stepx = 0, stepy = 0;
    if (lx < 128 - dz) stepx = -(((128 - dz) - lx) / div + 1);
    else if (lx > 128 + dz) stepx = ((lx - (128 + dz)) / div + 1);
    if (ly < 128 - dz) stepy = -(((128 - dz) - ly) / div + 1);
    else if (ly > 128 + dz) stepy = ((ly - (128 + dz)) / div + 1);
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

static void kb_stick_move(int lx, int ly) {
    if (KB_MOVE_TIMER > 0) {
        KB_MOVE_TIMER--;
        return;
    }
    int dx = 0, dy = 0;
    if (lx < 128 - 64) dx = -1;
    else if (lx > 128 + 64) dx = 1;
    if (ly < 128 - 64) dy = -1;
    else if (ly > 128 + 64) dy = 1;
    if (dx || dy) {
        kb_move(dx, dy);
        KB_MOVE_TIMER = 7;
    }
}

static void handle_pad(int pad, uint32_t *prev_buttons) {
    if (pad < 0) return;
    OrbisPadData pd;
    memset(&pd, 0, sizeof(pd));
    if (scePadReadState(pad, &pd) != 0) return;
    uint32_t buttons = pd.buttons;
    uint32_t newly = buttons & ~*prev_buttons;
    *prev_buttons = buttons;

    if (KB_OPEN) {
        if (newly & ORBIS_PAD_BUTTON_LEFT) kb_move(-1, 0);
        if (newly & ORBIS_PAD_BUTTON_RIGHT) kb_move(1, 0);
        if (newly & ORBIS_PAD_BUTTON_UP) kb_move(0, -1);
        if (newly & ORBIS_PAD_BUTTON_DOWN) kb_move(0, 1);
        kb_stick_move(pd.leftStick.x, pd.leftStick.y);
        if (newly & ORBIS_PAD_BUTTON_CROSS) kb_press();
        if (newly & ORBIS_PAD_BUTTON_CIRCLE) kb_close();
        return;
    }

    move_pointer(pd.leftStick.x, pd.leftStick.y, buttons);
    if (newly & ORBIS_PAD_BUTTON_CROSS) {
        click_at(MOUSE_X + 5, MOUSE_Y + 8);
    }
    if (newly & ORBIS_PAD_BUTTON_CIRCLE) {
        int k = window_at(MOUSE_X + 5, MOUSE_Y + 8);
        if (k >= 0) close_window(k);
    }
    if (newly & ORBIS_PAD_BUTTON_TRIANGLE) {
        if (FOCUS == K_TERM && WINS[K_TERM].open) kb_open();
    }
}

/* ---- main ---- */

int main(void) {
    log_open();
    log_line("ps4os system 0.2.0: start");

    tasks_init();
    rfs_seed();
    term_reset();
    {
        const char *w = "ps4os 0.2.0 ready. Type 'help'.";
        while (*w) term_put(*w++);
        term_put('\n');
    }
    term_prompt();

    for (int i = 0; i < WIN_COUNT; i++) WINS[i] = DEFAULT_WINS[i];
    WINS[K_TERM].open = 1;
    ZORDER[0] = 4; ZORDER[1] = 3; ZORDER[2] = 2; ZORDER[3] = 1; ZORDER[4] = 0;
    FOCUS = K_TERM;

    g_tick_start = rtc_now_ticks();
    if (g_tick_start > 1000000000000ULL) {
        g_tick_ok = 1;
        clock_update();
        log_line("rtc ok, ticks=%llu date %04d-%02d-%02d %02d:%02d:%02d tz%+d",
                 (unsigned long long)g_tick_start, g_year, g_mon, g_day, g_hour, g_min, g_sec, g_tz);
    } else {
        g_tick_ok = 0;
        log_line("rtc tick unavailable (raw=%llu)", (unsigned long long)g_tick_start);
    }
    g_tick_prev = rtc_now_ticks();

    int pad = open_pad();

    screen_t s;
    if (init_screen(&s) != 0) {
        log_line("ps4os: init failed; retrying forever");
        for (;;) sceKernelUsleep(500000);
    }
    log_line("video %ux%u ready", (unsigned)s.width, (unsigned)s.height);

    /* boot screen */
    int frame = 0;
    for (int f = 0; f < BOOT_FRAMES; f++) {
        draw_boot(f);
        if (present_full(&s, f) != 0) {
            log_line("boot flip failed at %d (0x%x)", f, (unsigned)f);
            break;
        }
        if (f == 0) sceSystemServiceHideSplashScreen();
        frame = f + 1;
    }

    /* first desktop frame: force full copy */
    memset(SHOWN, 0xFF, sizeof(SHOWN));
    draw_scene();
    blit_rect(&s, 0, 0, 0, W, H);
    blit_rect(&s, 1, 0, 0, W, H);
    memcpy(SHOWN, BACK, sizeof(SHOWN));
    __sync_synchronize();
    if (sceVideoOutSubmitFlip(s.handle, frame & 1, FLIP_VSYNC, frame) == 0) {
        wait_flip(&s);
        frame++;
    }

    uint32_t prev_buttons = 0;
    int pad_warned = 0;
    int flip_warned = 0;

    for (;;) {
        /* time / fps */
        if (g_tick_ok) {
            uint64_t now = rtc_now_ticks();
            if (now > g_tick_prev + 1000000ULL) {
                g_fps = (int)((uint64_t)g_frames_sec * 1000000ULL / (now - g_tick_prev));
                g_frames_sec = 0;
                g_tick_prev = now;
                clock_update();
            }
        }

        handle_pad(pad, &prev_buttons);
        (void)pad_warned;

        tasks_tick();
        draw_scene();

        /* bounding box of changed pixels */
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
            blit_rect(&s, 0, dx0, dy0, dx1 + 1, dy1 + 1);
            blit_rect(&s, 1, dx0, dy0, dx1 + 1, dy1 + 1);
            for (int y = dy0; y <= dy1; y++) {
                memcpy(SHOWN + y * W + dx0, BACK + y * W + dx0, (size_t)(dx1 - dx0 + 1));
            }
            int index = frame & 1;
            __sync_synchronize();
            int r = sceVideoOutSubmitFlip(s.handle, index, FLIP_VSYNC, frame);
            if (r != 0) {
                if (!flip_warned) {
                    log_line("SubmitFlip failed (0x%x) at frame %d", (unsigned)r, frame);
                    flip_warned = 1;
                }
                sceKernelUsleep(50000);
                continue;
            }
            frame++;
            g_frame_id = frame;
            g_frames_sec++;
            wait_flip(&s);
        } else {
            sceKernelUsleep(8000);
        }
    }
    return 0;
}
