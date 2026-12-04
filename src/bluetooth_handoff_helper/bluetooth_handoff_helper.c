/* Isolated P5092 typed COMM client. stdin EOF restores Nothing. */
#define _POSIX_C_SOURCE 200809L
#include "../common/async_log.h"
#include "p5092_abi.h"
#include "framework_config.h"
#include <ctype.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <pthread.h>
#include <stddef.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/select.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#ifdef __QNXNTO__
typedef char ph_svc_layout[(sizeof(struct ph_svc) == PH_SVC_STORAGE_BYTES) ? 1 : -1];
typedef char ph_interface_layout[(offsetof(struct ph_proxy_tracked, interface_pointer) ==
                                  PH_PROXY_TYPED_INTERFACE_OFFSET)
                                     ? 1
                                     : -1];
#endif
struct library {
    const char *path;
    size_t size;
    uint32_t crc;
    void *handle;
};
static struct library libraries[] = {
    {"/eso/lib/libosal.so", 520192, 0xa783172cu, NULL},
    {"/eso/lib/libiplcommon.so", 303104, 0xa2131964u, NULL},
    {"/eso/lib/libutil.so", 954368, 0x062938d7u, NULL},
    {"/eso/lib/libcomm.so", 827392, 0x3b6f7104u, NULL},
    {"/eso/lib/factories/libasimmxconnectivity_bluetoothproxy.so", 77360, 0xf6cb7fb6u, NULL}};
static volatile sig_atomic_t stopping;
static pthread_mutex_t bt_state_mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t log_shutdown_mutex = PTHREAD_MUTEX_INITIALIZER;
static unsigned bt_state_events, last_bt_state;
static void shutdown_log(void) {
    pthread_mutex_lock(&log_shutdown_mutex);
    cp_log_stop();
    pthread_mutex_unlock(&log_shutdown_mutex);
}
/* Native COMM workers are not joined by this adapter. Normal exit() runs
 * brokerproxy's static CounterProbe destructor while those workers can still
 * use its cached pointer (P5092 0x5ec4). Keep native objects alive until the
 * kernel terminates the process. Every terminal path drains our logger first;
 * do not call native destructors, dlclose, or return from main after dlopen. */
static void finish_process(int status) __attribute__((noreturn));
static void finish_process(int status) {
    cp_log_printf("bluetooth_handoff=process_exit code=%d native_cleanup=process\n", status);
    shutdown_log();
    _exit(status);
}
/* Queue each initialization record as one bounded diagnostic.
 * errno_after is observation, not COMM error status. */
static void initialization_log(const char *format, ...) {
    char record[512];
    va_list args;
    int length, saved_errno = errno;
    va_start(args, format);
    length = vsnprintf(record, sizeof(record), format, args);
    va_end(args);
    if (length > 0 && (size_t)length < sizeof(record))
        (void)cp_log_printf("%s", record);
    errno = saved_errno;
}
static double initialization_time_ms(void) {
    struct timespec stamp;
    int saved_errno = errno;
    double value = -1;
    if (!clock_gettime(CLOCK_MONOTONIC, &stamp))
        value = (double)stamp.tv_sec * 1000 + (double)stamp.tv_nsec / 1000000;
    errno = saved_errno;
    return value;
}
static const char *native_stage = "libraries";
static double initialization_begin(const char *stage) {
    native_stage = stage;
    double start = initialization_time_ms();
    initialization_log("bluetooth_handoff=initializing stage=%s mono_ms=%.0f\n", stage, start);
    errno = 0;
    return start;
}
static void initialization_end(const char *stage, double start, int native_errno) {
    double end = initialization_time_ms();
    initialization_log("bluetooth_handoff=initialized stage=%s elapsed_ms=%.0f errno_after=%d\n",
                       stage, start >= 0 && end >= start ? end - start : -1, native_errno);
}
/* ErrorStorage is thread-local. Keep its native allocation alive until exit;
 * callbacks copy scalar/source evidence only, never arbitrary native reasons. */
