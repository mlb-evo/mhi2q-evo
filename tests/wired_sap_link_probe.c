/* QNX link/emulation fixture only, never installed or launched by the project. */
#include "../src/carplay_manager/usb/airplay/server.h"
int main(void) {
    static struct usb_airplay_server server;
    usb_airplay_server_init(&server);
    struct usb_airplay_control control;
    usb_airplay_control_init(&control);
    if (!usb_airplay_control_clear(&control)) {
        return 1;
    }
    struct usb_airplay_sap security;
    unsigned char master[MSS_KEY_BYTES] = {0}, key[WIRED_SCREEN_KEY_BYTES],
                  iv[WIRED_SCREEN_IV_BYTES];
    usb_airplay_sap_init(&security);
    if (!usb_airplay_screen_derive(master, 77, key, iv)) {
        return 1;
    }
    mss_wipe(key, sizeof(key));
    mss_wipe(iv, sizeof(iv));
    return usb_airplay_sap_clear(&security) ? 0 : 1;
}
