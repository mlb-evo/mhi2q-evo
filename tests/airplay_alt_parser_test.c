#include "../src/carplay_video_service/screen_parser.h"
#include <assert.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
int cp_log_module(const char *module, const char *format, ...) {
    (void)module;
    (void)format;
    return 1;
}
int cp_log_printf(const char *format, ...) {
    (void)format;
    return 1;
}
int main(void) {
    uint8_t messages[2 * VS_SCREEN_HEADER_BYTES + 11] = {0};
    messages[0] = 7;
    messages[4] = 1;
    messages[VS_SCREEN_HEADER_BYTES + 7] = 4;
    for (size_t split = 0; split <= sizeof(messages); ++split) {
        VSScreenParser p = {0};
        assert(!vs_screen_parser_feed(&p, messages, split));
        assert(!vs_screen_parser_feed(&p, messages + split, sizeof(messages) - split));
        assert(p.messages == 2 && p.config == 1 && p.video == 1 && p.bytes == 11 && !p.used);
    }
    VSScreenParser bytes = {0};
    for (size_t i = 0; i < sizeof(messages); ++i) {
        assert(!vs_screen_parser_feed(&bytes, messages + i, 1));
    }
    assert(bytes.messages == 2);
    uint8_t bad[128] = {0};
    bad[3] = 0x80;
    VSScreenParser broken = {0};
    assert(vs_screen_parser_feed(&broken, bad, sizeof(bad)) == -1);
    assert(vs_screen_parser_feed(&broken, messages, sizeof(messages)) == -1);
    VSScreenParser zero = {0};
    memset(bad, 0, sizeof(bad));
    assert(!vs_screen_parser_feed(&zero, bad, sizeof(bad)) && zero.messages == 1);
    VSScreenParser partial = {0};
    assert(!vs_screen_parser_feed(&partial, messages, 129) && partial.remaining == 6 &&
           !partial.messages);
    puts("AltScreen fragmented/coalesced/empty/oversize framing passed");
    return 0;
}
