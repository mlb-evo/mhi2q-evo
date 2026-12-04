/* Host-only initialization diagnostics and framework filename tests. */
#include <stdint.h>
static const void *test_native_pointer(uint32_t value);
#define BT_HANDOFF_NATIVE_POINTER(value) test_native_pointer(value)
#define main handoff_helper_main
#include "../src/bluetooth_handoff_helper/bluetooth_handoff_helper.c"
#undef main
#include <assert.h>
#include <sys/wait.h>

static int agent_start_result, agent_start_errno, agent_calls;
static int session_checks, session_limit = 100;
static int mock_session_alive(void) {
    return ++session_checks <= session_limit;
}
static unsigned char mock_agent[PH_AGENT_STORAGE_BYTES];
static struct ph_string mock_name = {4, 4, "test"}, mock_node = {3, 3, "mmx"};

static void mock_agent_ctor(void *agent, const void *name, const void *node, int flag) {
    assert(agent == mock_agent && name == &mock_name && node == &mock_node && flag == 0);
    assert(errno == 0);
    ++agent_calls;
    errno = EPROTO;
}

static int mock_agent_start(void *agent, void *receiver, int flag) {
    assert(agent == mock_agent && receiver == &startup_receiver && flag == 0);
    assert(errno == 0); /* Constructor errno must not leak into start diagnostics. */
    ++agent_calls;
    {
        int event = agent_start_result ? 0 : 1, detail = agent_start_result ? 0 : 2;
        void (*receive)(void *, const int *, const int *) =
            ((struct startup_receiver *)receiver)->vtable[2];
        receive(receiver, &event, &detail);
    }
    errno = agent_start_errno;
    return agent_start_result;
}

static void test_restore_state(void) {
    unsigned state, events, before;
    bt_state_events = 0;
    reply_bt_state(NULL, 1);
    before = bt_state_events;
    assert(!restored_bt_active(before, &state, &events)); /* Stale ACTIVE. */
    reply_bt_state(NULL, 0); /* UNKNOWN is not an acknowledgement of Nothing. */
    assert(!restored_bt_active(before, &state, &events));
    reply_bt_state(NULL, 3);
    assert(!restored_bt_active(before, &state, &events));
    reply_bt_state(NULL, 99);
    assert(!restored_bt_active(before, &state, &events));
    assert(!strcmp(bt_state_name(state), "UNRECOGNIZED"));
    reply_bt_state(NULL, 1);
    assert(restored_bt_active(before, &state, &events));
    assert(!strcmp(bt_state_name(state), "BT_ACTIVE"));
    reply_bt_state(NULL, 2); /* Later loss of readiness invalidates ACTIVE. */
    assert(!restored_bt_active(before, &state, &events));
    puts("Restore state: stale ACTIVE, UNKNOWN, inactive and unknown enum rejected; fresh ACTIVE "
         "accepted");
}

static void test_reply_lifecycle(void) {
    void (*connected)(void *, unsigned) = reply_vtable[6];
    void (*disconnected)(void *, unsigned) = reply_vtable[7];
    void *implementation = reply_vtable;
    assert(sizeof(reply_vtable) / sizeof(reply_vtable[0]) == 8);
    assert(connected == reply_client_connected);
    assert(disconnected == reply_client_disconnected);
    connected(&implementation, 31000);
    disconnected(&implementation, 31000);
    puts("Reply lifecycle: literal slots 6/7 dispatch to valid callbacks");
}

