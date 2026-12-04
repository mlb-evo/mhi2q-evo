#ifndef CM_USB_SUPERVISOR_H
#define CM_USB_SUPERVISOR_H
#include <signal.h>

struct cm_manager;
int cm_usb_supervise(struct cm_manager *, const volatile sig_atomic_t *interrupted);
#endif
