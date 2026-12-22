/*
 * ps4os - screen test app (foreground fake PKG).
 *
 * The userland payload version (../screen_test) can open libSceVideoOut but
 * the home menu keeps drawing on the TV, so no image shows. This app runs
 * from the home menu as a normal (fake-signed) application and owns the
 * display while it runs.
 *
 * Draws a small ps4os image directly into PS4 VideoOut buffers (linear
 * A8B8G8R8, CPU-written garlic memory) and shows it on the TV for ~20 s.
 * Then it closes VideoOut, returns to the home menu and shows a notification.
 *
 * It also writes a short log to /data/ps4os-screen.log (best effort).
 *
 * Build: see README.md (needs the OpenOrbis PS4 toolchain).
 */

#include <fcntl.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include <orbis/SystemService.h>
#include <orbis/VideoOut.h>
#include <orbis/_types/kernel.h>
#include <orbis/_types/video.h>
#include <orbis/libkernel.h>

#define LOGFILE "/data/ps4os-screen.log"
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

/* ---- colours: 0xAABBGGRR (A8B8G8R8) ---- */

#define RGB(r, g, b) ((uint32_t)(r) | ((uint32_t)(g) << 8) | ((uint32_t)(b) << 16) | 0xff000000u)
#define COL_BG RGB(0x16, 0x18, 0x2e)
#define COL_TOPBAR RGB(0x2a, 0x2d, 0x55)
#define COL_WINDOW RGB(0x20, 0x24, 0x42)
#define COL_TITLE RGB(0x35, 0x3a, 0x6e)
#define COL_ACCENT RGB(0x35, 0xc9, 0xf0)
#define COL_TEXT RGB(0xf2, 0xf5, 0xff)
#define COL_SHADOW RGB(0x08, 0x0a, 0x18)
#define COL_TRACK RGB(0x0e, 0x10, 0x22)

/* ---- tiny 5x7 font: only the glyphs needed for "ps4os" ---- */

static const uint8_t glyph_p[7] = {0x0e, 0x11, 0x11, 0x1e, 0x10, 0x10, 0x10};
static const uint8_t glyph_s[7] = {0x0f, 0x10, 0x10, 0x0e, 0x01, 0x01, 0x1e};
static const uint8_t glyph_4[7] = {0x02, 0x06, 0x0a, 0x12, 0x1f, 0x02, 0x02};
static const uint8_t glyph_o[7] = {0x00, 0x0e, 0x11, 0x11, 0x11, 0x0e, 0x00};

static const uint8_t *glyph_for(char c) {
    switch (c) {
        case 'p': return glyph_p;
        case 's': return glyph_s;
        case '4': return glyph_4;
        case 'o': return glyph_o;
        default: return 0;
    }
}

/* ---- framebuffer drawing ---- */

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

static uint32_t *row_ptr(screen_t *s, int index, uint32_t y) {
    return s->buffers[index] + (size_t)y * s->width;
}

static void fill_rect(screen_t *s, int index, int32_t x, int32_t y, int32_t w, int32_t h, uint32_t color) {
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > (int32_t)s->width) w = (int32_t)s->width - x;
    if (y + h > (int32_t)s->height) h = (int32_t)s->height - y;
    for (int32_t j = 0; j < h; j++) {
        uint32_t *row = row_ptr(s, index, (uint32_t)(y + j));
        for (int32_t i = 0; i < w; i++) row[x + i] = color;
    }
}

static void draw_text(screen_t *s, int index, int32_t x, int32_t y, const char *text, int32_t scale, uint32_t color) {
    int32_t pen = x;
    for (const char *c = text; *c; c++) {
        const uint8_t *g = glyph_for(*c);
        if (!g) { pen += scale * 3; continue; }
        for (int32_t r = 0; r < 7; r++) {
            for (int32_t col = 0; col < 5; col++) {
                if (g[r] & (1u << (4 - col))) {
                    fill_rect(s, index, pen + col * scale, y + r * scale, scale, scale, color);
                }
            }
        }
        pen += scale * 6;
    }
}

