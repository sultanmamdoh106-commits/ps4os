/*
 * ps4os - first PS4 test payload (userland ELF, loaded by GoldHEN/elfldr).
 *
 * Shows a system notification on the PS4 screen. This proves that code built
 * for ps4os runs on a jailbroken PS4 (firmware 9.00, Slim/Baikal or Belize).
 *
 * Build: see ps4/README.md (needs ps4-payload-sdk).
 */

#include <stdio.h>
#include <string.h>

typedef struct notify_request {
    char useless1[45];
    char message[3075];
} notify_request_t;

int sceKernelSendNotificationRequest(int, notify_request_t *, size_t, int);

int main(void) {
    notify_request_t req;
    bzero(&req, sizeof req);
    strncpy(req.message,
            "ps4os test payload\n"
            "Hello from ps4os on PS4 (firmware 9.00)!",
            sizeof req.message);
    sceKernelSendNotificationRequest(0, &req, sizeof req, 0);
    return 0;
}
