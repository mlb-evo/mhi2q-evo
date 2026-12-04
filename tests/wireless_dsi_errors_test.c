#define _POSIX_C_SOURCE 200809L
#include "../src/carplay_manager/dsicarplay/dsicarplay_internal.h"
#include "../src/common/async_log.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
int main(void) {
    struct dm_request q = {0};
    struct dsicarplay_provider *d;
    char path[] = "/tmp/dsi-errors.XXXXXX", log[8192];
    int fd = mkstemp(path);
    assert(fd >= 0);
    unlink(path);
    assert(!cp_log_start(fd, "TEST"));
    q.resources = 1;
    q.resource[0] = (struct dm_resource_request){2, 1, 0, 0, 0, 0};
    assert(dsicarplay_admit(NULL, &q) == WD_ERR_PROVIDER_UNAVAILABLE);
    d = dsicarplay_start_extended(NULL, 1, NULL);
    assert(d);
    struct dm_configuration config = {0};
    config.resolution = DM_RESOLUTION_1024;
    config.width = DM_PRESET_1024_WIDTH;
    config.height = DM_PRESET_1024_HEIGHT;
    config.input_features = DM_INPUT_KNOB | DM_INPUT_TOUCHPAD;
    config.night = config.right_hand_drive = 1;
    config.physical_width = 189;
    config.physical_height = 89;
    config.touch_width = 100;
    config.touch_height = 50;
    strcpy(config.name, "HMI Display");
    config.bluetooth_count = 1;
    strcpy(config.bluetooth[0], "02:00:00:00:00:01");
    config.initial = q;
    config.initial.apps = 1;
    config.initial.app[0] = (struct dm_app_request){DM_PHONE, 1, DM_SPEECH_NONE};
    assert(dsicarplay_configuration_for(d, 0, dsicarplay_attempt_generation(d), &config) == WD_OK);
    struct dm_configuration attempt_copy;
    uint64_t attempt_revision;
    enum wd_error attempt_error;
    dsicarplay_attempt_begin(d, 11);
    assert(!dsicarplay_configuration_get(d, &attempt_copy, &attempt_revision));
    assert(dsicarplay_configuration_for(d, 17, 10, &config) == WD_ERR_STALE_GENERATION);
    assert(dsicarplay_configuration_for(d, 17, 11, &config) == WD_OK);
    assert(dsicarplay_configuration_get(d, &attempt_copy, &attempt_revision));
    dsicarplay_start_failed(d, 17, 10, WD_ERR_CONFIGURATION);
    assert(!dsicarplay_start_failure(d, 11, &attempt_error));
    dsicarplay_start_failed(d, 17, 11, WD_ERR_CONFIGURATION);
    assert(dsicarplay_start_failure(d, 11, &attempt_error) &&
           attempt_error == WD_ERR_CONFIGURATION);
    assert(!dsicarplay_configuration_get(d, &attempt_copy, &attempt_revision));
    dsicarplay_attempt_end(d);
    assert(dsicarplay_configuration_for(d, 17, 11, &config) == WD_ERR_STALE_GENERATION);
    d->clients[0].id = 17;
    dsicarplay_complete_request(d, 17, DM_COMMAND_COUNT, WD_ERR_CONFIGURATION, 0, 0);
    assert(d->clients[0].error[DM_COMMAND_COUNT]);
    dsicarplay_attempt_begin(d, 12);
    assert(!d->clients[0].error[DM_COMMAND_COUNT]);
    dsicarplay_start_failed(d, 17, 11, WD_ERR_START_TIMEOUT);
    assert(!dsicarplay_start_failure(d, 12, &attempt_error));
    assert(dsicarplay_configuration_for(d, 17, 12, &config) == WD_OK);
    assert(dsicarplay_admit(d, NULL) == WD_ERR_INVALID_ARGUMENTS);
    assert(dsicarplay_admit(d, &q) == WD_ERR_SESSION_NOT_READY);
    dsicarplay_session(d, 1);
    for (unsigned i = 0; i < DM_QUEUE_CAPACITY; i++)
        assert(dsicarplay_admit(d, &q) == WD_OK);
    assert(dsicarplay_admit(d, &q) == WD_ERR_QUEUE_FULL);
    dsicarplay_session(d, 0);
    dsicarplay_session(d, 1);
    d->clients[0].id = 17;
    dsicarplay_complete(d, 17, WD_ERR_PHONE_RESPONSE, 12, 503);
    dsicarplay_complete(d, 17, WD_ERR_RESPONSE_TIMEOUT, 13, 0);
    assert(d->clients[0].error[DM_COMMAND_MODES] ==
           ((1u << WD_ERR_PHONE_RESPONSE) | (1u << WD_ERR_RESPONSE_TIMEOUT)));
    assert(d->clients[0].failures[DM_COMMAND_MODES][WD_ERR_PHONE_RESPONSE].cseq == 12);
    assert(d->clients[0].failures[DM_COMMAND_MODES][WD_ERR_PHONE_RESPONSE].detail == 503);
    assert(d->clients[0].failures[DM_COMMAND_MODES][WD_ERR_RESPONSE_TIMEOUT].cseq == 13);
    q.client = 17;
    assert(dsicarplay_admit(d, &q) == WD_OK);
    dsicarplay_session(d, 0);
    assert(d->clients[0].error[DM_COMMAND_MODES] & (1u << WD_ERR_SESSION_CLOSED));
    dsicarplay_session(d, 1);
    d->native_failed = 1;
    assert(dsicarplay_admit(d, &q) == WD_ERR_NATIVE_FAILED);
    d->stopping = 1;
    assert(dsicarplay_admit(d, &q) == WD_ERR_STOPPING);
    dsicarplay_close(d);
    d = dsicarplay_start_extended(NULL, 0, NULL);
    assert(d);
    assert(dsicarplay_admit(d, &q) == WD_ERR_OBSERVE);
    dsicarplay_close(d);
    cp_log_stop();
    assert(lseek(fd, 0, SEEK_SET) == 0);
    ssize_t n = read(fd, log, sizeof(log) - 1);
    assert(n > 0);
    log[n] = 0;
    assert(strstr(log, "client=17 cseq=12 reason=phone_rejected detail=503"));
    assert(strstr(log, "client=17 cseq=13 reason=response_timeout detail=0"));
    assert(strstr(log, "client=17 cseq=0 reason=session_closed detail=0"));
    assert(strstr(log, "resolution=2 width=1024 height=480 offsets=0,0 physical=189,89 "
                       "inputs=9 touch=100,50 night=1 rhd=1 bluetooth_count=1 resources=1 apps=1 "
                       "name=HMI Display"));
    assert(
        strstr(log, "configuration_input generation=1 knob=1 low_touch=0 high_touch=0 touchpad=1"));
    assert(strstr(log, "configuration_bluetooth generation=1 index=0 address=02:00:00:00:00:01"));
    assert(strstr(log, "initial_resource generation=1 index=0 id=2 transfer=1 priority=0 take=0 "
                       "borrow=0 unborrow=0"));
    assert(strstr(log, "initial_app generation=1 index=0 id=1 state=1 speech=0"));
    close(fd);
    return 0;
}