static void *native_error_storage;
static const void *(*native_error_get)(void);
static int (*native_error_is_error)(int);
static uint32_t native_word(const void *object, size_t offset) {
    uint32_t value;
    memcpy(&value, (const unsigned char *)object + offset, sizeof(value));
    return value;
}
#ifndef BT_HANDOFF_NATIVE_POINTER
#define BT_HANDOFF_NATIVE_POINTER(value) ((const void *)(uintptr_t)(value))
#endif
static const void *native_pointer(const void *object, size_t offset) {
    return BT_HANDOFF_NATIVE_POINTER(native_word(object, offset));
}
static void native_source_name(char *out, size_t capacity, const char *source) {
    size_t i, start = 0, length = 0;
    if (!source) {
        snprintf(out, capacity, "unavailable");
        return;
    }
    for (i = 0; i < PH_NATIVE_TEXT_LIMIT && source[i]; ++i) {
        if (source[i] == '/')
            start = i + 1;
    }
    if (i == PH_NATIVE_TEXT_LIMIT) {
        snprintf(out, capacity, "overlong");
        return;
    }
    for (i = start; source[i] && length + 1 < capacity; ++i) {
        unsigned char c = (unsigned char)source[i];
        out[length++] = (isalnum(c) || c == '_' || c == '.' || c == '-') ? (char)c : '_';
    }
    out[length] = 0;
}
static int native_reason_is_stream_end(const char *reason) {
    static const char expected[] =
        "end of binary i/o stream has been reached. no more i/o possible";
    return reason && !strncmp(reason, expected, sizeof(expected));
}
static void native_error_chain(const char *origin, const void *error, unsigned reported_count) {
    unsigned count = 0;
    int saved_errno = errno;
    while (error && count < PH_ERROR_CHAIN_LIMIT) {
        char source[80], config_file[80];
        static const char missing_json[] = "JSONParser: Given file not found: ";
        const char *reason = native_pointer(error, PH_ERROR_REASON_OFFSET);
        native_source_name(source, sizeof(source), native_pointer(error, PH_ERROR_FILE_OFFSET));
        initialization_log(
            "bluetooth_handoff=native_error stage=%s origin=%s index=%u "
            "id=%u source=%s line=%u reason_class=%s\n",
            native_stage, origin, count, (unsigned)native_word(error, PH_ERROR_ID_OFFSET), source,
            (unsigned)native_word(error, PH_ERROR_LINE_OFFSET),
            native_reason_is_stream_end(reason) ? "binary_stream_end" : "unclassified");
        if (reason && !strncmp(reason, missing_json, sizeof(missing_json) - 1)) {
            native_source_name(config_file, sizeof(config_file), reason + sizeof(missing_json) - 1);
            initialization_log("bluetooth_handoff=config_error stage=%s kind=json_file_missing "
                               "file=%s\n",
                               native_stage, config_file);
        }
        ++count;
        error = native_pointer(error, PH_ERROR_NEXT_OFFSET);
    }
    initialization_log("bluetooth_handoff=native_error_chain stage=%s origin=%s retained=%u "
                       "reported=%u truncated=%d\n",
                       native_stage, origin, count, reported_count,
                       error != NULL || reported_count > PH_ERROR_CHAIN_LIMIT);
    errno = saved_errno;
}
static void native_error_action(void *context, const char *message, const void *error,
                                unsigned count) {
    (void)context;
    (void)message;
    native_error_chain("action", error, count);
}
static void native_error_checkpoint(void) {
    int saved_errno = errno;
    if (native_error_get && native_error_is_error) {
        const void *error = native_error_is_error(0) ? native_error_get() : NULL;
        if (error)
            native_error_chain("checkpoint", error, 0);
        else
            initialization_log("bluetooth_handoff=native_error_none stage=%s\n", native_stage);
    }
    errno = saved_errno;
}
/* AgentBase retains the receiver pointer. Static lifetime also covers workers
 * that report after start() returns. Event/Detail are each one native int. */
struct startup_receiver {
    void **vtable;
};
static pthread_mutex_t startup_mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t startup_condition = PTHREAD_COND_INITIALIZER;
static unsigned startup_events;
static int startup_event, startup_detail;
static unsigned startup_started, startup_failed;
static void startup_receiver_destroy(void *self) {
    (void)self;
    cp_log_puts("bluetooth_handoff=start_receiver_destroy");
}
static void startup_receive(void *self, const int *event, const int *detail) {
    int saved_errno = errno;
    (void)self;
    pthread_mutex_lock(&startup_mutex);
    ++startup_events;
    startup_event = *event;
    startup_detail = *detail;
    if (*event == PH_START_EVENT_STARTED)
        startup_started = 1;
    else {
        /* A failed/unknown event cannot be undone by a later started event.
         * Also stop an already connecting/active session on a late failure. */
        startup_failed = 1;
        stopping = 1;
    }
    pthread_cond_broadcast(&startup_condition);
    initialization_log("bluetooth_handoff=start_event sequence=%u event=%d detail=%d "
                       "kind=%s\n",
                       startup_events, startup_event, startup_detail,
                       startup_event == PH_START_EVENT_STARTED  ? "started"
                       : startup_event == PH_START_EVENT_FAILED ? "failed"
                                                                : "unknown");
    pthread_mutex_unlock(&startup_mutex);
    errno = saved_errno;
}
static void *startup_vtable[] = {(void *)startup_receiver_destroy, (void *)startup_receiver_destroy,
                                 (void *)startup_receive};
