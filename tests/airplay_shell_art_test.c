/* Every embedded profile must expand to one complete, distinct screen. */
#include <assert.h>
#include <stdio.h>
#include "../src/carplay_video_service/resources/initializing.h"
int main(void) {
    unsigned long hashes[3];
    assert(sizeof(shell_art) / sizeof(shell_art[0]) == 3);
    for (unsigned mode = 0; mode < 3; ++mode) {
        unsigned pixels = 0;
        unsigned long hash = 5381;
        assert(shell_art[mode].size % 2 == 0);
        for (unsigned i = 0; i < shell_art[mode].size; i += 2) {
            unsigned count = shell_art[mode].runs[i];
            unsigned index = shell_art[mode].runs[i + 1] * 3;
            assert(count && count <= 1440 * 455 - pixels);
            pixels += count;
            for (unsigned j = 0; j < count; ++j)
                for (unsigned c = 0; c < 3; ++c)
                    hash = hash * 33 + shell_art[mode].palette[index + c];
        }
        assert(pixels == 1440 * 455);
        hashes[mode] = hash;
    }
    assert(hashes[0] != hashes[1] && hashes[0] != hashes[2] && hashes[1] != hashes[2]);
    puts("shell art: three complete distinct profiles");
    return 0;
}
