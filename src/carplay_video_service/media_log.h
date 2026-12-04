#ifndef VS_MEDIA_LOG_H
#define VS_MEDIA_LOG_H
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <stdarg.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <pthread.h>
#include "../common/async_log.h"
#define LOG_WARN(module, ...) cp_log_module(module, __VA_ARGS__)
#endif
