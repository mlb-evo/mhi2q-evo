#ifndef VP_LOG_H
#define VP_LOG_H
/* Initialize before callbacks start; bounded process-lifetime queue. */
int vp_log_start(int fd);
int vp_log(const char *format, ...) __attribute__((format(printf, 1, 2)));
void vp_log_stop(void);
unsigned vp_log_dropped(void);
#endif
