#ifndef BT_WIFI_CONFIG_H
#define BT_WIFI_CONFIG_H
#include "../common/crypto/wpa_psk.h"
#include <stddef.h>
/* P5092 M.I.B. WLAN password screen reads this runtime persistence value.
 * Stock pc accepts one argument for a read; no write argument is ever supplied. */
#define BT_WIFI_PASSWORD_QUERY "s:0x01b800e1:39"
#define BT_WIFI_PC "/eso/bin/apps/pc"
#define BT_WIFI_UAPUTL "/mnt/app/armle/sbin/uaputl"
#define BT_WIFI_SOURCE "live_persistence_uap0_psk_verified"
enum {
    BT_WIFI_OUTPUT_BYTES = 8192,
    BT_WIFI_PC_TIMEOUT_MS = 15000,
    BT_WIFI_UAP_TIMEOUT_MS = 3000,
    BT_WIFI_CHILD_POLL_MS = 20,
    BT_WIFI_CHANNEL_MAX = 255
};
struct bt_wifi_config {
    unsigned char ssid[CP_WPA_SSID_MAX_BYTES + 1];
    unsigned char password[CP_WPA_PASSWORD_MAX_BYTES + 1];
    size_t ssid_size, password_size;
    unsigned channel;
};
/* Diagnostic tokens contain no values from the AP or reader output. */
struct bt_wifi_diagnostic {
    const char *reason;
    const char *field;
};
/* Strict bounded parsers. Output is cleared on failure; never log arguments. */
int bt_wifi_config_parse(const unsigned char *password, size_t password_size,
                         const unsigned char *settings, size_t settings_size,
                         struct bt_wifi_config *, struct bt_wifi_diagnostic *);
/* Deferred worker only. Bounded stock GET children; no shell or saved fallback. */
int bt_wifi_config_read(struct bt_wifi_config *);
#endif