static struct startup_receiver startup_receiver = {startup_vtable};
static void agent_snapshot(const void *agent, const char *phase) {
    uint16_t agent_id, broker_id;
    const unsigned char *bytes = agent;
    memcpy(&agent_id, bytes + PH_AGENT_ID_OFFSET, sizeof(agent_id));
    memcpy(&broker_id, bytes + PH_AGENT_BROKER_ID_OFFSET, sizeof(broker_id));
    initialization_log("bluetooth_handoff=agent_snapshot phase=%s agent_id=%u broker_id=%u "
                       "transport_config=%u transport_setup=%u start_latch=%u dynamic_id=%u\n",
                       phase, (unsigned)agent_id, (unsigned)broker_id,
                       (unsigned)bytes[PH_AGENT_TRANSPORT_CONFIG_OFFSET],
                       (unsigned)bytes[PH_AGENT_TRANSPORT_SETUP_OFFSET],
                       (unsigned)bytes[PH_AGENT_START_LATCH_OFFSET],
                       (unsigned)bytes[PH_AGENT_DYNAMIC_ID_OFFSET]);
    pthread_mutex_lock(&startup_mutex);
    initialization_log("bluetooth_handoff=start_event_snapshot phase=%s events=%u "
                       "event=%d detail=%d\n",
                       phase, startup_events, startup_event, startup_detail);
    pthread_mutex_unlock(&startup_mutex);
}
static int initialize_agent(void *agent, const struct ph_string *name, const struct ph_string *node,
                            void (*ctor)(void *, const void *, const void *, int),
                            int (*start_agent)(void *, void *, int), int (*session_alive)(void)) {
    const unsigned char *bytes = agent;
    struct timespec deadline;
    uint16_t agent_id;
    double started = initialization_begin("agent");
    int result, native_errno, wait_result = 0, ready = 0;
    unsigned events, saw_started, failed;
    ctor(agent, name, node, 0);
    native_errno = errno;
    initialization_end("agent", started, native_errno);
    agent_snapshot(agent, "constructed");
    native_error_checkpoint();
    pthread_mutex_lock(&startup_mutex);
    startup_events = startup_started = startup_failed = 0;
    startup_event = startup_detail = 0;
    pthread_mutex_unlock(&startup_mutex);
    if (stopping || !session_alive()) {
        initialization_log("bluetooth_handoff=failed reason=agent_start_session_closed\n");
        return 0;
    }
    started = initialization_begin("agent_start");
    result = start_agent(agent, &startup_receiver, 0);
    native_errno = errno;
    initialization_end("agent_start", started, native_errno);
    initialization_log("bluetooth_handoff=agent_start_result result=%d errno_after=%d\n", result,
                       native_errno);
    agent_snapshot(agent, "start_returned");
    native_error_checkpoint();
    /* P5092 AgentStartStatus::receive/isStarted use the callback, not the
     * immediate local-start latch. Agent::alive emits started on broker
     * registration. The public start() true-only tail registers the diagnostic
     * FW_COMM_DumpModel; it is not a missing transport completion operation. */
    if (result || (bytes[PH_AGENT_DYNAMIC_ID_OFFSET] && bytes[PH_AGENT_TRANSPORT_CONFIG_OFFSET] &&
                   bytes[PH_AGENT_TRANSPORT_SETUP_OFFSET])) {
        if (!clock_gettime(CLOCK_REALTIME, &deadline)) {
            deadline.tv_sec += PH_START_TIMEOUT_SECONDS;
            initialization_log("bluetooth_handoff=start_wait timeout_seconds=%u\n",
                               PH_START_TIMEOUT_SECONDS);
            pthread_mutex_lock(&startup_mutex);
            while (!startup_started && !startup_failed && !stopping && !wait_result)
                wait_result = pthread_cond_timedwait(&startup_condition, &startup_mutex, &deadline);
            pthread_mutex_unlock(&startup_mutex);
        } else {
            wait_result = errno;
        }
    }
    pthread_mutex_lock(&startup_mutex);
    events = startup_events;
    saw_started = startup_started;
    failed = startup_failed;
    pthread_mutex_unlock(&startup_mutex);
    memcpy(&agent_id, bytes + PH_AGENT_ID_OFFSET, sizeof(agent_id));
    /* A callback received before timedwait returns wins over ETIMEDOUT at the
     * boundary. Native callback publication synchronizes the preceding ID and
     * transport writes. The local latch is diagnostic only and is not written. */
    if (saw_started && !failed && !stopping && session_alive() && agent_id &&
        !(agent_id & PH_AGENT_ID_PENDING_MASK) && bytes[PH_AGENT_TRANSPORT_CONFIG_OFFSET] &&
        bytes[PH_AGENT_TRANSPORT_SETUP_OFFSET])
        ready = 1;
    agent_snapshot(agent, "start_wait_end");
    native_error_checkpoint();
    initialization_log("bluetooth_handoff=agent_ready result=%d start_return=%d events=%u "
                       "started=%u failed=%u wait_result=%d agent_id=%u\n",
                       ready, result, events, saw_started, failed, wait_result, (unsigned)agent_id);
    if (!ready)
        initialization_log("bluetooth_handoff=failed reason=agent_not_ready\n");
    errno = native_errno;
    return ready;
}
static void stop_handler(int sig) {
    (void)sig;
    stopping = 1;
}
/* SIGALRM is blocked before the logger/native workers are created. Drain from
 * an ordinary thread, never from an asynchronous signal handler. */
