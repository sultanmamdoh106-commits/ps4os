/*
 * ps4os - boot application (foreground fake PKG) for PS4.
 *
 * This app only boots the ps4os system:
 *   1. draws the ps4os boot screen (logo + progress bar)
 *   2. releases VideoOut
 *   3. starts the installed ps4os system app (TITLE_ID PSYS00001) through
 *      the system's launcher service (sceLncUtil)
 *   4. ends itself cleanly (sceSystemServiceLoadExec "exit")
 *
 * If the system app is not installed or the launch fails, it shows the error
 * code on the TV and on a notification, and retries. It never crashes out of
 * main.
 */

#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <orbis/SystemService.h>
#include <orbis/UserService.h>
#include <orbis/VideoOut.h>
#include <orbis/_types/kernel.h>
#include <orbis/_types/sys_service.h>
#include <orbis/_types/user.h>
#include <orbis/_types/video.h>
#include <orbis/libkernel.h>

#include "font.h"

#define LOGFILE "/data/ps4os-boot.log"
#define SYSTEM_TITLE_ID "PSYS00001"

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

/* launcher service (libSceLncUtil) - only LaunchApp is in the SDK header */
extern int32_t sceLncUtilInitialize(void);
extern int32_t sceLncUtilSetAppFocus(uint32_t app_id, int32_t flag);

/* ---- GoldHEN Plugins SDK (syscall 500) ----
 * The launch service only accepts a call from a system process. A normal app
 * gets SCE_LNC_UTIL_ERROR_NOT_ALLOWED (0x8094000f). GoldHEN's jailbreak
 * (command 2) gives this process system credentials, so the launch is allowed.
 */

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
    sigaction(SIGSYS, &ignore, NULL); /* without GoldHEN, syscall 500 raises SIGSYS */
    memset(&backup, 0, sizeof(backup));
    long rc = goldhen_sdk_cmd(2, &backup, &error);
    log_line("goldhen jailbreak (cmd 2) -> %ld errno=%d", rc, error);
    return (rc == 0 && error == 0) ? 0 : -1;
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
#define BG 4
#define BG2 5
#define PANEL 6
#define PANEL_HI 7
#define ACCENT 13
#define TERM_FG 19
#define RED 11

static const uint32_t PALETTE_RGB[21] = {
    RGB(V6(0),V6(0),V6(0)),       /* 0 BLACK */
    RGB(V6(63),V6(63),V6(63)),    /* 1 WHITE */
    RGB(V6(48),V6(52),V6(56)),    /* 2 LGRAY */
    RGB(V6(24),V6(28),V6(36)),    /* 3 DGRAY */
    RGB(V6(10),V6(22),V6(44)),    /* 4 BG */
    RGB(V6(4),V6(12),V6(28)),     /* 5 BG2 */
    RGB(V6(20),V6(32),V6(52)),    /* 6 PANEL */
    RGB(V6(46),V6(62),V6(86)),    /* 7 PANEL_HI */
    RGB(V6(60),V6(60),V6(56)),    /* 8 */
    RGB(V6(16),V6(44),V6(60)),    /* 9 */
    RGB(V6(34),V6(42),V6(52)),    /* 10 */
    RGB(V6(58),V6(18),V6(18)),    /* 11 RED */
    RGB(V6(6),V6(10),V6(16)),     /* 12 */
    RGB(V6(20),V6(58),V6(60)),    /* 13 ACCENT */
    RGB(V6(28),V6(58),V6(28)),    /* 14 */
    RGB(V6(60),V6(54),V6(18)),    /* 15 */
    RGB(V6(24),V6(56),V6(60)),    /* 16 */
    RGB(V6(52),V6(40),V6(12)),    /* 17 */
    RGB(V6(4),V6(6),V6(10)),      /* 18 */
    RGB(V6(40),V6(58),V6(36)),    /* 19 TERM_FG */
    RGB(V6(22),V6(26),V6(34)),    /* 20 */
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
        log_line("boot: sceVideoOutOpen failed (0x%x)", (unsigned)s->handle);
        return -1;
    }

    OrbisVideoOutResolutionStatus res;
    memset(&res, 0, sizeof(res));
    int rr = sceVideoOutGetResolutionStatus(s->handle, &res);
    if (rr == 0 && res.width && res.height) {
        s->width = res.width;
        s->height = res.height;
    } else {
        s->width = 1920;
        s->height = 1080;
    }
    log_line("resolution %ux%u", (unsigned)s->width, (unsigned)s->height);

    size_t buffer_size = (size_t)s->width * s->height * BYTES_PER_PIXEL;
    size_t stride = align_up(buffer_size, DMEM_ALIGNMENT);
    s->mapped_size = stride * BUFFER_COUNT;

    int r = sceKernelAllocateDirectMemory(0, (off_t)sceKernelGetDirectMemorySize(), s->mapped_size,
                                          DMEM_ALIGNMENT, WC_GARLIC, &s->dmem);
    log_line("AllocateDirectMemory(%u) -> 0x%x", (unsigned)s->mapped_size, (unsigned)r);
    if (r != 0) return -1;

    r = sceKernelMapDirectMemory(&s->mapped, s->mapped_size, PROT_CPU_RW_GPU_RW, 0, s->dmem, DMEM_ALIGNMENT);
    log_line("MapDirectMemory -> 0x%x", (unsigned)r);
    if (r != 0) return -1;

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
    if (r < 0) return -1;

    r = sceKernelCreateEqueue(&s->equeue, "ps4os boot flips");
    log_line("CreateEqueue -> 0x%x", (unsigned)r);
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
    memset(s, 0, sizeof(*s));
    s->handle = -1;
    s->dmem = -1;
}