static void draw_scene(screen_t *s, int index) {
    const int32_t w = (int32_t)s->width;
    const int32_t h = (int32_t)s->height;

    /* background + top bar */
    fill_rect(s, index, 0, 0, w, h, COL_BG);
    fill_rect(s, index, 0, 0, w, h / 20, COL_TOPBAR);

    /* two desktop windows */
    int32_t win_w = w / 3;
    int32_t win_h = h / 3;
    fill_rect(s, index, w / 10, h / 5, win_w, win_h, COL_SHADOW);
    fill_rect(s, index, w / 10, h / 5, win_w - 6, win_h - 6, COL_WINDOW);
    fill_rect(s, index, w / 10, h / 5, win_w - 6, (win_h - 6) / 8, COL_TITLE);

    fill_rect(s, index, w - w / 10 - win_w, h / 3, win_w, win_h, COL_SHADOW);
    fill_rect(s, index, w - w / 10 - win_w, h / 3, win_w - 6, win_h - 6, COL_WINDOW);
    fill_rect(s, index, w - w / 10 - win_w, h / 3, win_w - 6, (win_h - 6) / 8, COL_TITLE);

    /* big "ps4os" logo, with a shadow */
    int32_t scale = h / 90;
    if (scale < 4) scale = 4;
    const char *logo = "ps4os";
    int32_t logo_w = (int32_t)strlen(logo) * scale * 6 - scale;
    int32_t lx = (w - logo_w) / 2;
    int32_t ly = h / 2 - scale * 3;
    draw_text(s, index, lx + scale, ly + scale, logo, scale, COL_SHADOW);
    draw_text(s, index, lx, ly, logo, scale, COL_TEXT);

    /* accent underline */
    fill_rect(s, index, lx, ly + scale * 9, logo_w, scale / 2, COL_ACCENT);

    /* progress bar track */
    fill_rect(s, index, w / 12, h - h / 9, w - w / 6, h / 32, COL_TRACK);
}

static void draw_progress(screen_t *s, int index, int32_t fraction_1000) {
    const int32_t w = (int32_t)s->width;
    const int32_t h = (int32_t)s->height;
    const int32_t track_x = w / 12;
    const int32_t track_y = h - h / 9;
    const int32_t track_w = w - w / 6;
    const int32_t bar_h = h / 32;
    int32_t bar_w = (track_w * fraction_1000) / 1000;
    fill_rect(s, index, track_x, track_y, track_w, bar_h, COL_TRACK);
    fill_rect(s, index, track_x, track_y, bar_w, bar_h, COL_ACCENT);
}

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
        snprintf(msg, sizeof(msg), "ps4os screen: sceVideoOutOpen failed (0x%x)", (unsigned)s->handle);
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
        snprintf(msg, sizeof(msg), "ps4os screen: AllocateDirectMemory failed (0x%x)", (unsigned)r);
        notify(msg);
        return -1;
    }

    r = sceKernelMapDirectMemory(&s->mapped, s->mapped_size, PROT_CPU_RW_GPU_RW, 0, s->dmem, DMEM_ALIGNMENT);
    log_line("MapDirectMemory -> 0x%x (addr %p)", (unsigned)r, s->mapped);
    if (r != 0) {
        char msg[128];
        snprintf(msg, sizeof(msg), "ps4os screen: MapDirectMemory failed (0x%x)", (unsigned)r);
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
        snprintf(msg, sizeof(msg), "ps4os screen: RegisterBuffers failed (0x%x)", (unsigned)r);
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

int main(void) {
    log_open();
    log_line("ps4os screen app: start");

    screen_t s;
    if (init_screen(&s) != 0) {
        log_line("ps4os screen app: init failed");
        shutdown_screen(&s);
        return 1;
    }

    /* Draw the static scene once into both buffers. */
    draw_scene(&s, 0);
    draw_scene(&s, 1);

    /* Show the ps4os screen for about 20 seconds (1200 frames at 60 Hz). */
    const int total_frames = 1200;
    int flips = 0;
    for (int frame = 0; frame < total_frames; frame++) {
        int index = frame % BUFFER_COUNT;
        draw_progress(&s, index, (frame * 1000) / total_frames);
        __sync_synchronize();

        int r = sceVideoOutSubmitFlip(s.handle, index, FLIP_VSYNC, frame);
        if (frame < 3 || frame == total_frames - 1 || r != 0) {
            log_line("SubmitFlip(frame=%d, buf=%d) -> 0x%x", frame, index, (unsigned)r);
        }
        if (r != 0) {
            char msg[128];
            snprintf(msg, sizeof(msg), "ps4os screen: SubmitFlip failed (0x%x)", (unsigned)r);
            notify(msg);
            break;
        }
        flips++;
        if (frame == 0) {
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
                if (frame == 0) sceKernelUsleep(16667);
            }
        } else {
            sceKernelUsleep(16667);
        }
    }
    log_line("loop done, flips=%d", flips);

    /* Let the last frame reach the screen before closing. */
    sceKernelUsleep(100000);
    shutdown_screen(&s);
    log_line("ps4os screen app: closed VideoOut");

    notify("ps4os screen test OK\nDrawn to the PS4 framebuffer via VideoOut.");
    log_line("ps4os screen app: done");
    if (g_log) fclose(g_log);

    /* Returning from main makes the PS4 shell show CE-34878-0 ("An error has
       occurred in the following application") at the end of the app. Other
       homebrew apps end through SystemService's "exit" command instead. */
    sceSystemServiceLoadExec("exit", 0);
    /* Should not return. Never go back through the C runtime here. */
    for (;;) sceKernelUsleep(500000);
    return 0;
}
