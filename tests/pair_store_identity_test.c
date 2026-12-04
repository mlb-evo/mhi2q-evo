#define _DARWIN_C_SOURCE
#define _DEFAULT_SOURCE
#define _POSIX_C_SOURCE 200809L
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int fail_entropy, fail_sync, write_mode, setter_calls, fail_create, fail_setter;
static int identity_open(const char *path, int flags, ...) {
    mode_t mode = 0;
    if (flags & O_CREAT) {
        va_list args;
        va_start(args, flags);
        mode = (mode_t)va_arg(args, int);
        va_end(args);
    }
    if (fail_entropy && (!strcmp(path, "/dev/urandom") || !strcmp(path, "/dev/random"))) {
        errno = EIO;
        return -1;
    }
    if (fail_create && (flags & O_CREAT)) {
        errno = EROFS;
        return -1;
    }
    return open(path, flags, mode);
}
static int identity_fcntl(int fd, int command, int value) {
    int result;
    if (fail_setter) {
        errno = EBADF;
        return -1;
    }
    result = fcntl(fd, command, value);
    assert(command == F_SETFD);
    ++setter_calls;
    return result < 0 ? result : 7; /* Perform real operation before positive QNX success. */
}
static ssize_t identity_write(int fd, const void *data, size_t size) {
    if (write_mode == 1) {
        write_mode = 2;
        errno = EINTR;
        return -1;
    }
    if (write_mode == 2 && size > 3) {
        size = 3;
    }
    if (write_mode == 3) {
        return 0;
    }
    return write(fd, data, size);
}
static int identity_fsync(int fd) {
    if (fail_sync) {
        errno = EIO;
        return -1;
    }
    return fsync(fd);
}
#define open identity_open
#define fcntl identity_fcntl
#define write identity_write
#define fsync identity_fsync
#include "../src/carplay_manager/airplay/pairing/pair_store.c"
#undef open
#undef fcntl
#undef write
#undef fsync

static void put(const char *path, const void *data, size_t size) {
    int fd = open(path, O_WRONLY | O_CREAT | O_EXCL, 0600);
    assert(fd >= 0 && write(fd, data, size) == (ssize_t)size);
    assert(!close(fd));
}
int main(void) {
    /* Independent existing WCPID1 vector: UUID plus RFC 8032 test-1 seed/key. */
    static const unsigned char vector[] =
        "WCPID1\0\0"
        "01234567-89ab-4cde-8123-456789abcdef"
        "\x9d\x61\xb1\x9d\xef\xfd\x5a\x60\xba\x84\x4a\xf4\x92\xec\x2c\xc4"
        "\x44\x49\xc5\x69\x7b\x32\x69\x19\x70\x3b\xac\x03\x1c\xae\x7f\x60";
    static const unsigned char public_key[] =
        "\xd7\x5a\x98\x01\x82\xb1\x0a\xb7\xd5\x4b\xfe\xd3\xc9\x64\x07\x3a"
        "\x0e\xe1\x72\xf3\xda\xa6\x23\x25\xaf\x02\x1a\x68\xf7\x07\x51\x1a";
    char directory[] = "/private/tmp/pair-identity-XXXXXX", path[256], peer[256], other[256];
    struct pair_store_identity first, next;
    struct pair_store_peer phone = {0}, loaded;
    struct stat st;
    const char *operation;
    unsigned char bytes[76];
    size_t used;
    assert(mkdtemp(directory));
    snprintf(path, sizeof(path), "%s/identity", directory);
    snprintf(peer, sizeof(peer), "%s/peer", directory);
    snprintf(other, sizeof(other), "%s/other", directory);
    put(path, vector, sizeof(vector) - 1);
    fail_entropy = 1; /* Existing identity never needs randomness or rewriting. */
    assert(pair_store_identity_load_or_create(path, peer, &first, &operation));
    assert(!strcmp(first.id, "01234567-89ab-4cde-8123-456789abcdef"));
    assert(!memcmp(first.pk, public_key, sizeof(first.pk)));
    assert(pair_store_read_file(path, bytes, sizeof(bytes), &used));
    assert(used == sizeof(bytes) && !memcmp(bytes, vector, used));
    assert(!unlink(path));
    assert(!pair_store_identity_load_or_create(path, peer, &next, &operation) &&
           access(path, F_OK));
    fail_entropy = 0;
    write_mode = 1;
    assert(pair_store_identity_load_or_create(path, peer, &first, &operation));
    write_mode = 0;
    assert(setter_calls > 0 && !stat(path, &st) && (st.st_mode & 0777) == 0600);
    assert(strlen(first.id) == 36 && first.id[14] == '4' && strchr("89ab", first.id[19]));
    assert(pair_store_identity_load_or_create(path, peer, &next, &operation));
    assert(!memcmp(&first, &next, sizeof(first)));
    assert(pair_store_identity_load_or_create(other, peer, &next, &operation));
    assert(strcmp(first.id, next.id) && memcmp(first.pk, next.pk, sizeof(first.pk)));
    assert(!unlink(other));
    phone.present = 1;
    phone.id_n = 5;
    memcpy(phone.id, "phone", phone.id_n);
    memset(phone.pk, 42, sizeof(phone.pk));
    assert(pair_store_peer_save(peer, "0123456789abcdef0123456789abcdef", &first, &phone));
    assert(pair_store_identity_load_or_create(path, peer, &next, &operation));
    assert(pair_store_peer_load(peer, &next, &loaded) && loaded.present);
    assert(!memcmp(loaded.pk, phone.pk, sizeof(phone.pk)));
    assert(!unlink(path));
    assert(!pair_store_identity_load_or_create(path, peer, &next, &operation) &&
           access(path, F_OK));
    assert(!unlink(peer));
    put(path, "bad", 3);
    assert(!pair_store_identity_load_or_create(path, peer, &next, &operation));
    assert(!stat(path, &st) && st.st_size == 3); /* Never repair malformed state. */
    assert(!unlink(path));
    assert(!symlink(other, path));
    assert(!pair_store_identity_load_or_create(path, peer, &next, &operation) &&
           access(other, F_OK));
    assert(!unlink(path));
    fail_create = 1;
    assert(!pair_store_identity_load_or_create(path, peer, &next, &operation) && errno == EROFS &&
           access(path, F_OK));
    assert(!strcmp(operation, "identity_create"));
    fail_create = 0;
    fail_setter = 1;
    assert(!pair_store_identity_load_or_create(path, peer, &next, &operation) &&
           access(path, F_OK));
    fail_setter = 0;
    fail_sync = 1;
    assert(!pair_store_identity_load_or_create(path, peer, &next, &operation) &&
           access(path, F_OK));
    assert(!strcmp(operation, "identity_fsync"));
    fail_sync = 0;
    write_mode = 3;
    assert(!pair_store_identity_load_or_create(path, peer, &next, &operation) &&
           access(path, F_OK));
    write_mode = 0;
    assert(!rmdir(directory));
    return 0;
}