static void test_agent_diagnostics(void) {
    int pass;
    for (pass = 0; pass < 2; ++pass) {
        FILE *capture = tmpfile();
        char text[4096], expected[128];
        size_t length;
        int saved_output, result;
        assert(capture);
        cp_log_stop();
        assert(fflush(stdout) == 0);
        saved_output = dup(STDOUT_FILENO);
        assert(saved_output >= 0);
        assert(dup2(fileno(capture), STDOUT_FILENO) >= 0);
        assert(!cp_log_start(STDOUT_FILENO, "BH"));
        agent_calls = 0;
        startup_events = 0;
        stopping = 0;
        session_checks = 0;
        memset(mock_agent, 0, sizeof(mock_agent));
        /* Independent literal ARM snapshot layout from the pinned disassembly. */
        mock_agent[0x10] = 0x1a;
        mock_agent[0x11] = 0x79;
        mock_agent[0x284] = 100;
        mock_agent[0x110] = 1;
        mock_agent[0x111] = 1;
        mock_agent[0x112] = 0;
        mock_agent[0x2c0] = 1;
        agent_start_result = pass ? 7 : 0;
        agent_start_errno = pass ? EINTR : ENOENT;
        errno = EBADF;
        result = initialize_agent(mock_agent, &mock_name, &mock_node, mock_agent_ctor,
                                  mock_agent_start, mock_session_alive);
        assert(result == !!agent_start_result && agent_calls == 2 && errno == agent_start_errno);
        cp_log_stop();
        assert(dup2(saved_output, STDOUT_FILENO) >= 0);
        close(saved_output);
        assert(!cp_log_start(STDOUT_FILENO, "BH"));
        rewind(capture);
        length = fread(text, 1, sizeof(text) - 1, capture);
        text[length] = '\0';
        assert(!ferror(capture));
        fclose(capture);
        assert(strstr(text, "initializing stage=agent mono_ms="));
        assert(strstr(text, "initialized stage=agent elapsed_ms="));
        assert(strstr(text, "initializing stage=agent_start mono_ms="));
        assert(strstr(text, "initialized stage=agent_start elapsed_ms="));
        snprintf(expected, sizeof(expected), "agent_start_result result=%d errno_after=%d",
                 agent_start_result, agent_start_errno);
        assert(strstr(text, expected));
        assert((strstr(text, "reason=agent_not_ready") != NULL) == !pass);
        assert(strstr(text, "agent_id=31002 broker_id=100 transport_config=1 transport_setup=1 "
                            "start_latch=0 dynamic_id=1"));
        assert(strstr(text, "agent_snapshot phase=constructed"));
        assert(strstr(text, "agent_snapshot phase=start_returned"));
        assert(
            strstr(text, pass ? "event=0 detail=0 kind=started" : "event=1 detail=2 kind=failed"));
    }
    puts("Bluetooth Agent diagnostics: return value, errno isolation and phase records passed");
}

static pthread_t delayed_start_thread;
static void *delayed_start_event(void *unused) {
    struct timespec delay = {0, 20000000};
    int event = 0, detail = 0;
    mock_agent[0x10] = 0x18;
    mock_agent[0x11] = 0x79;
    (void)unused;
    nanosleep(&delay, NULL);
    startup_receive(&startup_receiver, &event, &detail);
    return NULL;
}
static int mock_async_start(void *agent, void *receiver, int flag) {
    unsigned char *bytes = agent;
    assert(receiver == &startup_receiver && flag == 0);
    bytes[0x110] = bytes[0x111] = bytes[0x2c0] = 1;
    assert(!pthread_create(&delayed_start_thread, NULL, delayed_start_event, NULL));
    return 0;
}
static void test_pending_start_observation(void) {
    startup_events = 0;
    stopping = 0;
    session_checks = 0;
    memset(mock_agent, 0, sizeof(mock_agent));
    errno = 0;
    /* Broker registration publishes a real ID before the delayed callback. */
    assert(initialize_agent(mock_agent, &mock_name, &mock_node, mock_agent_ctor, mock_async_start,
                            mock_session_alive));
    assert(!pthread_join(delayed_start_thread, NULL));
    assert(startup_events == 1 && startup_event == 0 && mock_agent[0x112] == 0);
    puts("Dynamic startup: delayed started accepted with real ID and unchanged latch");
}

