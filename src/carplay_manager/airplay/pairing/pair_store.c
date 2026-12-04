#define _POSIX_C_SOURCE 200809L
#include "pair_store.h"
#include "../../../../third_party/monocypher/monocypher-ed25519.h"
#include <sys/types.h>
#include <sys/stat.h>
#include <sys/select.h>
#include <fcntl.h>
#include <errno.h>
#include <unistd.h>
#include <stdio.h>
#include <string.h>
static int pair_store_read_all(int fd, unsigned char *out, size_t cap, size_t *used) {
    ssize_t n;
    unsigned char extra;
    *used = 0;
    while (*used < cap) {
        n = read(fd, out + *used, cap - *used);
        if (n < 0 && errno == EINTR)
            continue;
        if (n < 0)
            return 0;
        if (!n)
            return 1;
        *used += (size_t)n;
    }
    do {
        n = read(fd, &extra, 1);
    } while (n < 0 && errno == EINTR);
    if (n == 0)
        return 1;
    errno = EFBIG;
    return 0;
}
int pair_store_read_file(const char *path, unsigned char *out, size_t cap, size_t *used) {
    struct stat a, b;
    int fd, ok, saved;
    *used = 0;
    if (lstat(path, &a))
        return 0;
    if (!S_ISREG(a.st_mode) || a.st_size < 0 || (uint64_t)a.st_size > cap) {
        errno = EINVAL;
        return 0;
    }
    fd = open(path, O_RDONLY | O_NONBLOCK);
    if (fd < 0)
        return 0;
    if (fstat(fd, &b) || !S_ISREG(b.st_mode) || a.st_dev != b.st_dev || a.st_ino != b.st_ino) {
        close(fd);
        errno = EINVAL;
        return 0;
    }
    if (fcntl(fd, F_SETFD, FD_CLOEXEC) < 0) {
        saved = errno;
        close(fd);
        errno = saved;
        return 0;
    }
    ok = pair_store_read_all(fd, out, cap, used);
    saved = errno;
    close(fd);
    errno = saved;
    return ok;
}
int pair_store_identity_load(const char *path, struct pair_store_identity *out) {
    unsigned char data[PAIR_STORE_IDENTITY_BYTES], seed[PAIR_STORE_SEED_BYTES];
    size_t n, i;
    int ok = 0;
    memset(out, 0, sizeof(*out));
    if (!pair_store_read_file(path, data, sizeof(data), &n)) {
        goto done;
    }
    errno = EINVAL;
    if (n != PAIR_STORE_IDENTITY_BYTES ||
        memcmp(data, PAIR_STORE_IDENTITY_MAGIC, PAIR_STORE_MAGIC_BYTES)) {
        goto done;
    }
    for (i = 0; i < PAIR_STORE_UUID_TEXT_BYTES; i++) {
        unsigned c = data[PAIR_STORE_MAGIC_BYTES + i];
        if (i == PAIR_STORE_UUID_DASH1_TEXT || i == PAIR_STORE_UUID_DASH2_TEXT ||
            i == PAIR_STORE_UUID_DASH3_TEXT || i == PAIR_STORE_UUID_DASH4_TEXT) {
            if (c != '-') {
                goto done;
            }
        } else if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) {
            goto done;
        }
    }
    memcpy(out->id, data + PAIR_STORE_MAGIC_BYTES, PAIR_STORE_UUID_TEXT_BYTES);
    memcpy(seed, data + PAIR_STORE_MAGIC_BYTES + PAIR_STORE_UUID_TEXT_BYTES, sizeof(seed));
    crypto_ed25519_key_pair(out->sk, out->pk, seed);
    ok = 1;
