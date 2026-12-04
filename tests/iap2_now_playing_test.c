#include "../src/carplay_manager/iap2/iap2_now_playing.h"
#include <assert.h>
#include <string.h>
/* Literal nested TLV vectors, independent of the subscription encoder. */
int main(void) {
    struct iap2_now_playing_state s = {0}, u, before;
    const unsigned char track[] = {0, 24, 0, 0, 0,    6,    0, 1, 'T', 0,  0,   8,
                                   0, 4,  0, 2, 0xbf, 0x20, 0, 6, 0,   12, 'A', 0};
    const unsigned char playing[] = {0, 23, 0, 1,    0,    5, 0, 0, 1, 0,   8, 0,
                                     1, 0,  0, 0x30, 0x39, 0, 6, 0, 7, 'P', 0};
    assert(!iap2_now_playing_valid(&s, 0) && !iap2_now_playing_valid(&s, 1) &&
           !iap2_now_playing_valid(&s, 2));
    assert(iap2_now_playing_apply_message(&s, track, sizeof(track)) &&
           !strcmp(s.track.title, "T") && s.track.duration_ms == 180000);
    assert(iap2_now_playing_valid(&s, 0) && !iap2_now_playing_valid(&s, 2));
    assert(iap2_now_playing_apply_message(&s, playing, sizeof(playing)) && s.playback.status == 1 &&
           s.position.elapsed_ms == 12345);
    assert(iap2_now_playing_valid(&s, 1) && iap2_now_playing_valid(&s, 2));
    const unsigned char pause[] = {0, 9, 0, 1, 0, 5, 0, 0, 2};
    assert(iap2_now_playing_apply_message(&s, pause, sizeof(pause)) && s.playback.status == 2 &&
           s.position.elapsed_ms == 12345);
    const unsigned char modes[] = {0, 14, 0, 1, 0, 5, 0, 5, 2, 0, 5, 0, 6, 1};
    assert(iap2_now_playing_apply_message(&s, modes, sizeof(modes)) && s.playback.shuffle == 2 &&
           s.playback.repeat == 1 && !strcmp(s.playback.app, "P"));
    const unsigned char zero[] = {0, 12, 0, 1, 0, 8, 0, 1, 0, 0, 0, 0};
    assert(iap2_now_playing_apply_message(&s, zero, sizeof(zero)) && s.position.present &&
           !s.position.elapsed_ms);
    const unsigned char empty_artist[] = {0, 9, 0, 0, 0, 5, 0, 12, 0};
    uint64_t revision = s.revisions[2];
    assert(iap2_now_playing_apply_message(&s, empty_artist, sizeof(empty_artist)) &&
           !s.track.artist[0] && !strcmp(s.track.title, "T"));
    assert(s.revisions[2] >
           revision); /* Metadata must restore last elapsed after Java resets it. */
    const unsigned char unicode[] = {0, 11, 0, 0, 0, 7, 0, 16, 0xc3, 0xa9, 0};
    assert(iap2_now_playing_apply_message(&s, unicode, sizeof(unicode)) &&
           !strcmp(s.track.genre, "\xc3\xa9"));
    before = s;
    const unsigned char unknown[] = {0, 8, 0, 1, 0, 4, 0xff, 0xff};
    assert(iap2_now_playing_apply_message(&s, unknown, sizeof(unknown)) &&
           !memcmp(&s, &before, sizeof(s)));
    /* Zero group means no changed fields, not deletion. */
    const unsigned char unchanged[] = {0, 4, 0, 0};
    assert(iap2_now_playing_apply_message(&s, unchanged, sizeof(unchanged)) &&
           !memcmp(&s, &before, sizeof(s)));
    const unsigned char bad[][16] = {{0, 9, 0, 1, 0, 5, 0, 0, 5},
                                     {0, 10, 0, 1, 0, 6, 0, 0, 0, 1},
                                     {0, 12, 0, 1, 0, 8, 0, 1, 0x80, 0, 0, 0},
                                     {0, 11, 0, 0, 0, 7, 0, 1, 0xc0, 0x80, 0},
                                     {0, 10, 0, 0, 0, 6, 0, 1, 0, 'x'},
                                     {0, 8, 0, 0, 0, 3, 0, 1},
                                     {0, 4, 0, 0, 0, 4, 0, 0},
                                     {0, 14, 0, 1, 0, 5, 0, 0, 1, 0, 5, 0, 0, 2},
                                     {0, 9, 0, 1, 0, 5, 0, 6, 3}};
    const unsigned sizes[] = {9, 10, 12, 11, 10, 8, 8, 14, 9};
    for (unsigned i = 0; i < sizeof(sizes) / sizeof(sizes[0]); ++i) {
        before = s;
        assert(!iap2_now_playing_apply_message(&s, bad[i], sizes[i]) &&
               !memcmp(&s, &before, sizeof(s)));
    }
    for (size_t i = 1; i < sizeof(track); ++i)
        assert(!iap2_now_playing_decode(track, i, &u));
    unsigned char owned[sizeof(track)];
    memcpy(owned, track, sizeof(track));
    assert(iap2_now_playing_decode(owned, sizeof(owned), &u));
    memset(owned, 0, sizeof(owned));
    assert(!strcmp(u.track.title, "T"));
    unsigned char boundary[265];
    memset(boundary, 'x', sizeof(boundary));
    boundary[0] = 1;
    boundary[1] = 8;
    boundary[2] = boundary[3] = 0;
    boundary[4] = 1;
    boundary[5] = 4;
    boundary[6] = 0;
    boundary[7] = 1;
    boundary[263] = 0;
    assert(iap2_now_playing_decode(boundary, 264, &u) && strlen(u.track.title) == 255);
    boundary[1] = 9;
    boundary[5] = 5;
    boundary[263] = 'x';
    boundary[264] = 0;
    assert(!iap2_now_playing_decode(boundary, sizeof(boundary), &u));
    return 0;
}