static int mock_pending_start(void *agent, void *receiver, int flag) {
    unsigned char *bytes = agent;
    assert(receiver == &startup_receiver && flag == 0);
    bytes[0x110] = bytes[0x111] = bytes[0x2c0] = 1;
    return 0;
}
static void test_pending_start_timeout(void) {
    double begin, elapsed;
    startup_events = 0;
    stopping = 0;
    session_checks = 0;
    memset(mock_agent, 0, sizeof(mock_agent));
    errno = 0;
    begin = initialization_time_ms();
    assert(!initialize_agent(mock_agent, &mock_name, &mock_node, mock_agent_ctor,
                             mock_pending_start, mock_session_alive));
    elapsed = initialization_time_ms() - begin;
    assert(!startup_events && elapsed >= 2900 && elapsed < 5000);
    assert(errno == 0);
    puts("Dynamic startup observation: no-callback deadline bounded and errno preserved");
}

static int callback_case;
static int mock_callback_start(void *agent, void *receiver, int flag) {
    unsigned char *bytes = agent;
    int event = 0, detail = 9;
    (void)flag;
    ++agent_calls;
    bytes[0x110] = bytes[0x111] = bytes[0x2c0] = 1;
    bytes[0x10] = 0x18;
    bytes[0x11] = 0x79;
    if (callback_case == 1)
        bytes[0x10] = bytes[0x11] = 0;
    if (callback_case == 2) {
        bytes[0x10] = 0;
        bytes[0x11] = 0x80;
    }
    if (callback_case == 3)
        bytes[0x111] = 0;
    if (callback_case == 4 || callback_case == 5) {
        event = callback_case == 4 ? 1 : 7;
        startup_receive(receiver, &event, &detail);
        event = 0;
    }
    startup_receive(receiver, &event, &detail);
    startup_receive(receiver, &event, &detail);
    return 1;
}
static void test_readiness_guards(void) {
    for (callback_case = 0; callback_case < 8; ++callback_case) {
        int result;
        stopping = 0;
        session_checks = 0;
        agent_calls = 0;
        session_limit = callback_case == 6 ? 0 : callback_case == 7 ? 1 : 100;
        memset(mock_agent, 0, sizeof(mock_agent));
        result = initialize_agent(mock_agent, &mock_name, &mock_node, mock_agent_ctor,
                                  mock_callback_start, mock_session_alive);
        assert(result == (callback_case == 0));
        assert(agent_calls == (callback_case == 6 ? 1 : 2));
        assert(mock_agent[0x112] == 0);
    }
    session_limit = 100;
    stopping = 0;
    session_checks = 0;
    puts("Agent readiness: ID, transport, sticky failure, duplicate callback and session guards "
         "passed");
}