done:
    crypto_wipe(seed, sizeof(seed));
    crypto_wipe(data, sizeof(data));
    return ok;
}
int pair_store_identity_load_or_create(const char *path, const char *peer_path,
                                       struct pair_store_identity *out, const char **operation) {
    static const char hex[] = "0123456789abcdef";
    unsigned char data[PAIR_STORE_IDENTITY_BYTES] = {0};
    unsigned char uuid[PAIR_STORE_UUID_BYTES] = {0};
    struct stat st;
    size_t i, at = PAIR_STORE_MAGIC_BYTES, written = 0;
    ssize_t n;
    int fd = -1, ok = 0, created = 0, saved;
    memset(out, 0, sizeof(*out));
    *operation = "identity_stat";
    if (!lstat(path, &st)) {
        *operation = "identity_load";
        return pair_store_identity_load(path, out);
    }
    if (errno != ENOENT) {
        return 0;
    }
    /* Lost accessory keys must not silently invalidate an enrolled phone. */
    *operation = "peer_stat";
    if (!lstat(peer_path, &st)) {
        *operation = "identity_missing_with_peer";
        errno = EEXIST;
        return 0;
    }
    if (errno != ENOENT) {
        return 0;
    }
    *operation = "identity_random";
    if (!pair_store_random_bytes(uuid, sizeof(uuid)) ||
        !pair_store_random_bytes(data + PAIR_STORE_MAGIC_BYTES + PAIR_STORE_UUID_TEXT_BYTES,
                                 PAIR_STORE_SEED_BYTES)) {
        errno = EIO;
        goto done;
    }
    uuid[PAIR_STORE_UUID_VERSION_OFFSET] =
        (uuid[PAIR_STORE_UUID_VERSION_OFFSET] & PAIR_STORE_UUID_VERSION_MASK) |
        PAIR_STORE_UUID_VERSION_RANDOM;
    uuid[PAIR_STORE_UUID_VARIANT_OFFSET] =
        (uuid[PAIR_STORE_UUID_VARIANT_OFFSET] & PAIR_STORE_UUID_VARIANT_MASK) |
        PAIR_STORE_UUID_VARIANT_RFC4122;
    memcpy(data, PAIR_STORE_IDENTITY_MAGIC, PAIR_STORE_MAGIC_BYTES);
    for (i = 0; i < sizeof(uuid); ++i) {
        if (i == PAIR_STORE_UUID_DASH1_BYTE || i == PAIR_STORE_UUID_DASH2_BYTE ||
            i == PAIR_STORE_UUID_DASH3_BYTE || i == PAIR_STORE_UUID_DASH4_BYTE) {
            data[at++] = '-';
        }
        data[at++] = hex[uuid[i] >> 4];
        data[at++] = hex[uuid[i] & 0x0f];
    }
    /* Exclusive creation never overwrites a racing creator or symlink.
     * A crash may leave an incomplete record: subsequent starts refuse it,
     * rather than silently generating new keys. No /tmp rename is needed. */
    *operation = "identity_create";
    fd = open(path, O_WRONLY | O_CREAT | O_EXCL | O_NONBLOCK, 0600);
    if (fd < 0) {
        goto done;
    }
    created = 1;
    *operation = "identity_cloexec";
    if (fcntl(fd, F_SETFD, FD_CLOEXEC) < 0) {
        goto done;
    }
    *operation = "identity_write";
    while (written < sizeof(data)) {
        n = write(fd, data + written, sizeof(data) - written);
        if (n < 0 && errno == EINTR) {
            continue;
        }
        if (n <= 0) {
            if (!n) {
                errno = EIO;
            }
            goto done;
        }
        written += (size_t)n;
    }
    *operation = "identity_fsync";
    if (fsync(fd)) {
        goto done;
    }
    *operation = "identity_close";
    if (close(fd)) {
        fd = -1;
        goto done;
    }
    fd = -1;
    sync();
    *operation = "identity_readback";
    ok = pair_store_identity_load(path, out);
    if (ok) {
        created = 0;
    }
done:
    saved = errno;
    if (fd >= 0) {
        close(fd);
    }
    if (created) {
        unlink(path);
    }
    crypto_wipe(uuid, sizeof(uuid));
    crypto_wipe(data, sizeof(data));
    errno = saved;
    return ok;
}
int pair_store_peer_load(const char *path, const struct pair_store_identity *identity,
                         struct pair_store_peer *out) {
    unsigned char data[206];
    size_t n, id_n;
    int ok = 0;
    memset(out, 0, sizeof(*out));
    if (!pair_store_read_file(path, data, sizeof(data), &n)) {
        if (errno == ENOENT) {
            return 1;
        }
        return 0;
    }
    if (n != sizeof(data) || memcmp(data, "WCPPR1\0\0", 8) || memcmp(data + 8, identity->id, 36))
        goto done;
    id_n = ((size_t)data[44] << 8) | data[45];
    if (!id_n || id_n > 128)
        goto done;
    memcpy(out->id, data + 46, id_n);
    memcpy(out->pk, data + 174, 32);
    out->id_n = id_n;
    out->present = 1;
    ok = 1;
done:
    crypto_wipe(data, sizeof(data));
    return ok;
}
int pair_store_peer_save(const char *path, const char *token,
                         const struct pair_store_identity *identity,
                         const struct pair_store_peer *peer) {
    unsigned char data[206] = {0};
    struct pair_store_peer old;
    char temp[512];
    int fd = -1, ok = 0, saved, created = 0;
    size_t at = 0, i;
    ssize_t n;
    if (!peer->present || !peer->id_n || peer->id_n > 128 || strlen(token) != 32)
        return 0;
    for (i = 0; i < 32; i++)
        if (!((token[i] >= 'a' && token[i] <= 'f') || (token[i] >= '0' && token[i] <= '9')))
            return 0;
    if (!pair_store_peer_load(path, identity, &old))
        return 0;
    if (old.present)
        return old.id_n == peer->id_n && !memcmp(old.id, peer->id, peer->id_n) &&
               !crypto_verify32(old.pk, peer->pk);
    if (snprintf(temp, sizeof(temp), "%s.stage.%s", path, token) >= (int)sizeof(temp))
        return 0;
    memcpy(data, "WCPPR1\0\0", 8);
    memcpy(data + 8, identity->id, 36);
    data[44] = (unsigned char)(peer->id_n >> 8);
    data[45] = (unsigned char)peer->id_n;
    memcpy(data + 46, peer->id, peer->id_n);
    memcpy(data + 174, peer->pk, 32);
    fd = open(temp, O_WRONLY | O_CREAT | O_EXCL, 0600);
    if (fd < 0)
        goto done;
    created = 1;
    while (at < sizeof(data)) {
        n = write(fd, data + at, sizeof(data) - at);
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0)
            goto done;
        at += (size_t)n;
    }
    if (fsync(fd))
        goto done;
    if (close(fd)) {
        fd = -1;
        goto done;
    }
    fd = -1;
    /* Caller holds receiver-instance lock. Refuse unexpected concurrent store
     * creation; arbitrary same-uid writers are outside that cooperative lock. */
    if (!pair_store_peer_load(path, identity, &old) || old.present)
        goto done;
    if (rename(temp, path))
        goto done;
    sync();
    ok = 1;
