/* P5092: Read_BD_ADDR completion copies six HCI-order bytes to bt+0x1b4c
 * at 0x1d3fc8..0x1d3fdc. Caller holds the validated SDK mutex.
 * Component shape matches libNmeVfs 0xe3ad0..0xe3b68 (children 0..3).
 * Wireless production identity fields come from the independent provider. */
static int bt_iap2_read_local_address(int fd, unsigned char address[6]) {
    uint32_t base, again;
    unsigned i, nonzero = 0, notff = 0;
    unsigned char raw[6], check[6];
    if (!bt_rfcomm_read_memory(fd, 0x2c1194, &base, 4) || !base || (base & 3) ||
        base > UINT32_MAX - 0x1b52 || !bt_rfcomm_read_memory(fd, base + 0x1b4c, raw, 6) ||
        !bt_rfcomm_read_memory(fd, base + 0x1b4c, check, 6) || memcmp(raw, check, 6) ||
        !bt_rfcomm_read_memory(fd, 0x2c1194, &again, 4) || base != again)
        return 0;
    for (i = 0; i < 6; i++) {
        nonzero |= raw[i];
        notff |= raw[i] ^ 255;
        address[i] = raw[5 - i];
    }
    return nonzero && notff;
}
static unsigned bt_iap2_build_identity(unsigned char *out, unsigned capacity,
                                       const unsigned char *source, unsigned n,
                                       const unsigned char address[6]) {
    /* Unique component ID 1, a diagnostic name, active iAP2 transport, BD_ADDR. */
    static const unsigned char component[] = {
        0,   38,  0,   17,  0, 6, 0, 0, 0, 1, 0,  14, 0, 1, 'B', 'l', 'u', 'e', 't',
        'o', 'o', 't', 'h', 0, 0, 4, 0, 2, 0, 10, 0,  3, 0, 0,   0,   0,   0,   0};
    unsigned at = 6, total = n + sizeof(component);
    if (n < 6 || n > 65535 - sizeof(component) || total > capacity || source[0] != '@' ||
        source[1] != '@' || source[4] != 0x1d || source[5] != 1 ||
        (((unsigned)source[2] << 8) | source[3]) != n)
        return 0;
    while (at < n) {
        unsigned size, tag;
        if (n - at < 4)
            return 0;
        size = ((unsigned)source[at] << 8) | source[at + 1];
        tag = ((unsigned)source[at + 2] << 8) | source[at + 3];
        if (size < 4 || size > n - at || (tag >= 14 && tag <= 17) || tag == 24)
            return 0;
        at += size;
    }
    memcpy(out, source, n);
    memcpy(out + n, component, sizeof(component));
    memcpy(out + total - 6, address, 6);
    out[2] = (unsigned char)(total >> 8);
    out[3] = (unsigned char)total;
    return total;
}
