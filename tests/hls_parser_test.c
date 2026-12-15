#include "../third_party/ireader-hls/hls-parser.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

int main(void) {
    const char master_text[] =
        "#EXTM3U\n#EXT-X-VERSION:6\n"
        "#EXT-X-MEDIA:TYPE=AUDIO,GROUP-ID=\"a\",NAME=\"Audio,URI=main\",URI=\"audio?sig=1\"\n"
        "#EXT-X-STREAM-INF:BANDWIDTH=200000,CODECS=\"avc1.4d401f,mp4a.40.2\",AUDIO=\"a\"\n"
        "variant?sig=2\n";
    struct hls_master_t *master = NULL;
    assert(!hls_master_parse(&master, master_text, sizeof(master_text) - 1));
    assert(master->variant_count == 1 && master->media_count == 1);
    assert(!strcmp(master->variants[0].codecs, "avc1.4d401f,mp4a.40.2"));
    assert(!strcmp(master->medias[0].name, "Audio,URI=main"));
    assert(!strcmp(master->variants[0].audio, master->medias[0].group_id));
    hls_master_free(&master);

    char media_text[16384];
    size_t used = snprintf(media_text, sizeof(media_text),
                           "#EXTM3U\n#EXT-X-TARGETDURATION:4\n#EXT-X-MEDIA-SEQUENCE:42\n"
                           "#EXT-X-MAP:URI=\"init.mp4\",BYTERANGE=\"10@2\"\n"
                           "#EXT-X-KEY:METHOD=AES-128,URI=\"key\"\n");
    for (unsigned i = 0; i < 100; ++i) {
        int n = snprintf(media_text + used, sizeof(media_text) - used,
                         "#EXTINF:4,\n#EXT-X-BYTERANGE:10@%u\nmedia.mp4\n", i * 10);
        assert(n > 0 && (size_t)n < sizeof(media_text) - used);
        used += n;
    }
    memcpy(media_text + used, "#EXT-X-ENDLIST\n", sizeof("#EXT-X-ENDLIST\n"));
    used += strlen("#EXT-X-ENDLIST\n");
    struct hls_playlist_t *media = NULL;
    assert(!hls_playlist_parse(&media, media_text, used));
    assert(media->count == 100 && media->media_sequence == 42 && media->endlist);
    for (unsigned i = 0; i < 100; ++i) {
        assert(media->segments[i].duration == 4);
        assert(!strcmp(media->segments[i].key.uri, "key"));
        assert(!strcmp(media->segments[i].map.uri, "init.mp4"));
        assert(media->segments[i].map.bytes == 10 && media->segments[i].map.offset == 2);
        assert(media->segments[i].offset == i * 10);
    }
    hls_playlist_free(&media);

    const char *invalid[] = {
        "#EXTM3U\norphan.ts\n",
        "#EXTM3U\n#EXT-X-STREAM-INF:BANDWIDTH=wrong\nv.m3u8\n",
        "#EXTM3U\n#EXTINF:4,\n",
        "#EXTM3U\n#EXTINF:nan,\nx.ts\n",
        "#EXTM3U\n#EXTINF:bad,\nx.ts\n#EXT-X-ENDLIST\n",
        "#EXTM3U\n#EXT-X-STREAM-INF:BANDWIDTH=10,CODECS=\"unterminated\nv.m3u8\n",
        "#EXTM3U\n#EXT-X-STREAM-INF:BANDWIDTH=10\n",
        "#EXTM3U\n#EXT-X-STREAM-INF:BANDWIDTH=10\n#EXTINF:4,\nx.ts\n",
    };
    for (unsigned i = 0; i < sizeof(invalid) / sizeof(*invalid); ++i) {
        master = NULL;
        media = NULL;
        assert(hls_master_parse(&master, invalid[i], strlen(invalid[i])) != 0);
        assert(hls_playlist_parse(&media, invalid[i], strlen(invalid[i])) != 0);
        assert(!master && !media);
    }
    puts("HLS parser: master/renditions, quoted attributes, 100-segment realloc, persistent "
         "key/map and invalid inputs PASS");
    return 0;
}
