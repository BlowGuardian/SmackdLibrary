// launcher/main.c
// PS4 homebrew app / Opens https://1405.smackd.xyz in the system web browser.
// It does not check for a jailbreak. It always opens the site.
#include <stddef.h>

#define SMACKD_URL "https://1405.smackd.xyz"

// OpenOrbis headers declare these without the runtime signatures.
int sceUserServiceInitialize(void *params);
int sceUserServiceTerminate(void);
int sceSystemServiceLaunchWebBrowser(const char *uri, void *param);

int main(void) {
    int rc = sceUserServiceInitialize(NULL);
    if (rc >= 0) {
        rc = sceSystemServiceLaunchWebBrowser(SMACKD_URL, NULL);
    }
    sceUserServiceTerminate();
    return rc >= 0 ? 0 : 1;
}
