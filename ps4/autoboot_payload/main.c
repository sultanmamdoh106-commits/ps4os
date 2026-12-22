/*
 * ps4os autoboot payload (temporary, loaded by GoldHEN/elfldr).
 *
 * It does not replace anything on the PS4. It only asks the launch service
 * to start the installed ps4os System fake PKG (PSYS00001), then ends.
 *
 * Use it after each GoldHEN load:
 *   - send it with elfldr (port 9021), or
 *   - put it in the GoldHEN AutoRun queue (GoldHEN -> Utilities -> Payloader)
 *     so ps4os starts by itself when GoldHEN loads.
 *
 * The launch service only accepts a call from a system process, so the
 * payload uses GoldHEN's jailbreak (syscall 500, command 2) first, like the
 * ps4os boot app.
 *
 * Build: make -C ps4/autoboot_payload   (needs ps4-payload-sdk)
 */

#include <signal.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define SYSTEM_TITLE_ID "PSYS00001"

typedef struct {
    uint32_t size;
    uint32_t user_id;
    uint32_t app_opt;
    uint64_t crash_report;
    int32_t flag;
} LncAppParam;

typedef struct {
    char useless1[45];
    char message[3075];
} notify_request_t;

extern int sceKernelSendNotificationRequest(int, notify_request_t *, size_t, int);
extern int sceKernelUsleep(uint32_t microseconds);
extern int32_t sceLncUtilInitialize(void);
extern int32_t sceLncUtilLaunchApp(const char *title_id, const char **argv, LncAppParam *param);
extern int32_t sceLncUtilSetAppFocus(uint32_t app_id, int32_t flag);
extern int32_t sceUserServiceInitialize(const void *params);
extern int32_t sceUserServiceGetForegroundUser(int32_t *userId);
extern int32_t sceUserServiceGetInitialUser(int32_t *userId);

static void notify(const char *message) {
    notify_request_t req;
    memset(&req, 0, sizeof(req));
    strncpy(req.message, message, sizeof(req.message) - 1);
    sceKernelSendNotificationRequest(0, &req, sizeof(req), 0);
}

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

static void goldhen_jailbreak(void) {
    static jailbreak_backup_t backup;
    struct sigaction ignore;
    int error = 0;
    memset(&ignore, 0, sizeof(ignore));
    ignore.sa_handler = SIG_IGN;
    sigaction(SIGSYS, &ignore, NULL);
    memset(&backup, 0, sizeof(backup));
    goldhen_sdk_cmd(2, &backup, &error);
}

int main(void) {
    notify("ps4os autoboot: starting ps4os system ...");

    /* find the active user, same way as the boot app */
    int32_t user = -1;
    uint32_t prio = 0x2FF; /* ORBIS_KERNEL_PRIO_FIFO_LOWEST */
    sceUserServiceInitialize(&prio);
    if (sceUserServiceGetForegroundUser(&user) != 0 || user < 0) {
        user = -1;
        sceUserServiceGetInitialUser(&user);
    }
    if (user < 0) user = 0;

    goldhen_jailbreak();
    sceLncUtilInitialize();

    LncAppParam param;
    memset(&param, 0, sizeof(param));
    param.size = sizeof(param);
    param.user_id = (uint32_t)user;
    param.app_opt = 0;
    param.crash_report = 0;
    param.flag = 2; /* LaunchApp_SkipSystemUpdate */

    int32_t rc = sceLncUtilLaunchApp(SYSTEM_TITLE_ID, NULL, &param);
    if (rc >= 0 || (uint32_t)rc == 0x80940010u) {
        if (rc >= 0) sceLncUtilSetAppFocus((uint32_t)rc, 0);
        notify("ps4os autoboot: ps4os system launched");
    } else {
        char msg[128];
        snprintf(msg, sizeof(msg),
                 "ps4os autoboot: cannot start %s (0x%08x)\nInstall ps4os_system.pkg first.",
                 SYSTEM_TITLE_ID, (unsigned)rc);
        notify(msg);
    }
    sceKernelUsleep(500000);
    return 0;
}
