/*
 * ps4os - screen test payload (step 2: framebuffer).
 *
 * Draws a small ps4os desktop image directly into PS4 VideoOut buffers
 * (linear A8B8G8R8, CPU-written garlic memory) and shows it on the TV for
 * about 10 seconds. Then it closes VideoOut, returns to the PS4 menu and
 * shows a notification with the result.
 *
 * No shaders / GPU commands are used: only libSceVideoOut + direct memory.
 * Build: see ps4/README.md (needs ps4-payload-sdk).
 */

#include <dlfcn.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/types.h>

#define LOG(...) do { fprintf(stderr, __VA_ARGS__); fprintf(stderr, "\n"); fflush(stderr); } while (0)

/* ---- kernel / VideoOut types (kept local so we need no extra headers) ---- */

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

/* ---- libSceVideoOut (resolved at runtime with dlopen/dlsym) ---- */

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
    SceKernelEqueue equeue;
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

/* ---- notification helper (also used to report errors on the TV) ---- */

static void notify(const char *message) {
    notify_request_t req;
    memset(&req, 0, sizeof(req));
    strncpy(req.message, message, sizeof(req.message) - 1);
    sceKernelSendNotificationRequest(0, &req, sizeof(req), 0);
}

/* ---- video out setup ---- */

static void resolve_userservice(void) {
    static const char *paths[] = {
        "/system/common/lib/libSceUserService.sprx",
        "/system/priv/lib/libSceUserService.sprx",
    };
    void *lib = 0;
    for (unsigned i = 0; i < sizeof(paths) / sizeof(paths[0]) && !lib; i++) {
        lib = dlopen(paths[i], RTLD_LAZY);
    }
    if (!lib) return;
    pUserServiceGetInitialUser = dlsym(lib, "sceUserServiceGetInitialUser");
}