done:
    saved = errno;
    if (fd >= 0)
        close(fd);
    if (created)
        unlink(temp);
    crypto_wipe(data, sizeof(data));
    errno = saved;
    return ok;
}
int pair_store_random_bytes(unsigned char *out, size_t n) {
    static const char *paths[] = {"/dev/urandom", "/dev/random"};
    unsigned i;
    int fd = -1;
    size_t used = 0;
    ssize_t got;
    if (!n || n > 4096)
        return 0;
    for (i = 0; i < 2; i++) {
        fd = open(paths[i], O_RDONLY | O_NONBLOCK);
        if (fd >= 0)
            break;
    }
    if (fd < 0)
        return 0;
    while (used < n) {
        got = read(fd, out + used, n - used);
        if (got < 0 && errno == EINTR)
            continue;
        if (got < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            fd_set set;
            struct timeval tv = {2, 0};
            if (fd >= FD_SETSIZE)
                break;
            FD_ZERO(&set);
            FD_SET(fd, &set);
            if (select(fd + 1, &set, NULL, NULL, &tv) > 0)
                continue;
            break;
        }
        if (got <= 0)
            break;
        used += (size_t)got;
    }
    close(fd);
    if (used == n)
        return 1;
    crypto_wipe(out, n);
    return 0;
}
