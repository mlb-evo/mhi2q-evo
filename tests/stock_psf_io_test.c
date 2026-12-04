/* Production reader with counted stdio and short-read fault injection.
 * Saved/synthetic files only; no firmware execution or unit connection. */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
static uint64_t read_calls, seek_calls, received_bytes, fail_read, fail_seek;
static size_t counted_read(void *out, size_t size, size_t count, FILE *file) {
    ++read_calls;
    if (read_calls == fail_read && count) {
        --count;
    }
    size_t received = fread(out, size, count, file);
    received_bytes += received * size;
    return received;
}
static int counted_seek(FILE *file, long at, int origin) {
    ++seek_calls;
    if (seek_calls == fail_seek) {
        return -1;
    }
    return fseek(file, at, origin);
}
#define fread counted_read
#define fseek counted_seek
#include "../src/carplay_manager/navigation/stock_psf.c"
#undef fread
#undef fseek
int main(int argc, char **argv) {
    if (argc < 2 || argc > 4) {
        return 2;
    }
    if (argc >= 3) {
        fail_read = strtoul(argv[2], NULL, 10);
    }
    if (argc == 4) {
        fail_seek = strtoul(argv[3], NULL, 10);
    }
    cr_stock_psf_t *p = cr_stock_psf_open(argv[1]);
    if (!p) {
        return 3;
    }
    cr_stock_psf_open_timing_t timing;
    cr_stock_psf_open_timing(p, &timing);
    assert(timing.read_calls == read_calls && seek_calls == read_calls);
    assert(timing.read_bytes == received_bytes && timing.index_rows == p->count);
    assert(p->count);
    printf("{\"calls\":%llu,\"bytes\":%llu,\"rows\":%u,\"pages\":%u,"
           "\"first\":%u,\"last\":%u,\"read_ms\":%llu}\n",
           (unsigned long long)timing.read_calls, (unsigned long long)timing.read_bytes,
           (unsigned)timing.index_rows, (unsigned)timing.index_pages, p->rows[0].id,
           p->rows[p->count - 1].id, (unsigned long long)timing.read_ms);
    uint8_t query_byte;
    assert(read_at(p, 0, &query_byte, sizeof(query_byte)));
    cr_stock_psf_open_timing_t after_query;
    cr_stock_psf_open_timing(p, &after_query);
    assert(!memcmp(&timing, &after_query, sizeof(timing)));
    cr_stock_psf_close(p);
    return 0;
}
