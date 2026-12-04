#define _POSIX_C_SOURCE 200809L
#include "mfi_sap_session_helper.h"
#include "../common/mfi/mfi_sap_session_backend.h"
#include "../common/mfi/mfi_sap_session_protocol.h"
#include "../common/async_log.h"
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
static volatile sig_atomic_t stopped;
static void stop(int signal_number) {
    (void)signal_number;
    stopped = 1;
}
static int transfer(unsigned char *p, size_t n, int writing) {
    while (n && !stopped) {
        ssize_t done = writing ? write(MSS_CHANNEL_FD, p, n) : read(MSS_CHANNEL_FD, p, n);
        if (done < 0 && errno == EINTR)
            continue;
        if (done <= 0)
            return 0;
        p += done;
        n -= (size_t)done;
    }
    return n == 0;
}
static int respond(const struct mss_header *request, enum mss_status status, unsigned char *p,
                   unsigned n) {
    struct mss_header reply = *request;
    unsigned char bytes[MSS_HEADER_BYTES];
    reply.status = status;
    reply.length = n;
    return mss_encode_header(bytes, &reply) && transfer(bytes, sizeof(bytes), 1) &&
           (!n || transfer(p, n, 1));
}
static int serve(void) {
    struct mss_backend backend = {0};
    uint64_t epoch = 0;
    uint32_t last = 0;
    unsigned char header[MSS_HEADER_BYTES], input[MSS_REQUEST_MAX], key[MSS_KEY_BYTES];
    int authenticated = 0, result = 1;
    while (!stopped && transfer(header, sizeof(header), 0)) {
        struct mss_header request;
        if (!mss_decode_header(&request, header) || request.status != MSS_OK ||
            request.length > sizeof(input) || request.request != last + 1 ||
            (epoch && request.epoch != epoch)) {
            cp_log_puts("mfi_sap_session=invalid_request_header");
            goto done;
        }
        epoch = request.epoch;
        last = request.request;
        if (!transfer(input, request.length, 0))
            goto done;
        if (request.operation == MSS_CLOSE) {
            if (request.length) {
                respond(&request, MSS_INVALID, NULL, 0);
                goto done;
            }
            result = respond(&request, MSS_OK, NULL, 0) ? 0 : 1;
            goto done;
        }
        if (request.operation == MSS_EXCHANGE) {
            unsigned char *output = NULL, complete = 0;
            size_t n = 0;
            int okay;
            if (authenticated || request.length != MFI_SAP_REQUEST_SIZE ||
                input[0] != MFI_SAP_REQUEST_PREFIX) {
                respond(&request, authenticated ? MSS_STATE : MSS_INVALID, NULL, 0);
                goto done;
            }
            alarm(MFI_HELPER_TIMEOUT_SECONDS);
            int opened = mss_backend_open(&backend);
            int native_status = opened ? backend.exchange(backend.sap, input, request.length,
                                                          &output, &n, &complete)
                                       : backend.status;
            okay = opened && !native_status && complete && output && n >= MFI_SAP_RESPONSE_MIN &&
                   n <= MFI_SAP_RESPONSE_MAX;
            alarm(0);
            if (!okay) {
                cp_log_printf("mfi_sap_session=exchange_failed stage=%s status=%d\n",
                              opened ? "exchange" : (backend.stage ? backend.stage : "open"),
                              native_status);
                respond(&request, MSS_BACKEND, NULL, 0);
                if (output) {
                    /* Never trust a failed native output length for wiping. */
                    if (n <= MFI_SAP_RESPONSE_MAX)
                        mss_wipe(output, n);
                    free(output);
                }
                goto done;
            }
            okay = respond(&request, MSS_OK, output, (unsigned)n);
            mss_wipe(output, n);
            free(output);
            if (!okay)
                goto done;
            authenticated = 1;
        } else if (request.operation == MSS_DECRYPT) {
            if (!authenticated || request.length != MSS_KEY_BYTES) {
                respond(&request, authenticated ? MSS_INVALID : MSS_STATE, NULL, 0);
                goto done;
            }
            alarm(MFI_HELPER_TIMEOUT_SECONDS);
            int error = backend.decrypt(backend.sap, input, request.length, key);
            alarm(0);
            if (error) {
                cp_log_printf("mfi_sap_session=decrypt_failed status=%d\n", error);
                respond(&request, MSS_BACKEND, NULL, 0);
                goto done;
            }
            if (!respond(&request, MSS_OK, key, sizeof(key)))
                goto done;
        }
        mss_wipe(input, sizeof(input));
        mss_wipe(key, sizeof(key));
    }
    /* EOF or TERM owns teardown even when no CLOSE frame arrived. */
    result = 0;
done:
    mss_backend_close(&backend);
    mss_wipe(input, sizeof(input));
    mss_wipe(key, sizeof(key));
    mss_wipe(header, sizeof(header));
    return result;
}
int mss_session_helper_entry(int argc, char **argv) {
    long maximum = sysconf(_SC_OPEN_MAX);
    if (maximum < 0)
        return 1;
    for (long fd = MSS_CHANNEL_FD + 1; fd < maximum; ++fd)
        close((int)fd);
    if (cp_log_start(STDERR_FILENO, "mfi_sap_session") < 0)
        return 1;
    int result = 1;
    struct sigaction action;
    memset(&action, 0, sizeof(action));
    action.sa_handler = stop;
    sigemptyset(&action.sa_mask);
    if (argc != 2 || strcmp(argv[1], MSS_WORKER_ARGUMENT) ||
        fcntl(MSS_CHANNEL_FD, F_SETFD, FD_CLOEXEC) < 0 || sigaction(SIGTERM, &action, NULL) ||
        sigaction(SIGINT, &action, NULL))
        goto done;
    action.sa_handler = SIG_IGN;
    if (sigaction(SIGPIPE, &action, NULL))
        goto done;
    action.sa_handler = SIG_DFL;
    sigset_t owned;
    if (sigaction(SIGALRM, &action, NULL) || sigemptyset(&owned) || sigaddset(&owned, SIGTERM) ||
        sigaddset(&owned, SIGINT) || sigaddset(&owned, SIGALRM) ||
        sigprocmask(SIG_UNBLOCK, &owned, NULL))
        goto done;
    result = serve();
done:
    cp_log_stop();
    return result;
}
#ifndef MSS_SESSION_EMBEDDED
int main(int argc, char **argv) {
    return mss_session_helper_entry(argc, argv);
}
#endif