static const void *test_native_pointers[4];
static const void *test_native_pointer(uint32_t value) {
    assert(value < 4);
    return test_native_pointers[value];
}
static const void *mock_error;
static int mock_error_active;
static const void *mock_error_get(void) {
    return mock_error;
}
static int mock_is_error(int acknowledge) {
    assert(acknowledge == 0);
    return mock_error_active;
}
static void test_native_errors(void) {
    unsigned char error[0x120] = {0};
    const char *file = "/native/framework/Stream.cxx";
    const char *reason = "02:00:00:00:00:01 private native text";
    uint32_t file_pointer = 1, reason_pointer = 2, next_pointer = 3;
    uint32_t id = 19, line = 0xd2, process = 1234, thread = 7;
    FILE *capture = tmpfile();
    int saved_output;
    char text[8192];
    size_t length;
    assert(capture);
    /* ARM field locations are literal here, independent of header constants. */
    memcpy(error + 4, &id, sizeof(id));
    memcpy(error + 0x8, &file_pointer, sizeof(file_pointer));
    /* Captured fault reference 0xd2 was this scalar, never a pointer. */
    memcpy(error + 0xc, &line, sizeof(line));
    memcpy(error + 0x10, &reason_pointer, sizeof(reason_pointer));
    memcpy(error + 0x114, &process, sizeof(process));
    memcpy(error + 0x118, &thread, sizeof(thread));
    memcpy(error + 0x11c, &next_pointer, sizeof(next_pointer));
    test_native_pointers[1] = file;
    test_native_pointers[2] = reason;
    test_native_pointers[3] = error;
    cp_log_stop();
    assert(fflush(stdout) == 0);
    saved_output = dup(STDOUT_FILENO);
    assert(saved_output >= 0 && dup2(fileno(capture), STDOUT_FILENO) >= 0);
    assert(!cp_log_start(STDOUT_FILENO, "BH"));
    native_stage = "test";
    errno = EBUSY;
    native_error_action(NULL, "private callback context", error, 9);
    assert(errno == EBUSY);
    mock_error = error;
    mock_error_active = 1;
    native_error_get = mock_error_get;
    native_error_is_error = mock_is_error;
    native_error_checkpoint();
    assert(errno == EBUSY && mock_error_active == 1);
    test_native_pointers[2] = "JSONParser: Given file not found: /private/config/framework.json";
    native_error_checkpoint();
    mock_error_active = 0;
    native_error_checkpoint();
    native_error_get = NULL;
    native_error_is_error = NULL;
    cp_log_stop();
    assert(dup2(saved_output, STDOUT_FILENO) >= 0);
    close(saved_output);
    rewind(capture);
    length = fread(text, 1, sizeof(text) - 1, capture);
    text[length] = 0;
    assert(!ferror(capture));
    fclose(capture);
    assert(strstr(text, "id=19 source=Stream.cxx line=210 reason_class=unclassified"));
    assert(strstr(text, "retained=8 reported=9 truncated=1"));
    assert(!strstr(text, "index=8"));
    assert(!strstr(text, "private") && !strstr(text, "02:00:"));
    assert(strstr(text, "native_error_none stage=test"));
    assert(strstr(text, "kind=json_file_missing file=framework.json"));
    assert(!strstr(text, "/private/config/"));
    assert(!cp_log_start(STDOUT_FILENO, "BH"));
    assert(native_reason_is_stream_end(
        "end of binary i/o stream has been reached. no more i/o possible"));
    assert(!native_reason_is_stream_end(
        "end of binary i/o stream has been reached. no more i/o possible suffix"));
    assert(!native_reason_is_stream_end(NULL));
    puts("Native error diagnostics: bounded chain, privacy, errno and non-acknowledging read "
         "passed");
}

static void test_deadline_drain(void) {
    int capture[2], status, ready;
    pid_t child;
    char text[4096];
    ssize_t length;
    fd_set reads;
    struct timeval timeout = {3, 0};
    cp_log_stop();
    assert(!pipe(capture));
    child = fork();
    assert(child >= 0);
    if (!child) {
        sigset_t signals;
        pthread_t monitor;
        close(capture[0]);
        sigemptyset(&signals);
        sigaddset(&signals, SIGALRM);
        assert(!pthread_sigmask(SIG_BLOCK, &signals, NULL));
        assert(!cp_log_start(capture[1], "BH"));
        assert(!pthread_create(&monitor, NULL, deadline_monitor, NULL));
        alarm(1);
        for (;;)
            pause();
    }
    close(capture[1]);
    FD_ZERO(&reads);
    FD_SET(capture[0], &reads);
    ready = select(capture[0] + 1, &reads, NULL, NULL, &timeout);
    if (ready <= 0)
        kill(child, SIGKILL);
    assert(waitpid(child, &status, 0) == child);
    assert(ready == 1 && WIFEXITED(status) && WEXITSTATUS(status) == 124);
    length = read(capture[0], text, sizeof(text) - 1);
    assert(length > 0);
    text[length] = 0;
    close(capture[0]);
    assert(strstr(text, "bluetooth_handoff=deadline sigwait_result=0"));
    assert(strstr(text, "async-log shutdown"));
    assert(!cp_log_start(STDOUT_FILENO, "BH"));
    puts("Deadline diagnostics: bounded exit 124 and logger drain passed");
}