static void *deadline_monitor(void *unused) {
    sigset_t signals;
    int sig, result;
    (void)unused;
    sigemptyset(&signals);
    sigaddset(&signals, SIGALRM);
    result = sigwait(&signals, &sig);
    cp_log_printf("bluetooth_handoff=deadline sigwait_result=%d\n", result);
    finish_process(result ? 1 : 124);
    return NULL;
}
static void *symbol(const char *name) {
    size_t i;
    for (i = 0; i < sizeof(libraries) / sizeof(libraries[0]); ++i) {
        void *p = dlsym(libraries[i].handle, name);
        if (p)
            return p;
    }
    cp_log_printf("bluetooth_handoff=failed reason=missing_symbol symbol=%s\n", name);
    finish_process(1);
}
static int fingerprint(const struct library *lib) {
    unsigned char buffer[4096];
    uint32_t crc = 0xffffffffu;
    size_t size = 0;
    ssize_t n;
    struct stat st;
    int fd = open(lib->path, O_RDONLY);
    if (fd < 0)
        return 0;
    if (fstat(fd, &st) || !S_ISREG(st.st_mode) || (size_t)st.st_size != lib->size) {
        close(fd);
        return 0;
    }
    while ((n = read(fd, buffer, sizeof(buffer))) > 0) {
        size_t i;
        unsigned bit;
        size += (size_t)n;
        for (i = 0; i < (size_t)n; ++i) {
            crc ^= buffer[i];
            for (bit = 0; bit < 8; ++bit)
                crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1u)));
        }
    }
    close(fd);
    return n == 0 && size == lib->size && (crc ^ 0xffffffffu) == lib->crc;
}
static int mac_valid(const char *s) {
    size_t i;
    if (strlen(s) != PH_MAC_LENGTH)
        return 0;
    for (i = 0; i < PH_MAC_LENGTH; ++i) {
        if (i % 3 == 2) {
            if (s[i] != ':')
                return 0;
        } else if (!((s[i] >= '0' && s[i] <= '9') || (s[i] >= 'A' && s[i] <= 'F') ||
                     (s[i] >= 'a' && s[i] <= 'f')))
            return 0;
    }
    return 1;
}
/* Reply decoder 0x100f4 uses slots 0..5; native clientChange 0xeefc
 * uses slots 6/7 for connection/disconnection. No destructor prefix. */
