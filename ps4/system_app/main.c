/*
 * ps4os - system application (foreground fake PKG) for PS4.
 *
 * This is the whole ps4os system as one app:
 *   - boot screen with logo, boot log and progress bar
 *   - desktop: top panel (clock, FPS), icons, taskbar
 *   - Start menu: Terminal, Files, Tasks, Settings, About
 *   - window manager: open / focus / minimize / move / maximize / resize /
 *     close windows
 *   - Terminal: interactive shell on an in-RAM filesystem, typed with an
 *     on-screen keyboard (DualShock 4)
 *   - Files: browse the REAL PS4 filesystem (/data, /mnt, /app0, USB drives)
 *     with libkernel open/getdents/read; open directories and text files
 *   - App files: drop files in /data/ps4os/apps; each file becomes a desktop
 *     icon. File format:
 *         name=My app
 *         open=about            (built in: term files tasks settings about
 *                                calc clock snake)
 *         title=PSYS00002       (any installed PS4 app/game title id)
 *     The system rescans the folder every few seconds.
 *   - Boot script: /data/ps4os/boot.rc runs shell commands at boot
 *     (one command per line, e.g. "open files").
 *   - Tasks: live task list (desktop, terminal, files, workers)
 *   - Settings: cursor speed, clock UTC offset, FPS display. Saved in
 *     /data/ps4os_settings.conf.
 *   - About
 *
 * The UI is drawn on a 640x360 frame and shown on the full PS4 screen
 * (1920x1080, exact 3x scale, no black bars).
 *
 * It stays on the TV until the user closes it (PS button -> Close
 * Application). It never exits by itself.
 *
 * Only proven calls are used: VideoOut, Pad, UserService, SystemService,
 * kernel sleep, stdio for the log and settings files and sceRtcGetCurrentTick
 * for time. libc time()/opendir()/readdir() are not used (an earlier build
 * with them crashed).
 */

#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <stdbool.h>

#include <fcntl.h>
#include <signal.h>
#include <sys/stat.h>

#include <orbis/Keyboard.h>
#include <orbis/Pad.h>
#include <orbis/Rtc.h>
#include <orbis/Sysmodule.h>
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

#define VERSION_STR "0.6.0"

#define LOGFILE "/data/ps4os.log"
#define SETTINGS_FILE "/data/ps4os_settings.conf"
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

/* ---- palette (8-bit RGB) ---- */

#define RGB(r,g,b) ((uint32_t)(r) | ((uint32_t)(g) << 8) | ((uint32_t)(b) << 16) | 0xff000000u)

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
#define WP_ACC 21
#define WP_LINE 22

static const uint32_t PALETTE_RGB[23] = {
    RGB(0, 0, 0),         /* 0 BLACK */
    RGB(244, 247, 252),   /* 1 WHITE */
    RGB(168, 180, 198),   /* 2 LGRAY */
    RGB(98, 110, 128),    /* 3 DGRAY */
    RGB(14, 24, 44),      /* 4 BG */
    RGB(7, 12, 24),       /* 5 BG2 */
    RGB(24, 36, 58),      /* 6 PANEL */
    RGB(52, 72, 104),     /* 7 PANEL_HI */
    RGB(238, 240, 246),   /* 8 WIN */
    RGB(22, 86, 132),     /* 9 TITLE */
    RGB(66, 78, 96),      /* 10 TITLE_OFF */
    RGB(214, 62, 62),     /* 11 RED */
    RGB(26, 30, 42),      /* 12 INK */
    RGB(34, 164, 208),    /* 13 ACCENT */
    RGB(84, 196, 96),     /* 14 GREEN */
    RGB(246, 206, 78),    /* 15 YELLOW */
    RGB(86, 208, 232),    /* 16 CYAN */
    RGB(230, 178, 64),    /* 17 GOLD */
    RGB(12, 16, 24),      /* 18 TERM_BG */
    RGB(160, 232, 168),   /* 19 TERM_FG */
    RGB(8, 12, 22),       /* 20 SHADOW */
    RGB(22, 38, 64),      /* 21 WP_ACC */
    RGB(11, 19, 36),      /* 22 WP_LINE */
};

/* ---- 640x360 frame (shown on the 1920x1080 PS4 screen at 3x) ---- */

#define W 640
#define H 360

static uint8_t BACK[W * H];

static void clearbuf(uint8_t color) { memset(BACK, color, sizeof(BACK)); }

/* drawing clip (window content area while a window draws) */
static int CLIP_X0 = 0, CLIP_Y0 = 0, CLIP_X1 = W, CLIP_Y1 = H;

static inline void pixel(int x, int y, uint8_t color) {
    if (x < CLIP_X0 || y < CLIP_Y0 || x >= CLIP_X1 || y >= CLIP_Y1) return;
    BACK[y * W + x] = color;
}