/* Model a native static destructor: executing it while COMM workers remain
 * live would free their cached probe. The isolated client must bypass it. */
static void forbidden_native_destructor(void) {
    _exit(91);
}
static void test_terminal_paths(void) {
    int scenario;
    cp_log_stop();
    for (scenario = 0; scenario < 4; ++scenario) {
        int capture[2], status;
        pid_t child;
        char text[8192];
        size_t length = 0;
        ssize_t count;
        assert(!pipe(capture));
        child = fork();
        assert(child >= 0);
        if (!child) {
            char *args[] = {"bluetooth_handoff_helper", "/tmp/wcp-bt-framework-123",
                            "02:00:00:00:00:01"};
            close(capture[0]);
            assert(dup2(capture[1], STDOUT_FILENO) >= 0);
            close(capture[1]);
            assert(!atexit(forbidden_native_destructor));
            if (scenario == 0) {
                handoff_helper_main(3, args);
            } else {
                assert(!cp_log_start(STDOUT_FILENO, "BH"));
                if (scenario == 1) {
                    session_limit = 1;
                    startup_events = 0;
                    stopping = 0;
                    session_checks = 0;
                    memset(mock_agent, 0, sizeof(mock_agent));
                    assert(!initialize_agent(mock_agent, &mock_name, &mock_node, mock_agent_ctor,
                                             mock_async_start, mock_session_alive));
                    /* Deliberately do not join the native-like worker. */
                    finish_process(1);
                } else if (scenario == 2) {
                    symbol("BT_HANDOFF_TEST_MISSING_SYMBOL");
                } else {
                    finish_process(0);
                }
            }
            exit(92); /* Both returning and normal exit are test failures. */
        }
        close(capture[1]);
        while ((count = read(capture[0], text + length, sizeof(text) - 1 - length)) > 0) {
            length += (size_t)count;
            assert(length < sizeof(text) - 1);
        }
        assert(count == 0);
        text[length] = 0;
        close(capture[0]);
        assert(waitpid(child, &status, 0) == child);
        assert(WIFEXITED(status) && WEXITSTATUS(status) == (scenario == 3 ? 0 : 1));
        assert(strstr(text, "native_cleanup=process"));
        assert(strstr(text, "async-log shutdown"));
        assert(!strstr(text, "bluetooth_handoff=dispatch"));
        if (scenario == 0)
            assert(strstr(text, "reason=config_filename"));
        if (scenario == 1) {
            assert(strstr(text, "kind=started"));
            assert(strstr(text, "reason=agent_not_ready"));
        }
        if (scenario == 2)
            assert(strstr(text, "reason=missing_symbol"));
    }
    assert(!cp_log_start(STDOUT_FILENO, "BH"));
    puts("Terminal paths: native destructors bypassed, failure logs drained, no mode dispatch");
}

int main(void) {
    assert(!cp_log_start(STDOUT_FILENO, "BH"));
    char config_path[96];
    test_restore_state();
    test_reply_lifecycle();
    test_agent_diagnostics();
    test_pending_start_observation();
    test_pending_start_timeout();
    test_readiness_guards();
    test_native_errors();
    test_deadline_drain();
    test_terminal_paths();
    snprintf(config_path, sizeof(config_path), BT_HANDOFF_FRAMEWORK_RUNTIME_FORMAT, "123");
    assert(!strcmp(config_path, "/tmp/wcp-bt-framework-123.json"));
    assert(bt_handoff_framework_path_valid(config_path));
    assert(bt_handoff_framework_path_valid("/tmp/handoff-framework.json"));
    assert(!bt_handoff_framework_path_valid(NULL));
    assert(!bt_handoff_framework_path_valid("handoff-framework.json"));
    assert(!bt_handoff_framework_path_valid("/tmp/handoff-framework.JSON"));
    assert(!bt_handoff_framework_path_valid("/tmp/handoff-framework.json.bcf"));
    cp_log_stop();
    puts("Bluetooth handoff initialization: passed");
    return 0;
}