static int resolve_videoout(void) {
    static const char *paths[] = {
        "/system/common/lib/libSceVideoOut.sprx",
        "/system/priv/lib/libSceVideoOut.sprx",
        "/system/common/lib/libSceVideoOut.sprx",
    };
    void *lib = 0;
    for (unsigned i = 0; i < sizeof(paths) / sizeof(paths[0]) && !lib; i++) {
        lib = dlopen(paths[i], RTLD_LAZY);
    }
    if (!lib) {
        notify("ps4os screen: cannot open libSceVideoOut.sprx");
        return -1;
    }
#define LOAD(name)                                                   \
    do {                                                             \
        p##name = dlsym(lib, "sce" #name);                                 \
        if (!p##name) {                                              \
            notify("ps4os screen: missing symbol " #name);           \
            return -1;                                               \
        }                                                            \
    } while (0)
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

static int init_screen(screen_t *s) {
    memset(s, 0, sizeof(*s));
    s->handle = -1;
    s->equeue = 0;
    s->dmem = -1;

    s->handle = pVideoOutOpen(0xFF, BUS_MAIN, 0, 0);
    LOG("ps4os screen: VideoOutOpen(0xff) -> 0x%x", (unsigned)s->handle);
    if (s->handle < 0) {
        s->handle = pVideoOutOpen(0, BUS_MAIN, 0, 0);
        LOG("ps4os screen: VideoOutOpen(0) -> 0x%x", (unsigned)s->handle);
    }
    if (s->handle < 0) {
        resolve_userservice();
        if (pUserServiceGetInitialUser) {
            int32_t uid = 0;
            int ur = pUserServiceGetInitialUser(&uid);
            LOG("ps4os screen: initial user -> 0x%x (uid=0x%x)", (unsigned)ur, (unsigned)uid);
            if (ur == 0) {
                s->handle = pVideoOutOpen(uid, BUS_MAIN, 0, 0);
                LOG("ps4os screen: VideoOutOpen(0x%x) -> 0x%x", (unsigned)uid, (unsigned)s->handle);
            }
        }
    }
    if (s->handle < 0) {
        char msg[128];
        snprintf(msg, sizeof(msg), "ps4os screen: sceVideoOutOpen failed (0x%x)", (unsigned)s->handle);
        LOG("ps4os screen: %s", msg);
        notify(msg);
        return -1;
    }

    video_out_res_t res;
    memset(&res, 0, sizeof(res));
    if (pVideoOutGetResolutionStatus(s->handle, &res) == 0 && res.width && res.height) {
        s->width = res.width;
        s->height = res.height;
    } else {
        s->width = 1920;
        s->height = 1080;
    }
    LOG("ps4os screen: resolution %ux%u", s->width, s->height);

    size_t buffer_size = (size_t)s->width * s->height * BYTES_PER_PIXEL;
    size_t stride = align_up(buffer_size, DMEM_ALIGNMENT);
    s->mapped_size = stride * BUFFER_COUNT;

    int r = sceKernelAllocateDirectMemory(0, sceKernelGetDirectMemorySize(), s->mapped_size,
                                          DMEM_ALIGNMENT, WC_GARLIC, &s->dmem);
    LOG("ps4os screen: AllocateDirectMemory -> 0x%x", (unsigned)r);
    if (r != 0) {
        char msg[128];
        snprintf(msg, sizeof(msg), "ps4os screen: AllocateDirectMemory failed (0x%x)", (unsigned)r);
        notify(msg);
        return -1;
    }

    int prot = PROT_CPU_READ | PROT_CPU_RW | PROT_GPU_READ;
    r = sceKernelMapDirectMemory(&s->mapped, s->mapped_size, prot, 0, s->dmem, DMEM_ALIGNMENT);
    LOG("ps4os screen: MapDirectMemory -> 0x%x", (unsigned)r);
    if (r != 0) {
        char msg[128];
        snprintf(msg, sizeof(msg), "ps4os screen: MapDirectMemory failed (0x%x)", (unsigned)r);
        notify(msg);
        return -1;
    }

    for (unsigned i = 0; i < BUFFER_COUNT; i++) {
        s->buffers[i] = (uint32_t *)((uint8_t *)s->mapped + i * stride);
    }

    video_out_attr_t attr;
    memset(&attr, 0, sizeof(attr));
    pVideoOutSetBufferAttribute(&attr, PIXEL_FORMAT_A8B8G8R8_SRGB, TILING_MODE_LINEAR,
                                ASPECT_RATIO_NONE, s->width, s->height, s->width);

    void *addresses[BUFFER_COUNT] = {s->buffers[0], s->buffers[1]};
    r = pVideoOutRegisterBuffers(s->handle, 0, addresses, BUFFER_COUNT, &attr);
    LOG("ps4os screen: RegisterBuffers -> 0x%x", (unsigned)r);
    if (r < 0) {
        char msg[128];
        snprintf(msg, sizeof(msg), "ps4os screen: RegisterBuffers failed (0x%x)", (unsigned)r);
        notify(msg);
        return -1;
    }

    r = sceKernelCreateEqueue(&s->equeue, "ps4os flips");
    LOG("ps4os screen: CreateEqueue -> 0x%x (equeue=0x%llx)", (unsigned)r, (unsigned long long)s->equeue);
    if (r == 0) r = pVideoOutAddFlipEvent(s->equeue, s->handle, 0);
    LOG("ps4os screen: AddFlipEvent -> 0x%x", (unsigned)r);
    if (r != 0) {
        /* flips still work; we just sleep between frames instead */
        s->equeue = 0;
    }
    pVideoOutSetFlipRate(s->handle, FLIP_60HZ);
    return 0;
}

static void shutdown_screen(screen_t *s) {
    if (s->equeue) sceKernelDeleteEqueue(s->equeue);
    if (s->handle >= 0) pVideoOutClose(s->handle);
    if (s->dmem >= 0 && s->mapped_size) sceKernelReleaseDirectMemory(s->dmem, s->mapped_size);
}

int main(void) {
    setvbuf(stderr, NULL, _IONBF, 0);
    setvbuf(stdout, NULL, _IONBF, 0);
    LOG("ps4os screen: start");
    if (resolve_videoout() != 0) return 1;

    screen_t s;
    if (init_screen(&s) != 0) {
        LOG("ps4os screen: init failed");
        shutdown_screen(&s);
        return 1;
    }

    /* Draw the static scene once into both buffers. */
    draw_scene(&s, 0);
    draw_scene(&s, 1);

    /* Show the ps4os screen for about 10 seconds (600 frames at 60 Hz). */
    const int total_frames = 600;
    for (int frame = 0; frame < total_frames; frame++) {
        int index = frame % BUFFER_COUNT;
        draw_progress(&s, index, (frame * 1000) / total_frames);

        int r = pVideoOutSubmitFlip(s.handle, index, FLIP_VSYNC, frame);
        if (frame < 3 || frame == total_frames - 1) {
            LOG("ps4os screen: SubmitFlip(frame=%d) -> 0x%x", frame, (unsigned)r);
        }
        if (r != 0) {
            char msg[128];
            snprintf(msg, sizeof(msg), "ps4os screen: SubmitFlip failed (0x%x)", (unsigned)r);
            notify(msg);
            break;
        }
        if (s.equeue) {
            kernel_event_t ev;
            int out = 0;
            if (sceKernelWaitEqueue(s.equeue, &ev, 1, &out, 0) != 0) {
                /* fall back to a short busy pause on the next frames */
                s.equeue = -1;
            }
        } else {
            /* ~16 ms pause without depending on libc sleep */
            for (volatile uint32_t spin = 0; spin < 0x2000000u; spin++) { }
        }
    }

    shutdown_screen(&s);
    notify("ps4os screen test OK\nDrawn to the PS4 framebuffer via VideoOut.");
    LOG("ps4os screen: done");
    return 0;
}
