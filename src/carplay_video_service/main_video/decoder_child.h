#ifndef WIRELESS_DECODER_CHILD_H
#define WIRELESS_DECODER_CHILD_H
#include <sys/types.h>
#include <stdint.h>
struct wdc_child {
    pid_t pid;
    int status, error;
    unsigned stopping, killed;
    uint64_t stop_at, now;
};
/* Launch the selected main profile with fd3; caller owns returned socket and original logfd.
 * Fresh/reaped child only. Main children always use --display --no-overlay.
 * No endpoint file, shell or global signals. */
int wdc_launch(struct wdc_child *, const char *absolute_path, int logfd, unsigned seconds,
               uint64_t now, int *socket_fd);
/* 0 running, 1 reaped, -1 wait/clock error. Continue polling after stop. */
int wdc_poll(struct wdc_child *, uint64_t now);
void wdc_stop(struct wdc_child *, uint64_t now);
#endif