static void fill_rect(int x, int y, int w, int h, uint8_t color) {
    if (w <= 0 || h <= 0) return;
    int x0 = x < CLIP_X0 ? CLIP_X0 : x;
    int y0 = y < CLIP_Y0 ? CLIP_Y0 : y;
    int x1 = x + w; if (x1 > CLIP_X1) x1 = CLIP_X1;
    int y1 = y + h; if (y1 > CLIP_Y1) y1 = CLIP_Y1;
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

/* text that fits in maxw pixels (cuts long titles) */
static void text_clip(int x, int y, const char *s, int maxw, uint8_t color) {
    int n = maxw / 6;
    for (int i = 0; s[i] && i < n - 1; i++) put_char(x + i * 6, y, (unsigned char)s[i], color);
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

/* ---- settings file (/data/ps4os_settings.conf) ---- */

static void settings_save(void) {
    FILE *f = fopen(SETTINGS_FILE, "w");
    if (!f) return;
    fprintf(f, "cursor_speed=%d\n", g_cursor_speed);
    fprintf(f, "tz=%d\n", g_tz);
    fprintf(f, "show_fps=%d\n", g_show_fps);
    fclose(f);
}

static void settings_load(void) {
    FILE *f = fopen(SETTINGS_FILE, "r");
    if (!f) return;
    char line[64];
    int values = 0;
    while (fgets(line, sizeof(line), f)) {
        int v;
        if (sscanf(line, "cursor_speed=%d", &v) == 1 && v >= 0 && v <= 2) {
            g_cursor_speed = v;
            values++;
        } else if (sscanf(line, "tz=%d", &v) == 1 && v >= -12 && v <= 12) {
            g_tz = v;
            values++;
        } else if (sscanf(line, "show_fps=%d", &v) == 1) {
            g_show_fps = v ? 1 : 0;
            values++;
        }
    }
    fclose(f);
    log_line("settings loaded (%d values): speed=%d tz=%d show_fps=%d",
             values, g_cursor_speed, g_tz, g_show_fps);
}

/* ---- real filesystem (libkernel: open / getdents / read / stat) ----
 * libc opendir()/readdir() crashed in an earlier build, so the directory
 * listing uses the kernel calls directly. The root "/" is virtual: it only
 * shows the places an app may read (/data, /mnt, /app0).
 */

#define VFS_MAX 24
#define VFS_NAME 48
#define VFS_DIR 1
#define VFS_FILE 2

typedef struct {
    char name[VFS_NAME];
    unsigned long size;
    int type;
} VfsEnt;

typedef struct {
    unsigned int d_fileno;
    unsigned short d_reclen;
    unsigned char d_type;
    unsigned char d_namlen;
    char d_name[256];
} P4Dirent;

static const char *VFS_ROOTS[3] = {"data", "mnt", "app0"};

static int vfs_type(const char *path) {
    OrbisKernelStat st;
    memset(&st, 0, sizeof(st));
    if (sceKernelStat(path, &st) != 0) return 0;
    return S_ISDIR(st.st_mode) ? VFS_DIR : VFS_FILE;
}

static int vfs_list(const char *path, VfsEnt *out, int max) {
    if (strcmp(path, "/") == 0) {
        int n = 0;
        for (int i = 0; i < 3 && n < max; i++) {
            memset(&out[n], 0, sizeof(out[n]));
            strncpy(out[n].name, VFS_ROOTS[i], VFS_NAME - 1);
            out[n].type = VFS_DIR;
            n++;
        }
        return n;
    }
    int fd = sceKernelOpen(path, O_RDONLY | O_DIRECTORY, 0);
    if (fd < 0) return -1;
    static char buf[4096];
    int n = 0;
    for (int loops = 0; loops < 32; loops++) {
        int r = sceKernelGetdents(fd, buf, (int)sizeof(buf));
        if (r <= 0) break;
        int off = 0;
        while (off + 8 <= r) {
            P4Dirent *de = (P4Dirent *)(buf + off);
            if (de->d_reclen < 8) break;
            int nl = de->d_namlen;
            if (nl <= 0 || nl > de->d_reclen - 8) nl = (int)strlen(de->d_name);
            int skip = (nl == 1 && de->d_name[0] == '.') ||
                       (nl == 2 && de->d_name[0] == '.' && de->d_name[1] == '.');
            if (nl > 0 && !skip && n < max) {
                int c = nl < VFS_NAME - 1 ? nl : VFS_NAME - 1;
                memset(&out[n], 0, sizeof(out[n]));
                memcpy(out[n].name, de->d_name, (size_t)c);
                out[n].name[c] = 0;
                char full[192];
                if (strcmp(path, "/") == 0) snprintf(full, sizeof(full), "/%s", out[n].name);
                else snprintf(full, sizeof(full), "%s/%s", path, out[n].name);
                int t = vfs_type(full);
                if (t == VFS_DIR || de->d_type == 4) out[n].type = VFS_DIR;
                else out[n].type = VFS_FILE;
                n++;
            }
            off += de->d_reclen;
        }
    }
    sceKernelClose(fd);
    return n;
}

/* Read up to size-1 bytes of a file as text. Returns length or -1. */
static int vfs_read(const char *path, char *buf, int size) {
    if (size < 1) return -1;
    int fd = sceKernelOpen(path, O_RDONLY, 0);
    if (fd < 0) return -1;
    int r = (int)sceKernelRead(fd, buf, (size_t)(size - 1));
    sceKernelClose(fd);
    if (r < 0) r = 0;
    buf[r] = 0;
    return r;
}

static void vfs_join(const char *dir, const char *name, char *out, int n) {
    if (strcmp(dir, "/") == 0) snprintf(out, (size_t)n, "/%s", name);
    else snprintf(out, (size_t)n, "%s/%s", dir, name);
}

static void vfs_parent(const char *path, char *out, int n) {
    if (strcmp(path, "/") == 0) { snprintf(out, (size_t)n, "/"); return; }
    const char *slash = strrchr(path, '/');
    if (!slash || slash == path) { snprintf(out, (size_t)n, "/"); return; }
    int l = (int)(slash - path);
    if (l >= n) l = n - 1;
    memcpy(out, path, (size_t)l);
    out[l] = 0;
}

static void vfs_mkdir(const char *path) {
    sceKernelMkdir(path, (OrbisKernelMode)0777);
}

/* ---- file apps: /data/ps4os/apps files -> desktop icons ---- */

#define FAPP_MAX 8
typedef struct {
    char name[24];
    char kind;       /* 'o' built in app, 't' installed title id */
    char value[48];
} FileApp;

static FileApp FAPPS[FAPP_MAX];
static int FAPP_N = 0;

static void fapps_scan(void) {
    FAPP_N = 0;
    VfsEnt ents[VFS_MAX];
    int n = vfs_list("/data/ps4os/apps", ents, VFS_MAX);
    if (n < 0) return;
    for (int i = 0; i < n && FAPP_N < FAPP_MAX; i++) {
        if (ents[i].type != VFS_FILE) continue;
        char full[192];
        snprintf(full, sizeof(full), "/data/ps4os/apps/%s", ents[i].name);
        char buf[400];
        if (vfs_read(full, buf, (int)sizeof(buf)) <= 0) continue;
        FileApp *a = &FAPPS[FAPP_N];
        memset(a, 0, sizeof(*a));
        strncpy(a->name, ents[i].name, sizeof(a->name) - 1);
        char *dot = strrchr(a->name, '.');
        if (dot && dot != a->name) *dot = 0;
        const char *p = buf;
        while (*p) {
            const char *eol = strchr(p, '\n');
            int ll = eol ? (int)(eol - p) : (int)strlen(p);
            char ln[80];
            if (ll > (int)sizeof(ln) - 1) ll = (int)sizeof(ln) - 1;
            memcpy(ln, p, (size_t)ll);
            ln[ll] = 0;
            while (ll > 0 && (ln[ll - 1] == '\r' || ln[ll - 1] == ' ' || ln[ll - 1] == '\t')) ln[--ll] = 0;
            if (strncmp(ln, "name=", 5) == 0 && ln[5]) {
                strncpy(a->name, ln + 5, sizeof(a->name) - 1);
                a->name[sizeof(a->name) - 1] = 0;
            } else if (strncmp(ln, "open=", 5) == 0) {
                a->kind = 'o';
                strncpy(a->value, ln + 5, sizeof(a->value) - 1);
                a->value[sizeof(a->value) - 1] = 0;
            } else if (strncmp(ln, "title=", 6) == 0) {
                a->kind = 't';
                strncpy(a->value, ln + 6, sizeof(a->value) - 1);
                a->value[sizeof(a->value) - 1] = 0;
            }
            if (!eol) break;
            p = eol + 1;
        }
        if (a->kind == 0 || !a->value[0]) continue;
        FAPP_N++;
    }
    log_line("apps: %d file apps in /data/ps4os/apps", FAPP_N);
}

/* Make the folders and an example app once, so the format is on the PS4. */
static void fapps_setup(void) {
    vfs_mkdir("/data/ps4os");
    vfs_mkdir("/data/ps4os/apps");
    VfsEnt tmp[4];
    int n = vfs_list("/data/ps4os/apps", tmp, 4);
    if (n == 0) {
        FILE *f = fopen("/data/ps4os/apps/example.app", "w");
        if (f) {
            fprintf(f, "name=About ps4os\nopen=about\n");
            fclose(f);
        }
        FILE *b = fopen("/data/ps4os/boot.rc", "w");
        if (b) {
            fprintf(b, "# ps4os boot script: one shell command per line\n# open files\n");
            fclose(b);
        }
    }
    fapps_scan();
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
        const char *t = "Welcome to ps4os " VERSION_STR ".\nThis filesystem lives in RAM.\nTry: write notes.txt hello\n";
        int l = (int)strlen(t);
        if (l > RFS_DATA) l = RFS_DATA;
        memcpy(RFS_BUF[readme], t, l);
        RFS[readme].len = l;
    }
    if (ver >= 0) {
        const char *t = "ps4os " VERSION_STR "\n";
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

#define TERM_COLS 72
#define TERM_LINES 120
#define TERM_LINE_H 10
static char TERM[TERM_LINES][TERM_COLS];
static int TERM_ROW = 0, TERM_COL = 0;
static char TERM_LINE[TERM_COLS + 1];
static int TERM_LINE_LEN = 0;
static int TERM_CWD = 0;
static int TERM_INPUT_MAX = TERM_COLS - 2;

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
static void open_window(int k);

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
    term_puts("rm <name> open <app> whoami\n");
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
    term_puts("ps4os " VERSION_STR " - PS4 system\n");
    term_puts("cpu: x86_64 (PS4 Slim)\n");
    term_printf("video: %dx%d RGBA, 2 buffers\n", g_vw, g_vh);
    term_printf("ui: %dx%d frame, full screen\n", W, H);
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
    term_printf("frame buffer: %dx%d 8bpp\n", W, H);
}

static void cmd_version(void) {
    term_puts("ps4os " VERSION_STR " (build 2026-12)\n");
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
    else if (strcmp(cmd, "uname") == 0) term_puts("ps4os " VERSION_STR " PS4 x86_64\n");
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
    else if (strcmp(cmd, "whoami") == 0) term_puts("ps4os user\n");
    else if (strcmp(cmd, "open") == 0) {
        static const char *names[8] = {"term", "files", "tasks", "settings", "about",
                                       "calc", "clock", "snake"};
        int k = -1;
        for (int i = 0; i < 8; i++) if (strcmp(rest, names[i]) == 0) k = i;
        if (k >= 0) { open_window(k); term_printf("opened %s\n", names[k]); }
        else term_puts("usage: open term|files|tasks|settings|about|calc|clock|snake\n");
    }
    else if (strcmp(cmd, "poweroff") == 0 || strcmp(cmd, "halt") == 0)
        term_puts("ps4os: use PS button -> Close Application\n");
    else term_printf("unknown command: '%s' (try 'help')\n", cmd);
}

/* ---- layout ---- */

#define PANEL_H 26
#define TASKBAR_H 26
#define TASKBAR_Y (H - TASKBAR_H)
#define TITLEBAR_H 22

#define MENU_X 6
#define MENU_W 196
#define MENU_HDR 24
#define MENU_ITEM 22
#define MENU_H (MENU_HDR + WIN_COUNT * MENU_ITEM + 8)
#define MENU_Y (TASKBAR_Y - 2 - MENU_H)

/* ---- window manager state ---- */

#define WIN_COUNT 8
#define K_TERM 0
#define K_FILES 1
#define K_TASKS 2
#define K_SET 3
#define K_ABOUT 4
#define K_CALC 5
#define K_CLOCK 6
#define K_GAME 7

typedef struct {
    int open, min, max;
    int x, y, w, h;
    int rx, ry, rw, rh; /* restore rect after maximize */
    const char *title;
} Win;

static Win WINS[WIN_COUNT];
static int ZORDER[WIN_COUNT] = {4, 3, 2, 1, 0};
static int FOCUS = 0;

static const Win DEFAULT_WINS[WIN_COUNT] = {
    {0, 0, 0, 116, 42, 460, 250, 0, 0, 0, 0, "Terminal"},
    {0, 0, 0, 140, 54, 380, 230, 0, 0, 0, 0, "Files"},
    {0, 0, 0, 150, 58, 360, 220, 0, 0, 0, 0, "Tasks"},
    {0, 0, 0, 160, 64, 340, 200, 0, 0, 0, 0, "Settings"},
    {0, 0, 0, 180, 80, 320, 150, 0, 0, 0, 0, "About ps4os"},
    {0, 0, 0, 170, 64, 240, 250, 0, 0, 0, 0, "Calculator"},
    {0, 0, 0, 190, 74, 280, 170, 0, 0, 0, 0, "Clock"},
    {0, 0, 0, 130, 52, 300, 240, 0, 0, 0, 0, "Snake"},
};

static const char *ICON_LABELS[WIN_COUNT] = {"Terminal", "Files", "Tasks", "Settings", "About",
                                               "Calculator", "Clock", "Snake"};
static const int ICON_POS[WIN_COUNT][2] = {{22, 34}, {22, 92}, {22, 150}, {22, 208}, {22, 266},
                                           {128, 34}, {128, 92}, {128, 150}};
#define ICON_BOX 34

/* start menu */
static int START_OPEN = 0;
static const char *START_LABELS[WIN_COUNT] = {"Terminal", "Files", "Tasks", "Settings", "About ps4os",
                                             "Calculator", "Clock", "Snake"};

/* mouse / drag */
static int MOUSE_X = W / 2;
static int MOUSE_Y = H / 2;
static int DRAG_WIN = -1;
static int DRAG_MODE = 0; /* 1 move, 2 resize */
static int DRAG_SRC = 0;  /* 0 pad, 1 usb mouse */
static int DRAG_OX = 0;
static int DRAG_OY = 0;
static int g_kb_ok = 0, g_mouse_ok = 0; /* usb keyboard / mouse seen */

/* files app state (real filesystem) */
static char FILE_PATH[160] = "/data";
static VfsEnt FILE_ENTS[VFS_MAX];
static int FILE_N = 0;
static char FILE_TXT[1500];
static int FILE_TXT_LEN = 0;
static int FILE_VIEW = 0; /* 1 = text view */

static void files_refresh(void) {
    FILE_VIEW = 0;
    int n = vfs_list(FILE_PATH, FILE_ENTS, VFS_MAX);
    if (n < 0) n = 0;
    FILE_N = n;
    log_line("files: %s -> %d entries", FILE_PATH, n);
}

/* calculator app state */
static char CALC_ENTRY[20] = "0";
static double CALC_ACC = 0;
static char CALC_OP = 0;
static int CALC_FRESH = 1;
static int CALC_ERR = 0;
static const char CALC_KEYS[16] = {'7','8','9','/','4','5','6','*','1','2','3','-','C','0','.','+'};

static void calc_reset(void) {
    strcpy(CALC_ENTRY, "0");
    CALC_ACC = 0;
    CALC_OP = 0;
    CALC_FRESH = 1;
    CALC_ERR = 0;
}

static double calc_value(void) {
    double v = 0;
    sscanf(CALC_ENTRY, "%lf", &v);
    return v;
}

static void calc_set(double v) { snprintf(CALC_ENTRY, sizeof(CALC_ENTRY), "%.8g", v); }

static void calc_compute(void) {
    double a = CALC_ACC, b = calc_value();
    if (CALC_OP == '+') a += b;
    else if (CALC_OP == '-') a -= b;
    else if (CALC_OP == '*') a *= b;
    else if (CALC_OP == '/') {
        if (b == 0) { CALC_ERR = 1; strcpy(CALC_ENTRY, "error"); return; }
        a /= b;
    }
    CALC_ACC = a;
    calc_set(a);
}

static void calc_press(char key) {
    if (CALC_ERR) {
        if (key == 'C') calc_reset();
        return;
    }
    if (key >= '0' && key <= '9') {
        if (CALC_FRESH || strcmp(CALC_ENTRY, "0") == 0) {
            CALC_ENTRY[0] = key;
            CALC_ENTRY[1] = 0;
        } else {
            int n = (int)strlen(CALC_ENTRY);
            if (n < (int)sizeof(CALC_ENTRY) - 1) { CALC_ENTRY[n] = key; CALC_ENTRY[n + 1] = 0; }
        }
        CALC_FRESH = 0;
        return;
    }
    if (key == '.') {
        if (CALC_FRESH) { strcpy(CALC_ENTRY, "0."); CALC_FRESH = 0; return; }
        if (!strchr(CALC_ENTRY, '.')) {
            int n = (int)strlen(CALC_ENTRY);
            if (n < (int)sizeof(CALC_ENTRY) - 1) { CALC_ENTRY[n] = '.'; CALC_ENTRY[n + 1] = 0; }
        }
        return;
    }
    if (key == 'C') { calc_reset(); return; }
    if (key == '+' || key == '-' || key == '*' || key == '/') {
        if (CALC_OP && !CALC_FRESH) calc_compute();
        else CALC_ACC = calc_value();
        if (CALC_ERR) return;
        CALC_OP = key;
        CALC_FRESH = 1;
        calc_set(CALC_ACC);
        return;
    }
    if (key == '=') {
        if (CALC_OP) { calc_compute(); CALC_OP = 0; CALC_FRESH = 1; }
    }
}

/* snake game state */
#define SNK_W 28
#define SNK_H 14
#define SNK_CELL 8
static int SNK_BODY[SNK_W * SNK_H];
static int SNK_LEN = 3, SNK_DIR = 1, SNK_FOOD = 0, SNK_SCORE = 0, SNK_STATE = 0;
static unsigned SNK_RAND = 12345u;
static int SNK_TICKS = 0;

static unsigned snk_rand(void) {
    SNK_RAND = SNK_RAND * 1103515245u + 12345u;
    return (SNK_RAND >> 16) & 0x7fff;
}

static void snk_food(void) {
    for (int t = 0; t < 600; t++) {
        int c = (int)(snk_rand() % (SNK_W * SNK_H));
        int hit = 0;
        for (int i = 0; i < SNK_LEN; i++) if (SNK_BODY[i] == c) { hit = 1; break; }
        if (!hit) { SNK_FOOD = c; return; }
    }
}

static void snk_reset(void) {
    SNK_RAND = (unsigned)rtc_now_ticks() ^ ((unsigned)g_frame_id * 2654435761u);
    SNK_LEN = 3;
    SNK_DIR = 1;
    SNK_STATE = 0;
    SNK_SCORE = 0;
    SNK_TICKS = 0;
    SNK_BODY[0] = 7 * SNK_W + 5;
    SNK_BODY[1] = 7 * SNK_W + 4;
    SNK_BODY[2] = 7 * SNK_W + 3;
    snk_food();
}

static void snk_step(void) {
    if (SNK_STATE != 1) return;
    int hx = SNK_BODY[0] % SNK_W, hy = SNK_BODY[0] / SNK_W;
    if (SNK_DIR == 0) hy--;
    else if (SNK_DIR == 1) hx++;
    else if (SNK_DIR == 2) hy++;
    else hx--;
    if (hx < 0 || hy < 0 || hx >= SNK_W || hy >= SNK_H) { SNK_STATE = 2; return; }
    int ni = hy * SNK_W + hx;
    for (int i = 0; i < SNK_LEN; i++) if (SNK_BODY[i] == ni) { SNK_STATE = 2; return; }
    int grow = (ni == SNK_FOOD);
    int newlen = SNK_LEN + (grow ? 1 : 0);
    if (newlen > SNK_W * SNK_H) newlen = SNK_W * SNK_H;
    for (int i = newlen - 1; i > 0; i--) SNK_BODY[i] = SNK_BODY[i - 1];
    SNK_BODY[0] = ni;
    SNK_LEN = newlen;
    if (grow) { SNK_SCORE += 10; snk_food(); }
}

/* on-screen keyboard state */
static int KB_OPEN = 0;
static int KB_ROW = 2;
static int KB_COL = 0;
static int KB_SHIFT = 0;
static int KB_MOVE_TIMER = 0;

/* ---- on-screen keyboard layout ---- */

#define KB_X 40
#define KB_Y 96
#define KB_W 560
#define KB_H 152
#define KB_KEY_W 52
#define KB_KEY_H 18
#define KB_KEY_STEP 21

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
    int x = KB_X + 12;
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

/* ---- drawing: panel / taskbar / start menu / icons ---- */

static void draw_panel(void) {
    fill_rect(0, 0, W, PANEL_H, PANEL);
    fill_rect(0, PANEL_H - 1, W, 1, PANEL_HI);
    text(8, 9, "ps4os", WHITE);
    text(8 + 6 * 6, 9, "system", LGRAY);

    const char *hint;
    if (KB_OPEN) hint = "X=type  O=close keyboard";
    else hint = "X=click  drag=move  O=close  T=type";
    text_centered(W / 2 + 30, 9, hint, DGRAY);

    char clock[6] = "--:--";
    if (g_tick_ok) snprintf(clock, sizeof(clock), "%02d:%02d", g_hour, g_min);
    int cx = W - 8 - 5 * 6;
    for (int i = 0; i < 5; i++) put_char(cx + i * 6, 9, (unsigned char)clock[i], WHITE);

    if (g_show_fps) {
        char fps[10];
        snprintf(fps, sizeof(fps), "%d fps", g_fps);
        text(cx - 10 - text_width(fps), 9, fps, (g_fps >= 40) ? GREEN : YELLOW);
    }
}

static const char *icon_title(int k);

static void draw_taskbar(void) {
    fill_rect(0, TASKBAR_Y, W, TASKBAR_H, PANEL);
    fill_rect(0, TASKBAR_Y, W, 1, PANEL_HI);

    /* Start button */
    int bx = 6, by = TASKBAR_Y + 4, bw = 54, bh = 18;
    fill_rect(bx, by, bw, bh, START_OPEN ? ACCENT : TITLE);
    rect(bx, by, bw, bh, START_OPEN ? WHITE : PANEL_HI);
    text_centered(bx + bw / 2, by + 6, "ps4os", WHITE);

    /* window buttons */
    int x = bx + bw + 8;
    for (int pos = 0; pos < WIN_COUNT; pos++) {
        int k = ZORDER[pos];
        if (!WINS[k].open) continue;
        const char *title = icon_title(k);
        int tw = text_width(title) + 16;
        if (tw > 132) tw = 132;
        if (x + tw > W - 84) break;
        int active = (FOCUS == k && !WINS[k].min);
        fill_rect(x, by, tw, bh, active ? TITLE : PANEL_HI);
        rect(x, by, tw, bh, active ? ACCENT : PANEL);
        text_clip(x + 8, by + 6, title, tw - 14, active ? WHITE : LGRAY);
        x += tw + 4;
    }

    /* ram info on the right */
    char ram[24];
    snprintf(ram, sizeof(ram), "ram %d/%d", RFS_USED, RFS_NODES);
    int rx = W - 6 - text_width(ram);
    text(rx, TASKBAR_Y + 10, ram, ACCENT);
    int dx = rx - 6;
    if (g_mouse_ok) {
        dx -= text_width("mouse");
        text(dx, TASKBAR_Y + 10, "mouse", GREEN);
        dx -= 6;
    }
    if (g_kb_ok) {
        dx -= text_width("kbd");
        text(dx, TASKBAR_Y + 10, "kbd", GREEN);
    }
}

static int start_item_at(int mx, int my) {
    if (mx < MENU_X || mx >= MENU_X + MENU_W) return -1;
    int y0 = MENU_Y + MENU_HDR + 4;
    if (my < y0) return -1;
    int i = (my - y0) / MENU_ITEM;
    if (i < 0 || i >= WIN_COUNT) return -1;
    return i;
}

static void draw_start_menu(void) {
    if (!START_OPEN) return;
    fill_rect(MENU_X + 4, MENU_Y + 4, MENU_W, MENU_H, SHADOW);
    fill_rect(MENU_X, MENU_Y, MENU_W, MENU_H, PANEL);
    rect(MENU_X, MENU_Y, MENU_W, MENU_H, PANEL_HI);
    fill_rect(MENU_X + 1, MENU_Y + 1, MENU_W - 2, MENU_HDR - 1, TITLE);
    text(MENU_X + 12, MENU_Y + 9, "ps4os", WHITE);
    text(MENU_X + 12 + 6 * 6, MENU_Y + 9, "start", LGRAY);

    int y0 = MENU_Y + MENU_HDR + 4;
    int hx = MOUSE_X + 5, hy = MOUSE_Y + 8;
    for (int i = 0; i < WIN_COUNT; i++) {
        int iy = y0 + i * MENU_ITEM;
        int hover = (hx >= MENU_X && hx < MENU_X + MENU_W && hy >= iy && hy < iy + MENU_ITEM && !KB_OPEN);
        if (hover) fill_rect(MENU_X + 4, iy, MENU_W - 8, MENU_ITEM - 2, PANEL_HI);
        fill_rect(MENU_X + 10, iy + 7, 6, 6, hover ? ACCENT : TITLE);
        text(MENU_X + 24, iy + 7, START_LABELS[i], hover ? WHITE : LGRAY);
    }
}

static void draw_icon(int ix, int iy, int kind, const char *label) {
    int s = ICON_BOX;
    if (kind == K_TERM) {
        fill_rect(ix, iy, s, s, TERM_BG);
        rect(ix, iy, s, s, PANEL_HI);
        text(ix + 8, iy + 13, ">_", GREEN);
    } else if (kind == K_CALC) {
        fill_rect(ix, iy, s, s, PANEL);
        rect(ix, iy, s, s, PANEL_HI);
        fill_rect(ix + 6, iy + 6, 22, 8, TERM_BG);
        fill_rect(ix + 6, iy + 18, 6, 6, ACCENT);
        fill_rect(ix + 14, iy + 18, 6, 6, LGRAY);
        fill_rect(ix + 22, iy + 18, 6, 6, LGRAY);
        fill_rect(ix + 6, iy + 25, 6, 5, LGRAY);
        fill_rect(ix + 14, iy + 25, 6, 5, LGRAY);
        fill_rect(ix + 22, iy + 25, 6, 5, GOLD);
    } else if (kind == K_CLOCK) {
        fill_rect(ix, iy, s, s, PANEL);
        rect(ix, iy, s, s, PANEL_HI);
        rect(ix + 6, iy + 6, 22, 22, WHITE);
        fill_rect(ix + 16, iy + 10, 2, 8, WHITE);
        fill_rect(ix + 16, iy + 16, 7, 2, ACCENT);
    } else if (kind == K_GAME) {
        fill_rect(ix, iy, s, s, TERM_BG);
        rect(ix, iy, s, s, GREEN);
        fill_rect(ix + 6, iy + 16, 7, 7, GREEN);
        fill_rect(ix + 13, iy + 16, 7, 7, GREEN);
        fill_rect(ix + 20, iy + 9, 7, 7, ACCENT);
        fill_rect(ix + 24, iy + 23, 4, 4, RED);
    } else if (kind == K_FILES) {
        fill_rect(ix + 6, iy + 7, 12, 5, GOLD);
        fill_rect(ix + 4, iy + 10, 26, 17, YELLOW);
        rect(ix + 2, iy + 6, 30, 24, INK);
    } else if (kind == K_TASKS) {
        fill_rect(ix, iy, s, s, PANEL);
        rect(ix, iy, s, s, PANEL_HI);
        fill_rect(ix + 6, iy + 21, 5, 7, GREEN);
        fill_rect(ix + 14, iy + 14, 5, 14, CYAN);
        fill_rect(ix + 22, iy + 8, 5, 20, YELLOW);
    } else if (kind == K_SET) {
        fill_rect(ix, iy, s, s, PANEL);
        rect(ix, iy, s, s, PANEL_HI);
        fill_rect(ix + 6, iy + 9, 22, 2, LGRAY);
        fill_rect(ix + 6, iy + 16, 22, 2, LGRAY);
        fill_rect(ix + 6, iy + 23, 22, 2, LGRAY);
        fill_rect(ix + 16, iy + 6, 5, 8, ACCENT);
        fill_rect(ix + 9, iy + 13, 5, 8, GREEN);
        fill_rect(ix + 20, iy + 20, 5, 8, YELLOW);
    } else {
        fill_rect(ix, iy, s, s, TITLE);
        rect(ix, iy, s, s, PANEL_HI);
        text(ix + 15, iy + 13, "i", WHITE);
    }
    int lw = text_width(label);
    text(ix + s / 2 - lw / 2, iy + s + 6, label, LGRAY);
}

static void fapp_icon_pos(int i, int *px, int *py) {
    *px = 234 + (i / 4) * 106;
    *py = 34 + (i % 4) * 64;
}

static void draw_fapp_icon(int i) {
    int px, py;
    fapp_icon_pos(i, &px, &py);
    int s = ICON_BOX;
    fill_rect(px, py, s, s, FAPPS[i].kind == 't' ? TITLE : PANEL);
    rect(px, py, s, s, PANEL_HI);
    if (FAPPS[i].kind == 't') {
        fill_rect(px + 12, py + 9, 4, 16, ACCENT);
        fill_rect(px + 16, py + 11, 4, 12, ACCENT);
        fill_rect(px + 20, py + 13, 3, 8, ACCENT);
    } else {
        text(px + 9, py + 13, ">_", ACCENT);
    }
    int lw = text_width(FAPPS[i].name);
    text_clip(px + s / 2 - lw / 2, py + s + 6, FAPPS[i].name, 96, LGRAY);
}

static void draw_icons(void) {
    for (int k = 0; k < WIN_COUNT; k++) draw_icon(ICON_POS[k][0], ICON_POS[k][1], k, ICON_LABELS[k]);
    for (int i = 0; i < FAPP_N; i++) draw_fapp_icon(i);
}

/* ---- drawing: window contents ---- */

static void draw_term_win(Win w) {
    int cx = w.x + 2;
    int cy = w.y + TITLEBAR_H + 1;
    int cw = w.w - 4;
    int chh = w.h - TITLEBAR_H - 3;
    fill_rect(cx, cy, cw, chh, TERM_BG);
    int vis_rows = (chh - 6) / TERM_LINE_H;
    if (vis_rows < 1) vis_rows = 1;
    int start = (TERM_ROW + 1 >= vis_rows) ? (TERM_ROW + 1 - vis_rows) : 0;
    for (int r = start; r <= TERM_ROW; r++) {
        int row_y = cy + 4 + (r - start) * TERM_LINE_H;
        int len = (r == TERM_ROW) ? TERM_COL : TERM_COLS;
        for (int c = 0; c < len; c++) {
            char ch = TERM[r][c];
            if (ch != ' ') put_char(cx + 6 + c * 6, row_y, (unsigned char)ch, TERM_FG);
        }
    }
    if (FOCUS == K_TERM) {
        int cur_y = cy + 4 + (TERM_ROW - start) * TERM_LINE_H;
        fill_rect(cx + 6 + TERM_COL * 6, cur_y + 8, 5, 1, TERM_FG);
    }
}

static int files_body(Win w) {
    return w.y + TITLEBAR_H + 6;
}

static void draw_files_win(Win w) {
    fill_rect(w.x + 1, w.y + TITLEBAR_H, w.w - 2, w.h - TITLEBAR_H - 1, WIN);
    int x = w.x + 8, y = files_body(w);
    if (FILE_VIEW) {
        int cols = (w.w - 16) / 6;
        if (cols < 1) cols = 1;
        int rows = (w.h - 46) / 12;
        if (rows < 1) rows = 1;
        if (FILE_TXT_LEN == 0) {
            text(x, y, "(empty file)", DGRAY);
            return;
        }
        int r = 0, c = 0;
        for (int i = 0; i < FILE_TXT_LEN && r < rows; i++) {
            char ch = FILE_TXT[i];
            if (ch == '\n') {
                r++;
                c = 0;
                continue;
            }
            if (ch == '\t') ch = ' ';
            if (ch < 0x20 || ch >= 0x7f) ch = '?';
            put_char(x + c * 6, y + r * 12, (unsigned char)ch, INK);
            c++;
            if (c >= cols) {
                c = 0;
                r++;
            }
        }
        return;
    }
    int rows = (w.h - 40) / 12;
    if (rows < 1) rows = 1;
    int row = 0;
    if (strcmp(FILE_PATH, "/") != 0) {
        text(x, y + row * 12, "..", DGRAY);
        row++;
    }
    for (int i = 0; i < FILE_N && row < rows; i++) {
        VfsEnt *e = &FILE_ENTS[i];
        char name[VFS_NAME + 2];
        snprintf(name, sizeof(name), "%s%s", e->name, e->type == VFS_DIR ? "/" : "");
        text_clip(x, y + row * 12, name, w.w - 16, e->type == VFS_DIR ? TITLE : INK);
        row++;
    }
    if (FILE_N == 0 && row == 0) text(x, y, "(empty)", DGRAY);
}

static void draw_tasks_win(Win w) {
    fill_rect(w.x + 1, w.y + TITLEBAR_H, w.w - 2, w.h - TITLEBAR_H - 1, WIN);
    int x = w.x + 8, y = w.y + TITLEBAR_H + 6;
    text(x, y, "ID NAME     STATE  TICKS", ACCENT);
    y += 12;
    int rows = (w.h - 58) / 11;
    if (rows < 1) rows = 1;
    int row = 0;
    for (int i = 0; i < MAX_TASKS && row < rows; i++) {
        if (!TASKS[i].used) continue;
        char line[40];
        snprintf(line, sizeof(line), "%d  %-8s %-6s %llu", i, TASKS[i].name,
                 task_state_name(TASKS[i].state), TASKS[i].ticks % 100000ULL);
        text(x, y, line, INK);
        y += 11;
        row++;
    }
    y += 4;
    unsigned long long up = rtc_uptime();
    char line[48];
    if (g_tick_ok) snprintf(line, sizeof(line), "up %02llu:%02llu:%02llu", up / 3600, (up / 60) % 60, up % 60);
    else snprintf(line, sizeof(line), "frames %d", g_frame_id);
    text(x, y, line, INK);
    y += 11;
    snprintf(line, sizeof(line), "switches %llu", g_switches);
    text(x, y, line, INK);
    y += 11;
    snprintf(line, sizeof(line), "fps %d  frames %d", g_fps, g_frame_id);
    text(x, y, line, INK);
}

static const char *SPEED_NAMES[3] = {"slow", "normal", "fast"};

static int settings_row_y(Win w, int row) {
    return w.y + TITLEBAR_H + 10 + row * 20;
}

static void draw_set_win(Win w) {
    fill_rect(w.x + 1, w.y + TITLEBAR_H, w.w - 2, w.h - TITLEBAR_H - 1, WIN);
    int x = w.x + 8;
    char line[48];
    snprintf(line, sizeof(line), "cursor speed: %s", SPEED_NAMES[g_cursor_speed]);
    text(x, settings_row_y(w, 0) + 4, line, INK);
    snprintf(line, sizeof(line), "clock: UTC%+d", g_tz);
    text(x, settings_row_y(w, 1) + 4, line, INK);
    snprintf(line, sizeof(line), "show fps: %s", g_show_fps ? "on" : "off");
    text(x, settings_row_y(w, 2) + 4, line, INK);
    text(x, settings_row_y(w, 3) + 8, "click a line to change it", DGRAY);
    text(x, settings_row_y(w, 3) + 20, "saved in /data/ps4os_settings.conf", DGRAY);
}

static void draw_about_win(Win w) {
    fill_rect(w.x + 1, w.y + TITLEBAR_H, w.w - 2, w.h - TITLEBAR_H - 1, WIN);
    int x = w.x + 8, y = w.y + TITLEBAR_H + 10;
    text(x, y, "ps4os " VERSION_STR, ACCENT); y += 18;
    text(x, y, "PS4 port - full system", INK); y += 16;
    text(x, y, "desktop, taskbar, start menu", INK); y += 16;
    text(x, y, "real files + app files", INK); y += 16;
    text(x, y, "PS4 Slim fw 9.00", INK);
}

static const char *icon_title(int k) {
    static char file_title[96];
    if (k == K_FILES) {
        snprintf(file_title, sizeof(file_title), "Files - %s%s", FILE_PATH, FILE_VIEW ? " (view)" : "");
        return file_title;
    }
    return WINS[k].title;
}

static void calc_geom(Win w, int *gx, int *gy, int *bw, int *bh) {
    *gx = w.x + 6;
    *gy = w.y + TITLEBAR_H + 30;
    *bw = (w.w - 12 - 9) / 4;
    *bh = 24;
}

static void draw_calc_win(Win w) {
    fill_rect(w.x + 1, w.y + TITLEBAR_H, w.w - 2, w.h - TITLEBAR_H - 1, WIN);
    int gx, gy, bw, bh;
    calc_geom(w, &gx, &gy, &bw, &bh);
    int dx = w.x + 6, dy = w.y + TITLEBAR_H + 6, dw = w.w - 12;
    fill_rect(dx, dy, dw, 18, TERM_BG);
    rect(dx, dy, dw, 18, INK);
    int tw = text_width(CALC_ENTRY);
    if (tw > dw - 8) tw = dw - 8;
    text(dx + dw - 6 - tw, dy + 6, CALC_ENTRY, TERM_FG);
    for (int i = 0; i < 16; i++) {
        int r = i / 4, c = i % 4;
        int bx = gx + c * (bw + 3), by = gy + r * (bh + 3);
        char lab[2] = {CALC_KEYS[i], 0};
        uint8_t col = (CALC_KEYS[i] == 'C') ? RED : (strchr("+-*/", CALC_KEYS[i]) ? TITLE : PANEL);
        fill_rect(bx, by, bw, bh, col);
        rect(bx, by, bw, bh, PANEL_HI);
        text(bx + (bw - 6) / 2, by + 9, lab, WHITE);
    }
    int ey = gy + 4 * (bh + 3);
    int ew = w.w - 12;
    fill_rect(gx, ey, ew, 22, ACCENT);
    rect(gx, ey, ew, 22, WHITE);
    text(gx + (ew - 6) / 2, ey + 8, "=", WHITE);
}

static void draw_clock_win(Win w) {
    fill_rect(w.x + 1, w.y + TITLEBAR_H, w.w - 2, w.h - TITLEBAR_H - 1, WIN);
    if (!g_tick_ok) {
        text_centered(w.x + w.w / 2, w.y + 60, "rtc unavailable", DGRAY);
        return;
    }
    clock_update();
    char big[8];
    snprintf(big, sizeof(big), "%02d:%02d", g_hour, g_min);
    int tw = 5 * 6 * 4;
    text_scaled(w.x + (w.w - tw) / 2, w.y + TITLEBAR_H + 12, big, TITLE, 4);
    char line[64];
    snprintf(line, sizeof(line), "%04d-%02d-%02d  UTC%+d", g_year, g_mon, g_day, g_tz);
    text_centered(w.x + w.w / 2, w.y + TITLEBAR_H + 58, line, INK);
    unsigned long long up = rtc_uptime();
    snprintf(line, sizeof(line), "uptime %02llu:%02llu:%02llu  sec %02d",
             up / 3600, (up / 60) % 60, up % 60, g_sec);
    text_centered(w.x + w.w / 2, w.y + TITLEBAR_H + 74, line, DGRAY);
    snprintf(line, sizeof(line), "%d fps  frame %d", g_fps, g_frame_id);
    text_centered(w.x + w.w / 2, w.y + TITLEBAR_H + 90, line, DGRAY);
}

static void draw_snake_win(Win w) {
    fill_rect(w.x + 1, w.y + TITLEBAR_H, w.w - 2, w.h - TITLEBAR_H - 1, TERM_BG);
    int gw = SNK_W * SNK_CELL, gh = SNK_H * SNK_CELL;
    int gx = w.x + (w.w - gw) / 2;
    int gy = w.y + TITLEBAR_H + 22;
    char line[48];
    snprintf(line, sizeof(line), "score %d", SNK_SCORE);
    text(w.x + 8, w.y + TITLEBAR_H + 7, line, TERM_FG);
    const char *st = SNK_STATE == 0 ? "X start" : (SNK_STATE == 1 ? "playing" : "game over - X restarts");
    text(w.x + w.w - 8 - text_width(st), w.y + TITLEBAR_H + 7, st, SNK_STATE == 2 ? RED : LGRAY);
    rect(gx - 1, gy - 1, gw + 2, gh + 2, PANEL_HI);
    fill_rect(gx, gy, gw, gh, SHADOW);
    int fx = SNK_FOOD % SNK_W, fy = SNK_FOOD / SNK_W;
    fill_rect(gx + fx * SNK_CELL + 1, gy + fy * SNK_CELL + 1, SNK_CELL - 2, SNK_CELL - 2, RED);
    for (int i = SNK_LEN - 1; i >= 0; i--) {
        int cx = SNK_BODY[i] % SNK_W, cy = SNK_BODY[i] / SNK_W;
        fill_rect(gx + cx * SNK_CELL + 1, gy + cy * SNK_CELL + 1, SNK_CELL - 2, SNK_CELL - 2,
                  i == 0 ? ACCENT : GREEN);
    }
}

static void draw_window(int k) {
    Win w = WINS[k];
    const char *title = icon_title(k);
    if (!w.max) fill_rect(w.x + 4, w.y + 4, w.w, w.h, SHADOW);
    fill_rect(w.x, w.y, w.w, w.h, WIN);
    rect(w.x, w.y, w.w, w.h, INK);
    fill_rect(w.x + 1, w.y + 1, w.w - 2, TITLEBAR_H - 2, (FOCUS == k) ? TITLE : TITLE_OFF);
    text_clip(w.x + 8, w.y + 8, title, w.w - 54, WHITE);

    /* maximize button */
    int mxb = w.x + w.w - 38, myb = w.y + 4;
    fill_rect(mxb, myb, 14, 14, PANEL_HI);
    rect(mxb, myb, 14, 14, INK);
    text(mxb + 4, myb + 4, w.max ? "-" : "+", WHITE);
    /* close button */
    int cxb = w.x + w.w - 20, cyb = w.y + 4;
    fill_rect(cxb, cyb, 14, 14, RED);
    rect(cxb, cyb, 14, 14, INK);
    text(cxb + 4, cyb + 4, "x", WHITE);

    CLIP_X0 = w.x + 1; CLIP_Y0 = w.y + TITLEBAR_H; CLIP_X1 = w.x + w.w - 1; CLIP_Y1 = w.y + w.h - 1;
    if (k == K_TERM) draw_term_win(w);
    else if (k == K_FILES) draw_files_win(w);
    else if (k == K_TASKS) draw_tasks_win(w);
    else if (k == K_SET) draw_set_win(w);
    else if (k == K_CALC) draw_calc_win(w);
    else if (k == K_CLOCK) draw_clock_win(w);
    else if (k == K_GAME) draw_snake_win(w);
    else draw_about_win(w);
    CLIP_X0 = 0; CLIP_Y0 = 0; CLIP_X1 = W; CLIP_Y1 = H;

    /* resize grip */
    if (!w.max) {
        for (int i = 0; i < 3; i++)
            fill_rect(w.x + w.w - 5 - i * 4, w.y + w.h - 5, 3, 3, DGRAY);
    }
}

static void draw_keyboard(void) {
    if (!KB_OPEN) return;
    fill_rect(KB_X + 4, KB_Y + 4, KB_W, KB_H, SHADOW);
    fill_rect(KB_X, KB_Y, KB_W, KB_H, PANEL);
    rect(KB_X, KB_Y, KB_W, KB_H, PANEL_HI);
    fill_rect(KB_X + 1, KB_Y + 1, KB_W - 2, 18, TITLE);
    text(KB_X + 10, KB_Y + 7, KB_SHIFT ? "keyboard  SHIFT on" : "keyboard  a-z", WHITE);
    fill_rect(KB_X + KB_W - 20, KB_Y + 4, 14, 14, RED);
    text(KB_X + KB_W - 16, KB_Y + 8, "x", WHITE);
    for (int r = 0; r < 6; r++) {
        int ky = KB_Y + 24 + r * KB_KEY_STEP;
        for (int c = 0; c < KB_ROW_LEN[r]; c++) {
            const KbKey *k = &KB_ROWS[r][c];
            int kx = kb_key_x(r, c);
            int kw = k->w * KB_KEY_W - 2;
            int sel = (r == KB_ROW && c == KB_COL);
            fill_rect(kx, ky, kw, KB_KEY_H, sel ? ACCENT : (PANEL_HI));
            rect(kx, ky, kw, KB_KEY_H, sel ? WHITE : PANEL);
            const char *lab = k->label;
            if (k->action == KA_CHAR && KB_SHIFT && lab[0] >= 'a' && lab[0] <= 'z') {
                char up[2] = {(char)(lab[0] - 'a' + 'A'), 0};
                text(kx + (kw - 6) / 2, ky + 6, up, WHITE);
            } else {
                text(kx + (kw - text_width(lab)) / 2, ky + 6, lab, sel ? WHITE : LGRAY);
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

static void draw_cursor(int mx, int my) {
    for (int row = 0; row < 17; row++) {
        for (int col = 0; col < 11; col++) {
            char ch = CURSOR[row][col];
            if (ch == 'X') fill_rect(mx + col * 2, my + row * 2, 2, 2, BLACK);
            else if (ch == '.') fill_rect(mx + col * 2, my + row * 2, 2, 2, WHITE);
        }
    }
}

static void draw_wallpaper(void) {
    /* dark blue vertical dither: lighter at the top, darker at the bottom */
    for (int y = 0; y < H; y++) {
        int v = (y * 8) / H;
        for (int x = 0; x < W; x++) {
            int d = ((x + y) & 3) * 2;
            BACK[y * W + x] = (v > d) ? BG2 : BG;
        }
    }
    /* faint grid */
    for (int x = 0; x < W; x += 32)
        for (int y = 0; y < H; y += 2) BACK[y * W + x] = WP_LINE;
    for (int y = 0; y < H; y += 32)
        for (int x = 0; x < W; x++) BACK[y * W + x] = WP_LINE;
    /* faint ps4os mark in the middle */
    text_scaled((W - 5 * 6 * 5) / 2, 110, "ps4os", WP_ACC, 5);
    text_scaled((W - 6 * 6 * 2) / 2, 162, "SYSTEM", WP_ACC, 2);
}

static void draw_scene(void) {
    draw_wallpaper();
    draw_icons();
    for (int pos = 0; pos < WIN_COUNT; pos++) {
        int k = ZORDER[pos];
        if (WINS[k].open && !WINS[k].min) draw_window(k);
    }
    draw_panel();
    draw_taskbar();
    draw_start_menu();
    draw_keyboard();
    if (!KB_OPEN) draw_cursor(MOUSE_X, MOUSE_Y);
}

/* ---- window / icon / menu interaction ---- */

static int window_at(int mx, int my) {
    for (int i = WIN_COUNT - 1; i >= 0; i--) {
        int k = ZORDER[i];
        if (!WINS[k].open || WINS[k].min) continue;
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

/* pick the top visible window as focus (or -1) */
static void focus_top(void) {
    for (int i = WIN_COUNT - 1; i >= 0; i--) {
        int k = ZORDER[i];
        if (WINS[k].open && !WINS[k].min) { FOCUS = k; return; }
    }
    FOCUS = -1;
}

static void close_window(int k) {
    WINS[k].open = 0;
    WINS[k].min = 0;
    if (k == K_TERM) kb_close();
    if (FOCUS == k) focus_top();
}

static void toggle_max(int k) {
    Win *w = &WINS[k];
    if (!w->max) {
        w->rx = w->x; w->ry = w->y; w->rw = w->w; w->rh = w->h;
        w->x = 0; w->y = PANEL_H; w->w = W; w->h = TASKBAR_Y - PANEL_H;
        w->max = 1;
    } else {
        w->x = w->rx; w->y = w->ry; w->w = w->rw; w->h = w->rh;
        w->max = 0;
    }
}

static void open_window(int k) {
    if (!WINS[k].open) {
        WINS[k] = DEFAULT_WINS[k];
        WINS[k].open = 1;
        if (k == K_FILES) {
            strcpy(FILE_PATH, "/data");
            files_refresh();
            fapps_scan();
        }
        if (k == K_GAME) snk_reset();
    }
    WINS[k].min = 0;
    bring_to_front(k);
    START_OPEN = 0;
}

static void files_click(int k, int mx, int my) {
    Win w = WINS[k];
    if (FILE_VIEW) {
        FILE_VIEW = 0;
        return;
    }
    int x = w.x + 8, y = files_body(w);
    int rows = (w.h - 40) / 12;
    if (rows < 1) rows = 1;
    if (mx < x || mx > w.x + w.w - 8) return;
    int row = (my - y) / 12;
    if (row < 0 || row > rows) return;
    int r = 0;
    if (strcmp(FILE_PATH, "/") != 0) {
        if (row == 0) {
            char up[160];
            vfs_parent(FILE_PATH, up, sizeof(up));
            strncpy(FILE_PATH, up, sizeof(FILE_PATH) - 1);
            FILE_PATH[sizeof(FILE_PATH) - 1] = 0;
            files_refresh();
            return;
        }
        r = 1;
    }
    int idx = row - r;
    if (idx < 0 || idx >= FILE_N) return;
    VfsEnt *e = &FILE_ENTS[idx];
    char full[192];
    vfs_join(FILE_PATH, e->name, full, sizeof(full));
    if (e->type == VFS_DIR || vfs_type(full) == VFS_DIR) {
        strncpy(FILE_PATH, full, sizeof(FILE_PATH) - 1);
        FILE_PATH[sizeof(FILE_PATH) - 1] = 0;
        files_refresh();
    } else {
        int n = vfs_read(full, FILE_TXT, (int)sizeof(FILE_TXT));
        if (n < 0) n = 0;
        FILE_TXT_LEN = n;
        FILE_VIEW = 1;
        log_line("files: open %s (%d bytes)", full, n);
    }
}

/* ---- file app launch ---- */

static void launch_title(const char *title_id); /* defined below (GoldHEN + LncUtil) */

static void fapp_launch(int i) {
    if (i < 0 || i >= FAPP_N) return;
    log_line("app: launch '%s' (%c %s)", FAPPS[i].name, FAPPS[i].kind, FAPPS[i].value);
    if (FAPPS[i].kind == 'o') {
        static const char *names[8] = {"term", "files", "tasks", "settings", "about",
                                       "calc", "clock", "snake"};
        for (int k = 0; k < 8; k++) {
            if (strcmp(FAPPS[i].value, names[k]) == 0) {
                open_window(k);
                return;
            }
        }
        notify("ps4os: unknown app in file");
    } else {
        launch_title(FAPPS[i].value);
    }
}

/* Run /data/ps4os/boot.rc: one shell command per line. */
static void boot_rc_run(void) {
    static char buf[512];
    int n = vfs_read("/data/ps4os/boot.rc", buf, (int)sizeof(buf));
    if (n <= 0) return;
    log_line("boot.rc: %d bytes", n);
    char line[80];
    int li = 0;
    for (int i = 0; i <= n; i++) {
        char c = (i < n) ? buf[i] : '\n';
        if (c == '\r') continue;
        if (c == '\n') {
            line[li] = 0;
            while (li > 0 && line[li - 1] == ' ') line[--li] = 0;
            if (li > 0 && line[0] != '#') {
                log_line("boot.rc: run '%s'", line);
                exec_line(line);
            }
            li = 0;
        } else if (li < (int)sizeof(line) - 1) {
            line[li++] = c;
        }
    }
}

static void settings_click(int mx, int my) {
    int k = K_SET;
    Win w = WINS[k];
    if (mx < w.x + 4 || mx > w.x + w.w - 4) return;
    int y0 = settings_row_y(w, 0);
    int row = (my - y0) / 20;
    if (row < 0 || row > 2) return;
    if (row == 0) g_cursor_speed = (g_cursor_speed + 1) % 3;
    else if (row == 1) {
        g_tz++;
        if (g_tz > 12) g_tz = -12;
        clock_update();
    } else g_show_fps = !g_show_fps;
    settings_save();
}

static void calc_click(int mx, int my) {
    Win w = WINS[K_CALC];
    int gx, gy, bw, bh;
    calc_geom(w, &gx, &gy, &bw, &bh);
    for (int i = 0; i < 16; i++) {
        int r = i / 4, c = i % 4;
        int bx = gx + c * (bw + 3), by = gy + r * (bh + 3);
        if (mx >= bx && mx < bx + bw && my >= by && my < by + bh) { calc_press(CALC_KEYS[i]); return; }
    }
    int ey = gy + 4 * (bh + 3);
    if (mx >= gx && mx < gx + w.w - 12 && my >= ey && my < ey + 22) calc_press('=');
}

static void taskbar_click(int mx, int my) {
    (void)my;
    if (mx >= 6 && mx < 6 + 54) {
        START_OPEN = !START_OPEN;
        return;
    }
    int x = 6 + 54 + 8;
    for (int pos = 0; pos < WIN_COUNT; pos++) {
        int k = ZORDER[pos];
        if (!WINS[k].open) continue;
        int tw = text_width(icon_title(k)) + 16;
        if (tw > 132) tw = 132;
        if (x + tw > W - 84) break;
        if (mx >= x && mx < x + tw) {
            if (WINS[k].min) {
                WINS[k].min = 0;
                bring_to_front(k);
            } else if (FOCUS == k) {
                WINS[k].min = 1;
                if (k == K_TERM) kb_close();
                focus_top();
            } else {
                bring_to_front(k);
            }
            return;
        }
        x += tw + 4;
    }
}

static void drag_update(int mx, int my) {
    if (DRAG_WIN < 0) return;
    Win *w = &WINS[DRAG_WIN];
    if (DRAG_MODE == 1) {
        int nx = mx - DRAG_OX;
        int ny = my - DRAG_OY;
        if (nx < 0) nx = 0;
        if (nx > W - w->w) nx = W - w->w;
        if (ny < PANEL_H) ny = PANEL_H;
        if (ny > TASKBAR_Y - TITLEBAR_H) ny = TASKBAR_Y - TITLEBAR_H;
        w->x = nx;
        w->y = ny;
    } else if (DRAG_MODE == 2) {
        int nw = mx - w->x + 8;
        int nh = my - w->y + 8;
        if (nw < 180) nw = 180;
        if (nw > W - w->x) nw = W - w->x;
        if (nh < 110) nh = 110;
        if (nh > TASKBAR_Y - w->y) nh = TASKBAR_Y - w->y;
        w->w = nw;
        w->h = nh;
    }
}

static void press_at(int mx, int my) {
    if (my >= TASKBAR_Y) {
        taskbar_click(mx, my);
        return;
    }
    if (START_OPEN) {
        int it = start_item_at(mx, my);
        START_OPEN = 0;
        if (it >= 0) {
            open_window(it);
            return;
        }
    }
    int k = window_at(mx, my);
    if (k >= 0) {
        Win *w = &WINS[k];
        /* close button */
        if (mx >= w->x + w->w - 20 && mx < w->x + w->w - 6 && my >= w->y + 4 && my < w->y + 18) {
            close_window(k);
            return;
        }
        /* maximize button */
        if (mx >= w->x + w->w - 38 && mx < w->x + w->w - 24 && my >= w->y + 4 && my < w->y + 18) {
            bring_to_front(k);
            toggle_max(k);
            return;
        }
        bring_to_front(k);
        /* title bar: move window */
        if (my >= w->y && my < w->y + TITLEBAR_H) {
            if (!w->max) {
                DRAG_WIN = k;
                DRAG_MODE = 1;
                DRAG_OX = mx - w->x;
                DRAG_OY = my - w->y;
            }
            return;
        }
        /* resize grip */
        if (!w->max && mx >= w->x + w->w - 16 && my >= w->y + w->h - 16) {
            DRAG_WIN = k;
            DRAG_MODE = 2;
            return;
        }
        if (k == K_FILES) files_click(k, mx, my);
        else if (k == K_SET) settings_click(mx, my);
        else if (k == K_CALC) calc_click(mx, my);
        else if (k == K_GAME) { if (SNK_STATE != 1) { snk_reset(); SNK_STATE = 1; } }
        else if (k == K_TERM) kb_open();
        return;
    }
    for (int i = 0; i < WIN_COUNT; i++) {
        int ix = ICON_POS[i][0], iy = ICON_POS[i][1];
        if (mx >= ix && mx < ix + ICON_BOX && my >= iy && my < iy + ICON_BOX + 14) {
            open_window(i);
            return;
        }
    }
    for (int i = 0; i < FAPP_N; i++) {
        int px, py;
        fapp_icon_pos(i, &px, &py);
        if (mx >= px && mx < px + ICON_BOX && my >= py && my < py + ICON_BOX + 14) {
            fapp_launch(i);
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

#define BOOT_FRAMES 90

static void draw_boot(int f) {
    draw_wallpaper();
    text_scaled((W - 5 * 6 * 3) / 2, 48, "ps4os", WHITE, 3);
    text_centered(W / 2, 100, "system " VERSION_STR "  (PS4 port)", LGRAY);

    static const char *lines[7] = {
        "cpu: x86_64 (PS4 Slim)             OK",
        "memory: direct memory              OK",
        "video: 1920x1080 RGBA              OK",
        "input: DualShock 4 (scePad)        OK",
        "ramfs: 32 nodes, 64 KiB            OK",
        "shell: built-in commands           OK",
        "starting desktop ...",
    };
    int shown = f / 12 + 1;
    if (shown > 7) shown = 7;
    for (int i = 0; i < shown; i++) {
        text(170, 148 + i * 14, lines[i], TERM_FG);
    }
    fill_rect(160, 270, 320, 14, PANEL);
    rect(160, 270, 320, 14, PANEL_HI);
    int p = f * 312 / BOOT_FRAMES;
    if (p > 312) p = 312;
    if (p > 0) fill_rect(164, 274, p, 6, ACCENT);
}

/* ---- USB keyboard + mouse (libSceKeyboard, libSceMouse) ---- */

/* flow of keyboard events (header declares it with no arguments) */
extern int32_t ps4_kb_stream(int32_t handle, OrbisKeyboardData *data, int32_t num) __asm__("sceKeyboardRead");
extern int32_t sceMouseInit(void);
extern int32_t sceMouseOpen(int32_t user_id, int32_t type, int32_t index, void *param);
extern int32_t sceMouseRead(int32_t handle, void *data, int32_t num);
extern int32_t sceMouseClose(int32_t handle);

typedef struct {
    uint64_t timestamp;
    uint8_t connected;
    uint8_t pad[3];
    uint32_t buttons;
    int32_t x, y, wheel, tilt;
    uint8_t reserved[8];
} MouseData;

static int32_t g_user = -1;

/* ---- start an installed PS4 app from a desktop icon ----
 * The launch service only accepts a call from a system process. The boot app
 * uses GoldHEN's jailbreak (syscall 500, command 2) for this; the same trick
 * is used here, only when the user clicks a title app icon.
 */

extern int32_t sceLncUtilInitialize(void);
extern int32_t sceLncUtilSetAppFocus(uint32_t app_id, int32_t flag);

typedef struct {
    uint32_t cr_uid, cr_ruid, cr_rgid, cr_groups;
    uint64_t cr_paid, cr_caps[2];
    void *cr_prison, *fd_cdir, *fd_jdir, *fd_rdir;
} jailbreak_backup_t;

static long goldhen_sdk_cmd(uint64_t cmd, void *data, int *error) {
    long ret;
    unsigned char failed;
    __asm__ volatile("syscall\n\tsetc %1"
                     : "=a"(ret), "=q"(failed)
                     : "a"(0L), "D"(500L), "S"(cmd), "d"(data)
                     : "rcx", "r8", "r9", "r10", "r11", "memory", "cc");
    *error = failed ? (int)ret : 0;
    return failed ? -1 : ret;
}

static int goldhen_jailbreak(void) {
    static jailbreak_backup_t backup;
    struct sigaction ignore;
    int error = 0;
    memset(&ignore, 0, sizeof(ignore));
    ignore.sa_handler = SIG_IGN;
    sigaction(SIGSYS, &ignore, NULL);
    memset(&backup, 0, sizeof(backup));
    long rc = goldhen_sdk_cmd(2, &backup, &error);
    log_line("goldhen jailbreak (cmd 2) -> %ld errno=%d", rc, error);
    return (rc == 0 && error == 0) ? 0 : -1;
}

static int g_lnc_ready = 0;

static void launch_title(const char *title_id) {
    char msg[96];
    if (strlen(title_id) != 9) {
        notify("ps4os: bad title id in app file");
        return;
    }
    if (!g_lnc_ready) {
        int32_t ir = sceLncUtilInitialize();
        log_line("sceLncUtilInitialize -> 0x%08x", (unsigned)ir);
        goldhen_jailbreak();
        g_lnc_ready = 1;
    }
    LncAppParam param;
    memset(&param, 0, sizeof(param));
    param.size = sizeof(param);
    param.user_id = (uint32_t)(g_user >= 0 ? g_user : 0);
    param.app_opt = 0;
    param.crash_report = 0;
    param.LaunchAppCheck_flag = LaunchApp_SkipSystemUpdate;
    int32_t rc = sceLncUtilLaunchApp(title_id, NULL, &param);
    log_line("sceLncUtilLaunchApp(%s) -> 0x%08x", title_id, (unsigned)rc);
    if (rc >= 0) {
        sceLncUtilSetAppFocus((uint32_t)rc, 0);
        notify("ps4os: starting app");
    } else if ((uint32_t)rc == 0x80940010u) {
        notify("ps4os: starting app");
    } else {
        snprintf(msg, sizeof(msg), "ps4os: cannot start %s (0x%08x)", title_id, (unsigned)rc);
        notify(msg);
    }
}

static int kb_handles[8], kb_count = 0, kb_active = -1;
static int mouse_handles[8], mouse_count = 0, mouse_active = -1;
static uint8_t KB_PREV[128];
static int KB_REPEAT_HID = 0;
static uint64_t KB_REPEAT_NEXT = 0;
static uint32_t MOUSE_BUTTONS = 0;

static void usb_input_init(int32_t user) {
    int32_t users[4];
    int nusers = 0;
    users[nusers++] = user;
    users[nusers++] = ORBIS_USER_SERVICE_USER_ID_SYSTEM;
    OrbisUserServiceLoginUserIdList list;
    memset(&list, 0, sizeof(list));
    if (sceUserServiceGetLoginUserIdList(&list) >= 0) {
        for (int i = 0; i < ORBIS_USER_SERVICE_MAX_LOGIN_USERS && nusers < 4; i++) {
            if (list.userId[i] >= 0 && list.userId[i] != user) users[nusers++] = list.userId[i];
        }
    }

    int kload = sceSysmoduleLoadModule(ORBIS_SYSMODULE_KEYBOARD);
    int kinit = sceKeyboardInit();
    log_line("keyboard: load 0x%x init 0x%x", (unsigned)kload, (unsigned)kinit);
    for (int u = 0; u < nusers; u++) {
        for (int idx = 0; idx < 2 && kb_count < 8; idx++) {
            int h = sceKeyboardOpen(users[u], 0, idx, NULL);
            log_line("keyboard open user 0x%x idx %d -> 0x%x", (unsigned)users[u], idx, (unsigned)h);
            if (h >= 0) kb_handles[kb_count++] = h;
        }
    }

    int mload = sceSysmoduleLoadModule(ORBIS_SYSMODULE_MOUSE);
    int minit = sceMouseInit();
    log_line("mouse: load 0x%x init 0x%x", (unsigned)mload, (unsigned)minit);
    for (int u = 0; u < nusers; u++) {
        for (int idx = 0; idx < 2 && mouse_count < 8; idx++) {
            int h = sceMouseOpen(users[u], 0, idx, NULL);
            log_line("mouse open user 0x%x idx %d -> 0x%x", (unsigned)users[u], idx, (unsigned)h);
            if (h >= 0) mouse_handles[mouse_count++] = h;
        }
    }
}

/* USB HID usage code -> character (US layout) */
static int hid_to_char(int hid, int shift, int caps, int numlock) {
    static const char digits_shifted[] = ")!@#$%^&*(";
    if (hid >= 4 && hid <= 29) {
        int ch = 'a' + hid - 4;
        return (shift != caps) ? ch - 'a' + 'A' : ch;
    }
    if (hid >= 30 && hid <= 39) {
        int digit = (hid == 39) ? 0 : hid - 29;
        return shift ? digits_shifted[digit] : '0' + digit;
    }
    if (hid >= 89 && hid <= 98 && numlock) return hid == 98 ? '0' : '1' + hid - 89;
    switch (hid) {
        case 44: return ' ';
        case 45: return shift ? '_' : '-';
        case 46: return shift ? '+' : '=';
        case 47: return shift ? '{' : '[';
        case 48: return shift ? '}' : ']';
        case 49: return shift ? '|' : '\\';
        case 51: return shift ? ':' : ';';
        case 52: return shift ? '"' : '\'';
        case 53: return shift ? '~' : '`';
        case 54: return shift ? '<' : ',';
        case 55: return shift ? '>' : '.';
        case 56: return shift ? '?' : '/';
        case 84: return '/';
        case 85: return '*';
        case 86: return '-';
        case 87: return '+';
        case 99: return numlock ? '.' : 0;
    }
    return 0;
}

static void kb_key_down(int hid, uint32_t mods, uint32_t locks) {
    int shift = (mods & (ORBIS_KEYBOARD_MOD_LEFT_SHIFT | ORBIS_KEYBOARD_MOD_RIGHT_SHIFT)) != 0;
    int caps = (locks & ORBIS_KEYBOARD_CAPS_LOCK) != 0;
    int numlock = (locks & ORBIS_KEYBOARD_NUM_LOCK) != 0;

    g_kb_ok = 1;

    /* global keys: F1 or Menu toggles the start menu, Esc closes things */
    if (hid == 58 || hid == 101) { START_OPEN = !START_OPEN; return; }
    if (hid == 41) {
        if (KB_OPEN) kb_close();
        else START_OPEN = 0;
        return;
    }

    /* snake: arrows or WASD turn, Enter or Space starts */
    if (FOCUS == K_GAME && WINS[K_GAME].open && !WINS[K_GAME].min) {
        if (hid == 82 || hid == 26) { if (SNK_DIR != 2) SNK_DIR = 0; return; }
        if (hid == 79 || hid == 7) { if (SNK_DIR != 3) SNK_DIR = 1; return; }
        if (hid == 81 || hid == 22) { if (SNK_DIR != 0) SNK_DIR = 2; return; }
        if (hid == 80 || hid == 4) { if (SNK_DIR != 1) SNK_DIR = 3; return; }
        if (hid == 40 || hid == 44) {
            if (SNK_STATE != 1) { snk_reset(); SNK_STATE = 1; }
            return;
        }
    }

    int ch = hid_to_char(hid, shift, caps, numlock);

    /* calculator: digits and operators */
    if (FOCUS == K_CALC && WINS[K_CALC].open && !WINS[K_CALC].min) {
        if (hid == 40 || hid == 88) { calc_press('='); return; }
        if (hid == 76) { calc_press('C'); return; }
        if (ch && strchr("0123456789.+-*/", ch)) { calc_press((char)ch); return; }
        if (ch == 'c' || ch == 'C') { calc_press('C'); return; }
    }

    /* terminal: type directly */
    if (FOCUS == K_TERM && WINS[K_TERM].open && !WINS[K_TERM].min) {
        if (hid == 40) { term_input_enter(); return; }
        if (hid == 42) { term_input_bsp(); return; }
        if (hid == 76) { term_input_clear(); return; }
        if (ch) { term_input_char((char)ch); return; }
    }
}

static void kb_apply(const OrbisKeyboardData *d) {
    uint8_t now[128];
    memset(now, 0, sizeof(now));
    int nk = d->nkeys;
    if (nk < 0) nk = 0;
    if (nk > 32) nk = 32;
    for (int i = 0; i < nk; i++) {
        int hid = d->keycodes[i];
        if (hid >= 4 && hid < 128) now[hid] = 1;
    }
    for (int hid = 4; hid < 128; hid++) {
        if (now[hid] && !KB_PREV[hid]) {
            kb_key_down(hid, d->mods, d->locks);
            KB_REPEAT_HID = (hid == 42) ? hid : 0;
            KB_REPEAT_NEXT = rtc_now_ticks() + 450000ULL;
        } else if (!now[hid] && KB_PREV[hid]) {
            if (KB_REPEAT_HID == hid) KB_REPEAT_HID = 0;
        }
    }
    memcpy(KB_PREV, now, sizeof(now));
}

static void kb_update(void) {
    if (kb_count == 0) return;
    if (kb_active < 0) {
        for (int i = 0; i < kb_count; i++) {
            OrbisKeyboardData d, s[4];
            memset(&d, 0, sizeof(d));
            memset(s, 0, sizeof(s));
            int rs = sceKeyboardReadState(kb_handles[i], &d);
            int peek = (rs >= 0 && (d.mods || d.keycodes[0] || d.keycodes[1]));
            int n = ps4_kb_stream(kb_handles[i], s, 4);
            if (n > 4) n = 4;
            if (!peek && n <= 0) continue;
            kb_active = i;
            log_line("keyboard: handle %d gives data", i);
            for (int k = 0; k < n; k++) kb_apply(&s[k]);
            if (n <= 0 && peek) kb_apply(&d);
            break;
        }
        if (kb_active < 0) return;
    } else {
        OrbisKeyboardData s[8];
        memset(s, 0, sizeof(s));
        int n = ps4_kb_stream(kb_handles[kb_active], s, 8);
        if (n > 8) n = 8;
        if (n > 0) {
            for (int k = 0; k < n; k++) kb_apply(&s[k]);
        } else {
            OrbisKeyboardData d;
            memset(&d, 0, sizeof(d));
            if (sceKeyboardReadState(kb_handles[kb_active], &d) >= 0) kb_apply(&d);
        }
    }
    /* the keyboard does not repeat by itself; repeat Backspace */
    if (KB_REPEAT_HID && KB_PREV[KB_REPEAT_HID] && g_tick_ok) {
        uint64_t now = rtc_now_ticks();
        if (now >= KB_REPEAT_NEXT) {
            if (FOCUS == K_TERM && WINS[K_TERM].open && !WINS[K_TERM].min) term_input_bsp();
            KB_REPEAT_NEXT = now + 45000ULL;
        }
    }
}

/* click on the on-screen keyboard with the usb mouse */
static void kb_mouse_click(int mx, int my) {
    if (mx >= KB_X + KB_W - 20 && mx < KB_X + KB_W - 6 && my >= KB_Y + 4 && my < KB_Y + 18) {
        kb_close();
        return;
    }
    for (int r = 0; r < 6; r++) {
        int ky = KB_Y + 24 + r * KB_KEY_STEP;
        if (my < ky || my >= ky + KB_KEY_H) continue;
        for (int c = 0; c < KB_ROW_LEN[r]; c++) {
            int kx = kb_key_x(r, c);
            int kw = KB_ROWS[r][c].w * KB_KEY_W - 2;
            if (mx >= kx && mx < kx + kw) {
                KB_ROW = r;
                KB_COL = c;
                kb_press();
                return;
            }
        }
        return;
    }
}

static void mouse_apply(const MouseData *md, int n) {
    for (int i = 0; i < n; i++) {
        const MouseData *m = &md[i];
        if (!m->connected) continue;
        g_mouse_ok = 1;
        if (m->x || m->y) {
            MOUSE_X += m->x / 2;
            MOUSE_Y += m->y / 2;
            if (MOUSE_X < 0) MOUSE_X = 0;
            if (MOUSE_Y < 0) MOUSE_Y = 0;
            if (MOUSE_X > W - 24) MOUSE_X = W - 24;
            if (MOUSE_Y > H - 36) MOUSE_Y = H - 36;
        }
        int mx = MOUSE_X + 10, my = MOUSE_Y + 16;
        uint32_t changed = m->buttons ^ MOUSE_BUTTONS;
        if (DRAG_SRC == 1 && DRAG_WIN >= 0 && (m->buttons & 1u)) drag_update(mx, my);
        if (changed & 1u) {
            if (m->buttons & 1u) {
                if (KB_OPEN) kb_mouse_click(mx, my);
                else { DRAG_SRC = 1; press_at(mx, my); }
            } else if (DRAG_SRC == 1) {
                DRAG_WIN = -1;
                DRAG_MODE = 0;
                DRAG_SRC = 0;
            }
        }
        if (changed & 2u) {
            if (m->buttons & 2u) {
                int k = window_at(mx, my);
                if (k >= 0) close_window(k);
                else START_OPEN = 0;
            }
        }
        if (changed & 4u) {
            if (m->buttons & 4u) START_OPEN = !START_OPEN;
        }
        if (changed & 8u) {
            if (m->buttons & 8u) { if (KB_OPEN) kb_close(); else START_OPEN = 0; }
        }
        MOUSE_BUTTONS = m->buttons;
    }
}

static void mouse_update(void) {
    if (mouse_count == 0) return;
    MouseData md[8];
    if (mouse_active >= 0) {
        memset(md, 0, sizeof(md));
        int n = sceMouseRead(mouse_handles[mouse_active], md, 8);
        if (n < 0) {
            mouse_active = -1;
            MOUSE_BUTTONS = 0;
            return;
        }
        if (n > 8) n = 8;
        if (n > 0) mouse_apply(md, n);
        return;
    }
    for (int i = 0; i < mouse_count; i++) {
        memset(md, 0, sizeof(md));
        int n = sceMouseRead(mouse_handles[i], md, 8);
        if (n <= 0) continue;
        if (n > 8) n = 8;
        int any = 0;
        for (int k = 0; k < n; k++) if (md[k].connected) any = 1;
        if (!any) continue;
        mouse_active = i;
        log_line("mouse: handle %d gives data", i);
        mouse_apply(md, n);
        return;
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
    g_user = user;
    int pr = scePadInit();
    log_line("PadInit -> 0x%x", (unsigned)pr);
    int pad = scePadOpen(user, 0, 0, 0);
    log_line("PadOpen -> %d (0x%x)", pad, (unsigned)pad);
    return pad;
}

static void move_pointer(int lx, int ly, uint32_t buttons) {
    const int dz = 32;
    int div = (g_cursor_speed == 0) ? 60 : (g_cursor_speed == 2 ? 20 : 36);
    int stepx = 0, stepy = 0;
    if (lx < 128 - dz) stepx = -(((128 - dz) - lx) / div + 1);
    else if (lx > 128 + dz) stepx = ((lx - (128 + dz)) / div + 1);
    if (ly < 128 - dz) stepy = -(((128 - dz) - ly) / div + 1);
    else if (ly > 128 + dz) stepy = ((ly - (128 + dz)) / div + 1);
    if (buttons & ORBIS_PAD_BUTTON_LEFT) stepx -= 3;
    if (buttons & ORBIS_PAD_BUTTON_RIGHT) stepx += 3;
    if (buttons & ORBIS_PAD_BUTTON_UP) stepy -= 3;
    if (buttons & ORBIS_PAD_BUTTON_DOWN) stepy += 3;
    MOUSE_X += stepx;
    MOUSE_Y += stepy;
    if (MOUSE_X < 0) MOUSE_X = 0;
    if (MOUSE_Y < 0) MOUSE_Y = 0;
    if (MOUSE_X > W - 24) MOUSE_X = W - 24;
    if (MOUSE_Y > H - 36) MOUSE_Y = H - 36;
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

    {
        /* snake: D-pad turns the snake, X starts it (handled as a click below) */
        if (FOCUS == K_GAME && WINS[K_GAME].open && !WINS[K_GAME].min) {
            if (newly & ORBIS_PAD_BUTTON_UP) { if (SNK_DIR != 2) SNK_DIR = 0; }
            if (newly & ORBIS_PAD_BUTTON_RIGHT) { if (SNK_DIR != 3) SNK_DIR = 1; }
            if (newly & ORBIS_PAD_BUTTON_DOWN) { if (SNK_DIR != 0) SNK_DIR = 2; }
            if (newly & ORBIS_PAD_BUTTON_LEFT) { if (SNK_DIR != 1) SNK_DIR = 3; }
            buttons &= ~(ORBIS_PAD_BUTTON_UP | ORBIS_PAD_BUTTON_DOWN | ORBIS_PAD_BUTTON_LEFT | ORBIS_PAD_BUTTON_RIGHT);
        }
    }
    move_pointer(pd.leftStick.x, pd.leftStick.y, buttons);
    int mx = MOUSE_X + 10, my = MOUSE_Y + 16;
    if (newly & ORBIS_PAD_BUTTON_CROSS) { DRAG_SRC = 0; press_at(mx, my); }
    if (DRAG_SRC == 0) {
        if (buttons & ORBIS_PAD_BUTTON_CROSS) {
            if (DRAG_WIN >= 0) drag_update(mx, my);
        } else {
            DRAG_WIN = -1;
            DRAG_MODE = 0;
        }
    }
    if (newly & ORBIS_PAD_BUTTON_CIRCLE) {
        int k = window_at(mx, my);
        if (k >= 0) close_window(k);
        else START_OPEN = 0;
    }
    if (newly & ORBIS_PAD_BUTTON_TRIANGLE) {
        if (FOCUS == K_TERM && WINS[K_TERM].open) kb_open();
    }
    if (newly & ORBIS_PAD_BUTTON_OPTIONS) {
        START_OPEN = !START_OPEN;
    }
}

/* ---- main ---- */

int main(void) {
    log_open();
    log_line("ps4os system " VERSION_STR ": start");

    settings_load();
    tasks_init();
    rfs_seed();
    calc_reset();
    snk_reset();
    term_reset();
    {
        const char *w = "ps4os " VERSION_STR " ready. Type 'help'.";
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
    usb_input_init(g_user);
    fapps_setup();

    screen_t s;
    if (init_screen(&s) != 0) {
        log_line("ps4os: init failed; retrying forever");
        for (;;) sceKernelUsleep(500000);
    }
    log_line("video %ux%u ready (ui %dx%d, scale %u)",
             (unsigned)s.width, (unsigned)s.height, W, H,
             (unsigned)(s.width / W));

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

    /* run the boot script /data/ps4os/boot.rc before the desktop is shown */
    boot_rc_run();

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
    int flip_warned = 0;
    int scan_tick = 0;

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
        kb_update();
        mouse_update();

        /* look again in /data/ps4os/apps about every 5 seconds */
        if (++scan_tick >= 300) {
            scan_tick = 0;
            fapps_scan();
        }

        tasks_tick();
        if (WINS[K_GAME].open && !WINS[K_GAME].min && SNK_STATE == 1) {
            if (++SNK_TICKS >= 10) { SNK_TICKS = 0; snk_step(); }
        }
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
