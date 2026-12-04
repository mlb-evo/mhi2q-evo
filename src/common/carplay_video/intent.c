#include "intent.h"
#include <string.h>
int vp_token_valid(const char *s) {
    size_t n = s ? strlen(s) : 0;
    if (!n || n > VP_TOKEN_MAX_BYTES) {
        return 0;
    }
    for (size_t i = 0; i < n; ++i)
        if ((s[i] < '0' || s[i] > '9') && s[i] != '-')
            return 0;
    return 1;
}
