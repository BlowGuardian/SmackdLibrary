// launcher/main.c
// PS4 homebrew app / Opens https://1405.smackd.xyz in the system web browser.
// It does not check for a jailbreak. It always opens the site.
#include <stddef.h>
#include <stdint.h>
#include <orbis/UserService.h>
#include <orbis/libkernel.h>

#define SMACKD_URL "https://1405.smackd.xyz"

// Real runtime signatures. OpenOrbis declares these without parameters.
int32_t sceSystemServiceLaunchWebBrowser(const char *uri, void *param);
int32_t sceSystemServiceLoadExec(const char *path, const char *args[]);

int main(void) {
    OrbisUserServiceInitializeParams params = {0};
    params.priority = 0x2BC;
    sceUserServiceInitialize(&params);

    sceSystemServiceLaunchWebBrowser(SMACKD_URL, NULL);

    // Give the browser launch request time to finish, then exit cleanly.
    // Do not return from main on PS4: OpenOrbis apps can crash with
    // CE-34878-0 when they fall off the end of main.
    sceKernelUsleep(1000 * 1000);
    sceSystemServiceLoadExec("exit", NULL);

    for (;;) {
        sceKernelUsleep(1000 * 1000);
    }
}
