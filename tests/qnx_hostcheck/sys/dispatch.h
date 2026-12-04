#ifndef MAP_PROBE_HOSTCHECK_DISPATCH_H
#define MAP_PROBE_HOSTCHECK_DISPATCH_H
/* Test-only API shape. The QNX build uses the real SDK header and libc. */
typedef void dispatch_t;
typedef struct {
    int test_fd;
} name_attach_t;
name_attach_t *name_attach(dispatch_t *, const char *, unsigned);
int name_detach(name_attach_t *, unsigned);
#endif
