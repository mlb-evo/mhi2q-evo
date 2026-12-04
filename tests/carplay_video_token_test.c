#include "../src/common/carplay_video/intent.h"
#include <assert.h>
int main(void) {
    assert(!vp_token_valid("../../1") && !vp_token_valid("") && vp_token_valid("123-45"));
    return 0;
}