static void reply_array(void *self, const struct ph_shared *addresses) {
    (void)self;
    (void)addresses;
    cp_log_puts("bluetooth_handoff_reply=array_event");
}
static const char *bt_state_name(unsigned state) {
    switch (state) {
    case PH_BT_UNKNOWN:
        return "BT_UNKNOWN";
    case PH_BT_ACTIVE:
        return "BT_ACTIVE";
    case PH_BT_NOT_READY:
        return "BT_NOT_READY";
    case PH_BT_NOT_ACTIVE:
        return "BT_NOT_ACTIVE";
    case PH_BT_NOT_AVAILABLE_CODING:
        return "BT_NOT_AVAILABLE_CODING";
    case PH_BT_NOT_AVAILABLE_ADAPTATION:
        return "BT_NOT_AVAILABLE_ADAPTATION";
    case PH_BT_NOT_AVAILABLE_FEC:
        return "BT_NOT_AVAILABLE_FEC";
    case PH_BT_NOT_AVAILABLE_ERROR:
        return "BT_NOT_AVAILABLE_ERROR";
    default:
        return "UNRECOGNIZED";
    }
}
static void reply_bt_state(void *self, unsigned state) {
    (void)self;
    pthread_mutex_lock(&bt_state_mutex);
    last_bt_state = state;
    ++bt_state_events;
    pthread_mutex_unlock(&bt_state_mutex);
    cp_log_printf(
        "bluetooth_handoff_reply=bt_state state=%u name=%s profile_disconnect_confirmed=0\n", state,
        bt_state_name(state));
}
static int restored_bt_active(unsigned before, unsigned *state, unsigned *events) {
    int active;
    pthread_mutex_lock(&bt_state_mutex);
    *state = last_bt_state;
    *events = bt_state_events;
    active = *events != before && *state == PH_BT_ACTIVE;
    pthread_mutex_unlock(&bt_state_mutex);
    return active;
}
static void reply_array_two_flags(void *self, const struct ph_shared *addresses, unsigned char a,
                                  unsigned char b) {
    (void)self;
    (void)addresses;
    cp_log_printf("bluetooth_handoff_reply=two_flags first=%u second=%u\n", a, b);
}
static void reply_two_arrays(void *self, const struct ph_shared *a, const struct ph_shared *b) {
    (void)self;
    (void)a;
    (void)b;
    cp_log_puts("bluetooth_handoff_reply=two_arrays");
}
static void reply_array_flag(void *self, const struct ph_shared *a, unsigned char flag) {
    (void)self;
    (void)a;
    cp_log_printf("bluetooth_handoff_reply=flag value=%u\n", flag);
}
static void reply_client_connected(void *self, unsigned client_id) {
    (void)self;
    cp_log_printf("bluetooth_handoff_reply=client_connected client_id=%u\n", client_id);
}
static void reply_client_disconnected(void *self, unsigned client_id) {
    (void)self;
    cp_log_printf("bluetooth_handoff_reply=client_disconnected client_id=%u\n", client_id);
}
static void *reply_vtable[PH_REPLY_VTABLE_SLOTS] = {
    (void *)reply_array,
    (void *)reply_bt_state,
    (void *)reply_array_two_flags,
    (void *)reply_two_arrays,
    (void *)reply_array_flag,
    (void *)reply_array_flag,
    [PH_REPLY_CLIENT_CONNECTED_SLOT] = (void *)reply_client_connected,
    [PH_REPLY_CLIENT_DISCONNECTED_SLOT] = (void *)reply_client_disconnected};
