/* P5092 table used by stock 0x202834. Caller holds the SDK mutex.
 * Observation only; never retain a pointer for a later SDK call. */
static int bt_rfcomm_read_memory(int fd, uint32_t at, void *data, unsigned n) {
    ssize_t got;
    if (!at || at > UINT32_MAX - n)
        return 0;
    do {
        got = pread(fd, data, n, (off_t)at);
    } while (got < 0 && errno == EINTR);
    return got == (ssize_t)n;
}
static int bt_rfcomm_observe_link_state(int fd, uint32_t remote, int *slot, int *state) {
    uint32_t base, peer;
    unsigned i;
    unsigned char flags, value;
    *slot = -1;
    *state = -1;
    if (!bt_rfcomm_read_memory(fd, 0x2c1194, &base, 4) || !base || (base & 3) ||
        base > UINT32_MAX - 0x1c0000)
        return 0;
    for (i = 0; i < 4; i++) {
        uint32_t link = base + 0x1bc6f8 + i * 0xaf8;
        if (!bt_rfcomm_read_memory(fd, link + 0xa, &flags, 1))
            return 0;
        if (!(flags & 2))
            continue;
        if (!bt_rfcomm_read_memory(fd, link - 0xc, &peer, 4))
            return 0;
        if (peer != remote)
            continue;
        if (*slot != -1 || !bt_rfcomm_read_memory(fd, link + 0xb, &value, 1))
            return 0;
        *slot = (int)i;
        *state = value;
    }
    return 1;
}
