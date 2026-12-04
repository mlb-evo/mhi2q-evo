#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include "../common/iap2/iap2_identity.h"
#include "../common/wireless_file.h"
int p5092_identity_load(struct iap2_identity_values *values);
int main(int argc, char **argv) {
    struct iap2_identity_values values;
    struct wf_error error;
    unsigned char frame[IAP2_ID_SOURCE_MAX_BYTES];
    size_t n;
    int okay;
    if (argc != 3 || strcmp(argv[1], "--name-from-config") || strncmp(argv[2], "/tmp/", 5) ||
        !argv[2][5] || strchr(argv[2] + 5, '/') || !strcmp(argv[2] + 5, ".") ||
        !strcmp(argv[2] + 5, "..")) {
        fputs("usage: identity_provider --name-from-config /tmp/EXCLUSIVE_OUTPUT\n", stderr);
        return 2;
    }
    alarm(20);
    if (!p5092_identity_load(&values))
        return 1;
    n = iap2_identity_encode_p5092(&values, frame, sizeof(frame));
    memset(&values, 0, sizeof(values));
    if (!n)
        return 1;
    okay = wf_new(argv[2], frame, n, 0600, 0, &error);
    memset(frame, 0, sizeof(frame));
    if (!okay) {
        fprintf(stderr, "identity_provider stage=output operation=%s errno=%d\n", error.operation,
                error.number);
        return 1;
    }
    fputs("identity_provider config=libutil_provider serial=live_nvsku name=config_displayName "
          "languages=p5092_profile\n",
          stderr);
    return 0;
}