static void uuid(struct ph_uuid *out, const struct ph_uuid_fields *fields) {
    void (*ctor)(void *, uint32_t, uint32_t, uint32_t, unsigned short, unsigned char, unsigned char,
                 unsigned char, unsigned char, unsigned char, unsigned char);
    ctor = symbol("_ZN3ipl4UUIDC1Ejjjthhhhhh");
    ctor(out, fields->a, fields->b, fields->c, (unsigned short)fields->d, fields->e, fields->f,
         fields->g, fields->h, fields->i, fields->j);
}
static int update(struct ph_proxy *proxy, unsigned mode, const char *address) {
    struct ph_shared array, string;
    struct ph_array *items;
    struct ph_proxy_tracked *tracked = proxy->tracked;
    void *interface_pointer;
    int result;
    void (*create_array)(void *, unsigned) = symbol("_ZN14CITypesFactory17createStringArrayEj");
    void (*create_string)(void *, const char *, unsigned) =
        symbol("_ZN14CITypesFactory12createStringEPKcN4util20UnicodeString_common8EncodingE");
    void (*assign)(void *, const void *) = symbol("_ZN4util20SharedPtrDefaultBaseaSERKS0_");
    void (*destroy)(void *) = symbol("_ZN4util20SharedPtrDefaultBaseD1Ev");
    int (*call)(void *, unsigned, const struct ph_shared *);
    if (!tracked || tracked->state != PH_LIFECYCLE_ALIVE || !tracked->interface_pointer)
        return -1;
    interface_pointer = tracked->interface_pointer;
    call = *(void **)(*(void **)interface_pointer);
    if ((uintptr_t)call != (uintptr_t)dlsym(libraries[4].handle, "getProxyStubFactory") -
                               PH_PROXY_FACTORY_ENTRY + PH_UPDATE_MODE_ENTRY) {
        cp_log_puts("bluetooth_handoff=failed reason=typed_interface_mismatch");
        return -1;
    }
    create_array(&array, address ? 1 : 0);
    items = array.pointer;
    if (!items || items->count != (address ? 1u : 0u) || (address && !items->elements)) {
        destroy(&array);
        return -1;
    }
    if (address) {
        create_string(&string, address, PH_STRING_ENCODING_SELECTOR);
        if (!string.pointer) {
            destroy(&string);
            destroy(&array);
            return -1;
        }
        assign(items->elements, &string);
        destroy(&string);
    }
    result = call(interface_pointer, mode, &array);
    destroy(&array);
    cp_log_printf("bluetooth_handoff=dispatch mode=%u result=%d profile_disconnect_confirmed=0\n",
                  mode, result);
    return result;
}
static int session_open(void) {
    fd_set fds;
    struct timeval timeout = {0, 0};
    char byte;
    int result;
    FD_ZERO(&fds);
    FD_SET(STDIN_FILENO, &fds);
    result = select(STDIN_FILENO + 1, &fds, NULL, NULL, &timeout);
    if (result < 0)
        return errno == EINTR;
    if (!result)
        return 1;
    /* Parent writes nothing. EOF or any unexpected input ends this epoch. */
    (void)read(STDIN_FILENO, &byte, 1);
    return 0;
}
int main(int argc, char **argv) {
    sigset_t deadline_signals;
    pthread_t deadline_thread;
    int deadline_result;
    sigemptyset(&deadline_signals);
    sigaddset(&deadline_signals, SIGALRM);
    deadline_result = pthread_sigmask(SIG_BLOCK, &deadline_signals, NULL);
    if (cp_log_start(STDOUT_FILENO, "BH"))
        return 1;
    if (deadline_result) {
        cp_log_printf("bluetooth_handoff=failed reason=deadline_mask result=%d\n", deadline_result);
        finish_process(1);
    }
    unsigned char osal[1];
    void *agent, *implementation = reply_vtable;
    struct ph_string name = {sizeof(PH_AGENT_NAME) - 1, sizeof(PH_AGENT_NAME) - 1, PH_AGENT_NAME};
    struct ph_string node = {3, 3, "mmx"};
    struct ph_instance instance;
    struct ph_uuid key;
    struct ph_identity identity;
    struct ph_shared factory;
    struct ph_registration registration;
    struct ph_proxy proxy;
    struct ph_svc *svc;
    struct library config;
    size_t i;
    int rc = 1, lock_fd, native_errno;
    double initialization_started;
    time_t until;
    void (*osal_ctor)(void *, int, int);
    void (*util_init)(const char *, int, int, int, int);
    void (*agent_ctor)(void *, const void *, const void *, int);
    int (*agent_start)(void *, void *, int);
    void (*factory_create)(void *, void *, const char *, const char *);
    void (*lifecycle_ctor)(void *, int, void *);
    void (*shared_copy)(void *, const void *);
    void (*proxy_ctor)(void *, const void *, const void *, unsigned, void *);
    void (*register_service)(void *);
    void (*connect_proxy)(void *);
    void (*disconnect_proxy)(void *);
    void (*unregister_service)(const void *);
    int (*is_alive)(const void *);
    void *(*allocate)(size_t);
    if (argc != 3 || argv[1][0] != '/' || !mac_valid(argv[2]))
        finish_process(2);
    if (!bt_handoff_framework_path_valid(argv[1])) {
        cp_log_puts("bluetooth_handoff=failed reason=config_filename "
                    "required_suffix=" BT_HANDOFF_FRAMEWORK_JSON_SUFFIX);
        finish_process(1);
    }
    config.path = argv[1];
    config.size = PH_FRAMEWORK_SIZE;
    config.crc = PH_FRAMEWORK_CRC32;
    config.handle = NULL;
    if (!fingerprint(&config)) {
        cp_log_printf("bluetooth_handoff=failed reason=config_fingerprint\n");
        finish_process(1);
    }
    deadline_result = pthread_create(&deadline_thread, NULL, deadline_monitor, NULL);
    if (!deadline_result)
        deadline_result = pthread_detach(deadline_thread);
    if (deadline_result) {
        cp_log_printf("bluetooth_handoff=failed reason=deadline_monitor result=%d\n",
                      deadline_result);
        finish_process(1);
    }
    alarm(PH_CONNECT_TIMEOUT_SECONDS);
    if (setenv("IPL_CONFIG_FILE_FRAMEWORK", argv[1], 1)) {
        initialization_log("bluetooth_handoff=failed reason=framework_override errno=%d\n", errno);
        finish_process(1);
    }
    initialization_log("bluetooth_handoff=initialization_diagnostics revision=2 pid=%ld "
                       "agent=%s node=mmx agent_storage_bytes=%u\n",
                       (long)getpid(), PH_AGENT_NAME, (unsigned)PH_AGENT_STORAGE_BYTES);
    initialization_log("bluetooth_handoff=framework_verified path=%s bytes=%lu crc32=%08x "
                       "override_matches=%d\n",
                       config.path, (unsigned long)config.size, (unsigned)config.crc,
                       getenv("IPL_CONFIG_FILE_FRAMEWORK") != NULL &&
                           !strcmp(getenv("IPL_CONFIG_FILE_FRAMEWORK"), config.path));
    for (i = 0; i < sizeof(libraries) / sizeof(libraries[0]); ++i) {
        if (!fingerprint(&libraries[i])) {
            cp_log_printf("bluetooth_handoff=failed reason=library_fingerprint path=%s\n",
                          libraries[i].path);
            finish_process(1);
        }
    }
    for (i = 0; i < sizeof(libraries) / sizeof(libraries[0]); ++i) {
        libraries[i].handle = dlopen(libraries[i].path, RTLD_NOW | RTLD_GLOBAL);
        if (!libraries[i].handle) {
            cp_log_printf("bluetooth_handoff=failed reason=dlopen path=%s error=%s\n",
                          libraries[i].path, dlerror());
            finish_process(1);
        }
    }
    {
        void (*error_ctor)(void *, void (*)(void *, const char *, const void *, unsigned));
        error_ctor = symbol("_ZN3ipl18CustomErrorStorageC1EPFvPvPKcPKNS_11ErrorObjectEjE");
        native_error_get = symbol("_ZN3ipl12ErrorStorage3getEv");
        native_error_is_error = symbol("_ZN3ipl12ErrorStorage7isErrorEb");
        native_error_storage = calloc(1, PH_ERROR_STORAGE_BYTES);
        if (!native_error_storage)
            finish_process(1);
        error_ctor(native_error_storage, native_error_action);
        cp_log_puts("bluetooth_handoff=error_storage_ready scope=main_thread");
    }
    osal_ctor = symbol("_ZN4osal4OsalC1Ebb");
    util_init = symbol("_ZN4util4Util4initEPKcbbbb");
    agent_ctor = symbol(
        "_ZN4comm5AgentC1ERKN3ipl12basic_stringIcNS1_11char_traitsIcEENS1_9allocatorIcEEEES9_b");
    agent_start = symbol("_ZN4comm5Agent5startEPNS_25AgentStarterEventReceiverEb");
    factory_create = symbol("_ZN4comm11AgentCommon29createSingleThreadedAOFactoryEPKcS2_");
    lifecycle_ctor =
        symbol("_ZN4comm13LifecycleImplC1ENS_9Lifecycle5StateEPNS_17LifecycleListenerE");
    shared_copy = symbol("_ZN4util20SharedPtrDefaultBaseC1ERKS0_");
    proxy_ctor = symbol("_ZN4comm5ProxyC1ERKNS_11TrackedBase12IdentityArgsERKNS_"
                        "19ServiceRegistrationENS_14InterfaceStyleEPNS_17LifecycleListenerE");
    register_service = symbol("_ZN4comm19ServiceRegistration15registerServiceEv");
    unregister_service = symbol("_ZNK4comm19ServiceRegistration17unregisterServiceEv");
    connect_proxy = symbol("_ZN4comm5Proxy7connectEv");
    disconnect_proxy = symbol("_ZN4comm5Proxy10disconnectEv");
    is_alive = symbol("_ZNK4comm5Proxy7isAliveEv");
    allocate = symbol("_Znwj");
    cp_log_puts("bluetooth_handoff=initializing stage=osal");
    lock_fd = open(PH_LOCK_PATH, O_WRONLY | O_CREAT | O_EXCL, 0600);
    if (lock_fd < 0) {
        cp_log_printf("bluetooth_handoff=failed reason=client_lock operation=open errno=%d\n",
                      errno);
        finish_process(1);
    }
    if (fcntl(lock_fd, F_SETFD, FD_CLOEXEC)) {
        close(lock_fd);
        unlink(PH_LOCK_PATH);
        finish_process(1);
    }
    initialization_started = initialization_begin("osal_constructor");
    osal_ctor(osal, 0, 0);
    native_errno = errno;
    initialization_end("osal_constructor", initialization_started, native_errno);
    native_error_checkpoint();
    initialization_started = initialization_begin("util");
    util_init(PH_AGENT_NAME, 0, 0, 0, 0);
    native_errno = errno;
    initialization_end("util", initialization_started, native_errno);
    native_error_checkpoint();
    signal(SIGTERM, stop_handler);
    signal(SIGINT, stop_handler);
    signal(SIGPIPE, SIG_IGN);
    agent = calloc(1, PH_AGENT_STORAGE_BYTES);
    if (!agent) {
        initialization_log("bluetooth_handoff=failed reason=agent_allocation errno=%d bytes=%u\n",
                           errno, (unsigned)PH_AGENT_STORAGE_BYTES);
        finish_process(1);
    }
    if (!initialize_agent(agent, &name, &node, agent_ctor, agent_start, session_open))
        finish_process(1);
    cp_log_puts("bluetooth_handoff=initializing stage=reply_factory");
    factory_create(&factory, agent, PH_INAME, PH_AGENT_NAME);
    if (!factory.pointer)
        finish_process(1);
    svc = allocate(sizeof(*svc));
    memset(svc, 0, sizeof(*svc));
    lifecycle_ctor(svc, PH_LIFECYCLE_INITIAL, NULL);
    *(void **)svc = (void **)symbol("_ZTVN4comm10SvcTrackedE") + PH_VTABLE_PREFIX_WORDS;
    uuid(&svc->instance.key, &ph_reply_key);
    svc->instance.index = PH_REPLY_INSTANCE;
    uuid(&svc->owned_key, &ph_reply_interface_key);
    svc->interface_key = &svc->owned_key;
    svc->name = PH_INAME;
    svc->style = PH_STYLE_TYPED;
    svc->references = PH_TRACKED_OWNED_REFERENCES;
    svc->implementation = &implementation;
    shared_copy(&svc->factory, &factory);
    registration.vtable =
        (void **)symbol("_ZTVN4comm19ServiceRegistrationE") + PH_VTABLE_PREFIX_WORDS;
    registration.lifecycle_vtable =
        (void **)symbol("_ZTVN4comm19ServiceRegistrationE") + PH_REG_LIFECYCLE_VTABLE_WORDS;
    registration.tracked = svc;
    memset(&instance, 0, sizeof(instance));
    memset(&key, 0, sizeof(key));
    uuid(&instance.key, &ph_service_key);
    instance.index = PH_SERVICE_INSTANCE;
    uuid(&key, &ph_service_interface_key);
    identity.instance = &instance;
    identity.interface_key = &key;
    identity.name = PH_INAME;
    proxy_ctor(&proxy, &identity, &registration, PH_STYLE_TYPED, NULL);
    cp_log_puts("bluetooth_handoff=initializing stage=register_reply");
    register_service(&registration);
    cp_log_puts("bluetooth_handoff=initializing stage=connect_proxy");
    connect_proxy(&proxy);
    cp_log_puts("bluetooth_handoff=connecting app_ready_gate=0");
    until = time(NULL) + PH_CONNECT_TIMEOUT_SECONDS;
    while (!stopping && session_open() && !is_alive(&proxy) && time(NULL) < until) {
        struct timespec delay = {0, 100000000};
        nanosleep(&delay, NULL);
    }
    if (!stopping && session_open() && is_alive(&proxy)) {
        alarm(0);
        if (!update(&proxy, PH_MODE_CARPLAY, argv[2])) {
            rc = 0;
            while (!stopping) {
                char b;
                fd_set readfds;
                struct timeval timeout = {1, 0};
                FD_ZERO(&readfds);
                FD_SET(STDIN_FILENO, &readfds);
                if (select(STDIN_FILENO + 1, &readfds, NULL, NULL, &timeout) > 0 &&
                    read(STDIN_FILENO, &b, 1) <= 0)
                    break;
                if (!is_alive(&proxy)) {
                    rc = 1;
                    break;
                }
            }
            alarm(PH_RESTORE_TIMEOUT_SECONDS);
            {
                unsigned before;
                int active_observed = 0, dispatch_result;
                unsigned state, events;
                pthread_mutex_lock(&bt_state_mutex);
                before = bt_state_events;
                pthread_mutex_unlock(&bt_state_mutex);
                dispatch_result = update(&proxy, PH_MODE_NOTHING, NULL);
                if (!dispatch_result) {
                    until = time(NULL) + PH_RESTORE_TIMEOUT_SECONDS - 1;
                    while (time(NULL) < until && !active_observed) {
                        struct timespec delay = {0, 100000000};
                        active_observed = restored_bt_active(before, &state, &events);
                        if (!active_observed)
                            nanosleep(&delay, NULL);
                    }
                }
                /* Unsolicited state publication has no request correlation ID. This
                 * observes ACTIVE after the dispatch boundary, not an ACK for
                 * mode 0 or proof of restored profiles/reconnection. */
                active_observed = restored_bt_active(before, &state, &events) && !dispatch_result;
                cp_log_printf("bluetooth_handoff=restore dispatch_result=%d bt_active_observed=%d "
                              "state=%u name=%s new_state_event=%d profiles_restored_confirmed=0\n",
                              dispatch_result, active_observed, state, bt_state_name(state),
                              events != before);
                if (!active_observed)
                    rc = 1;
            }
        }
    } else
        cp_log_puts("bluetooth_handoff=failed reason=connect_timeout_or_stopped");
    alarm(PH_RESTORE_TIMEOUT_SECONDS);
    disconnect_proxy(&proxy);
    unregister_service(&registration);
    /* Process exit releases OS resources; no dlclose while native workers run. */
    cp_log_puts("bluetooth_handoff=client_exit");
    close(lock_fd);
    if (unlink(PH_LOCK_PATH))
        cp_log_printf(
            "bluetooth_handoff=failed reason=client_lock_cleanup operation=unlink errno=%d\n",
            errno);
    finish_process(rc);
}