static void blit_full(screen_t *s, int index) {
    uint32_t *buf = s->buffers[index];
    uint32_t outw = s->width, outh = s->height;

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

    for (int y = 0; y < H; y++) {
        for (int x = 0; x < W; x++) {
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

static int present_full(screen_t *s, int frame) {
    blit_full(s, 0);
    blit_full(s, 1);
    int index = frame & 1;
    __sync_synchronize();
    if (sceVideoOutSubmitFlip(s->handle, index, FLIP_VSYNC, frame) != 0) return -1;
    wait_flip(s);
    return 0;
}

/* ---- boot screen ---- */

#define BOOT_FRAMES 45

static void draw_boot(int f) {
    clearbuf(BG);
    fill_rect(0, 0, W, 10, BG2);
    fill_rect(0, H - 10, W, 10, BG2);
    text_scaled((W - 5 * 6 * 2) / 2, 54, "ps4os", WHITE, 2);
    text_centered(W / 2, 84, "boot", ACCENT);
    text_centered(W / 2, 104, "starting the ps4os system ...", LGRAY);

    fill_rect(50, 130, 220, 10, PANEL);
    rect(50, 130, 220, 10, PANEL_HI);
    int p = f * 216 / BOOT_FRAMES;
    if (p > 216) p = 216;
    if (p > 0) fill_rect(52, 132, p, 6, ACCENT);

    if (f > BOOT_FRAMES / 2) text_centered(W / 2, 150, "loading system app PSYS00001", TERM_FG);
}

/* Error screen (shown when the system app cannot be started). */
static int show_error_screen(screen_t *s, int frame, int32_t rc, int tries) {
    char msg[64];
    snprintf(msg, sizeof(msg), "launch failed: 0x%08x", (unsigned)rc);
    char msg2[64];
    snprintf(msg2, sizeof(msg2), "tries: %d", tries);
    clearbuf(BG);
    text_scaled((W - 5 * 6 * 2) / 2, 40, "ps4os", WHITE, 2);
    text_centered(W / 2, 72, "boot: cannot start the system app", RED);
    text_centered(W / 2, 90, msg, WHITE);
    text_centered(W / 2, 104, msg2, LGRAY);
    text_centered(W / 2, 128, "install ps4os_system.pkg and retry", LGRAY);
    text_centered(W / 2, 142, "close this app with PS button", LGRAY);
    return present_full(s, frame);
}

/* ---- main ---- */

int main(void) {
    log_open();
    log_line("ps4os boot 0.2.0: start");

    OrbisUserServiceInitializeParams up;
    memset(&up, 0, sizeof(up));
    up.priority = ORBIS_KERNEL_PRIO_FIFO_LOWEST;
    int ur = sceUserServiceInitialize(&up);
    int32_t user = -1;
    int ur2 = sceUserServiceGetForegroundUser(&user);
    log_line("UserServiceInit -> 0x%x, GetForegroundUser -> 0x%x (user=%d)",
             (unsigned)ur, (unsigned)ur2, user);
    if (ur2 != 0 || user < 0) {
        user = -1;
        int ur3 = sceUserServiceGetInitialUser(&user);
        log_line("GetInitialUser -> 0x%x (user=%d)", (unsigned)ur3, user);
    }
    if (user < 0) user = 0;

    screen_t s;
    int have_screen = (init_screen(&s) == 0);
    if (!have_screen) log_line("boot: screen init failed; booting without splash");

    /* boot splash */
    if (have_screen) {
        for (int f = 0; f < BOOT_FRAMES; f++) {
            draw_boot(f);
            if (present_full(&s, f) != 0) {
                log_line("boot: flip failed at frame %d", f);
                break;
            }
            if (f == 0) sceSystemServiceHideSplashScreen();
        }
        /* release the screen before the system app opens VideoOut */
        shutdown_screen(&s);
        sceKernelUsleep(300000);
        log_line("boot: screen released");
    }

    /* start the ps4os system app through the launcher service */
    int32_t init_rc = sceLncUtilInitialize();
    log_line("sceLncUtilInitialize -> 0x%08x", (unsigned)init_rc);

    LncAppParam param;
    memset(&param, 0, sizeof(param));
    param.size = sizeof(param);
    param.user_id = (uint32_t)user;
    param.app_opt = 0;
    param.crash_report = 0;
    param.LaunchAppCheck_flag = LaunchApp_SkipSystemUpdate;

    goldhen_jailbreak();

    int32_t rc = -1;
    int tries = 0;
    int launched = 0;
    for (tries = 1; tries <= 3; tries++) {
        rc = sceLncUtilLaunchApp(SYSTEM_TITLE_ID, NULL, &param);
        log_line("sceLncUtilLaunchApp(%s) try %d -> 0x%08x (%d)",
                 SYSTEM_TITLE_ID, tries, (unsigned)rc, rc);
        if (rc >= 0) { launched = 1; break; }
        /* 0x80940010: another big app (this one) is running; the system closes
           it and then starts the requested title. */
        if ((uint32_t)rc == 0x80940010u) { launched = 1; break; }
        sceKernelUsleep(1500000);
    }

    if (launched) {
        int32_t fr = sceLncUtilSetAppFocus((uint32_t)rc, 0);
        log_line("sceLncUtilSetAppFocus(%d) -> 0x%08x", rc, (unsigned)fr);
        notify("ps4os boot: starting system");
        sceKernelUsleep(1200000);
        log_line("boot: system launched; exiting boot app");
        if (g_log) fclose(g_log);
        g_log = NULL;
        /* End this app cleanly. Returning from main makes the shell show
           CE-34878-0, so end through SystemService like other homebrew. */
        sceSystemServiceLoadExec("exit", 0);
        for (;;) sceKernelUsleep(500000);
    }

    /* launch failed: tell the user on the TV and retry forever */
    {
        char msg[128];
        snprintf(msg, sizeof(msg), "ps4os boot: cannot start %s (0x%08x)", SYSTEM_TITLE_ID, (unsigned)rc);
        log_line("%s", msg);
        notify(msg);
    }
    /* the boot screen released the screen above; open it again for the error screen */
    have_screen = (init_screen(&s) == 0);
    for (int f = 0;; f++) {
        if (have_screen) show_error_screen(&s, 1000 + f, rc, tries - 1);
        /* retry once per screen refresh */
        rc = sceLncUtilLaunchApp(SYSTEM_TITLE_ID, NULL, &param);
        log_line("retry sceLncUtilLaunchApp -> 0x%08x", (unsigned)rc);
        if (rc >= 0 || (uint32_t)rc == 0x80940010u) {
            if (rc >= 0) sceLncUtilSetAppFocus((uint32_t)rc, 0);
            log_line("boot: system launched on retry; exiting boot app");
            if (g_log) fclose(g_log);
            g_log = NULL;
            sceSystemServiceLoadExec("exit", 0);
            for (;;) sceKernelUsleep(500000);
        }
        sceKernelUsleep(3000000);
    }
    return 0;
}
