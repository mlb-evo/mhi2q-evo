#include "managed_profile.h"
#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "p5092_managed_profile.h"
int si_managed_profile_matches(const char *path) {
    unsigned char bytes[512];
    struct stat st;
    size_t used = 0;
    ssize_t count;
    int fd, matched = 0;
    if (!path || (fd = open(path, O_RDONLY | O_NONBLOCK)) < 0)
        return 0;
    if (fstat(fd, &st) < 0 || !S_ISREG(st.st_mode) || st.st_size != sizeof(si_managed_profile))
        goto done;
    while (used < sizeof(si_managed_profile)) {
        size_t want = sizeof(si_managed_profile) - used;
        if (want > sizeof(bytes))
            want = sizeof(bytes);
        count = read(fd, bytes, want);
        if (count < 0 && errno == EINTR)
            continue;
        if (count <= 0 || memcmp(bytes, si_managed_profile + used, (size_t)count))
            goto done;
        used += (size_t)count;
    }
    do {
        count = read(fd, bytes, 1);
    } while (count < 0 && errno == EINTR);
    matched = count == 0;
done:
    close(fd);
    return matched;
}
