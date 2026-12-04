#ifndef VP_INTENT_H
#define VP_INTENT_H
#include <stddef.h>
/* Local route-token storage/validation bound, excluding NUL. */
#define VP_TOKEN_MAX_BYTES 64u
typedef struct {
    char token[VP_TOKEN_MAX_BYTES + 1];
} VPIntent;
int vp_token_valid(const char *);
#endif
