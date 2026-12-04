/* Host startup profile, real command framing, and copied native command model. */
#include "../src/carplay_manager/wlan/receiver.c"
#include <assert.h>
#include "wlan_platform_fixture.h"
#include "../src/carplay_manager/dsicarplay/dsicarplay_internal.h"
#include "../src/carplay_manager/input/knob_protocol.h"
static void save(const char *directory, const char *name, const void *bytes, size_t n) {
    char path[1024];
    assert(snprintf(path, sizeof(path), "%s/%s", directory, name) > 0);
    FILE *f = fopen(path, "wb");
    assert(f && fwrite(bytes, 1, n, f) == n && !fclose(f));
}
int main(int argc, char **argv) {
    assert(argc == 2 && !cp_log_start(STDOUT_FILENO, "TEST"));
    struct receiver *r = calloc(1, sizeof(*r));
    struct dm_configuration c = {0}, copy;
    struct dm_request q = {0}, taken;
    uint64_t generation;
    size_t n;
    const char *mac = "02:00:00:00:00:01";
    assert(r);
    strcpy(r->device_id, mac);
    strcpy(r->info_bluetooth_id, mac);
    receiver_fixture_platform_set(r, dsicarplay_start_extended(NULL, 1, NULL));
    assert(receiver_fixture_dsi(r) && carplay_info_identity(&r->writer, mac, &r->info_n));
    memcpy(r->info, r->writer.bytes, r->info_n);
    receiver_fixture_host(r, 1);
    r->token = "0123456789abcdef0123456789abcdef";
    struct bp_view bootstrap;
    unsigned object;
    assert(bp_open(&bootstrap, r->info, r->info_n));
    assert(!bp_dict(&bootstrap, bootstrap.root, WI_FIELD_DISPLAYS, &object));
    assert(!carplay_info_build(&r->writer, CARPLAY_INFO_WIRELESS, mac, mac, 0, NULL, &n));
    assert(!wlan_hmi_info(r));
    assert(startup_service_tick(r) && !handshake_permitted(r));
    c.resolution = 2;
    c.width = 1024;
    c.height = 480;
    c.input_features = 1;
    c.night = c.right_hand_drive = 1;
    c.physical_width = 189;
    c.physical_height = 89;
    strcpy(c.name, "HMI Display");
    c.initial.resources = 1;
    c.initial.resource[0] = (struct dm_resource_request){2, 1, 1, 2, 3, 0};
    c.initial.apps = 1;
    c.initial.app[0] = (struct dm_app_request){1, 1, 0};
    assert(dsicarplay_configuration_for(receiver_fixture_dsi(r), 0,
                                        dsicarplay_attempt_generation(receiver_fixture_dsi(r)),
                                        &c) == WD_OK);
    memset(c.name, 'x', sizeof(c.name));
    assert(dsicarplay_configuration_for(receiver_fixture_dsi(r), 0,
                                        dsicarplay_attempt_generation(receiver_fixture_dsi(r)),
                                        &c) == WD_ERR_CONFIGURATION);
    assert(dsicarplay_configuration_get(receiver_fixture_dsi(r), &copy, &generation) &&
           generation == 1 && !strcmp(copy.name, "HMI Display"));
    struct dm_configuration zero_metadata = copy;
    zero_metadata.name[0] = 0;
    zero_metadata.physical_width = zero_metadata.physical_height = 0;
    assert(carplay_info_build(&r->writer, CARPLAY_INFO_WIRELESS, mac, mac, 0, &zero_metadata, &n));
    save(argv[1], "profile_zero_metadata", r->writer.bytes, n);
    strcpy(zero_metadata.name, "Экран 🚗");
    assert(carplay_info_build(&r->writer, CARPLAY_INFO_WIRELESS, mac, mac, 0, &zero_metadata, &n));
    save(argv[1], "profile_utf8", r->writer.bytes, n);
    /* Managed: a valid configuration permits the handshake at once. */
    assert(startup_service_tick(r) && handshake_permitted(r));
    assert(r->native.configured && r->native.start_deadline);
    startup_service_close(r);
    assert(!handshake_permitted(r) && !r->native.start_deadline);
    assert(wlan_hmi_info(r));
    save(argv[1], "profile", r->info, r->info_n);
    cp_profile_freeze(&r->core.profile);
    strcpy(copy.name, "Next session");
    assert(dsicarplay_configuration_for(receiver_fixture_dsi(r), 0,
                                        dsicarplay_attempt_generation(receiver_fixture_dsi(r)),
                                        &copy) == WD_OK &&
           wlan_hmi_info(r));
    assert(r->core.profile.generation == 1);
    cp_profile_thaw(&r->core.profile);
    assert(startup_service_tick(r) && handshake_permitted(r));
    startup_service_close(r);
    cp_profile_thaw(&r->core.profile);
    assert(wlan_hmi_info(r) && r->core.profile.generation == 2);
    copy.x_offset = 1;
    assert(dsicarplay_configuration_for(receiver_fixture_dsi(r), 0,
                                        dsicarplay_attempt_generation(receiver_fixture_dsi(r)),
                                        &copy) == WD_OK &&
           !wlan_hmi_info(r));
    q.kind = DM_COMMAND_UI;
    for (int i = 0; i <= 5; i++) {
        char name[32];
        q.argument = i;
        assert(dm_encode(&r->writer, &q, &n));
        snprintf(name, sizeof(name), "ui%d", i);
        save(argv[1], name, r->writer.bytes, n);
    }
    q.argument = 6;
    assert(!dm_validate(&q));
    q.kind = DM_COMMAND_BUTTON;
    q.argument = 1;
    unsigned char report[4];
    assert(dm_input_report(&q, 0, 0, 0, report) && !memcmp(report, "\1\0\0\0", 4));
    q.argument = 3;
    assert(dm_input_report(&q, 1, 0, 0, report) && !memcmp(report, "\5\0\0\0", 4));
    q.button_state = 1;
    assert(dm_input_report(&q, 5, 0, 0, report) && !memcmp(report, "\1\0\0\0", 4));
    q.argument = 2;
    q.button_state = 0;
    assert(dm_input_report(&q, 0, 0, 0, report) && !memcmp(report, "\2\0\0\0", 4));
    assert(dm_encode_input(&r->writer, report, &n));
    save(argv[1], "hid", r->writer.bytes, n);
    q.kind = DM_COMMAND_ROTARY;
    q.argument = -127;
    assert(dm_input_report(&q, 1, 0, 0, report) && report[3] == 129);
    q.argument = 128;
    assert(!dm_validate(&q));
    cm_native_session_publish(&r->native, 1);
    q.argument = 1;
    assert(dsicarplay_admit(receiver_fixture_dsi(r), &q) == WD_ERR_INPUT_FOCUS);
    struct dm_state mode = {0};
    mode.screen = 1;
    dsicarplay_state(receiver_fixture_dsi(r), &mode);
    assert(dsicarplay_admit(receiver_fixture_dsi(r), &q) == WD_OK);
    q.argument = 10;
    assert(dsicarplay_take(receiver_fixture_dsi(r), &taken) && taken.argument == 1);
    r->core.lifetime.phase = CP_PHASE_AUTHENTICATED;
    r->core.record.accepted = r->event.encrypted = 1;
    r->event.fd = 1;
    unsigned char key[32] = {0};
    ap_record_init(&r->event.cipher, key, key);
    q.kind = DM_COMMAND_UI;
    q.argument = 3;
    assert((dsicarplay_admit(receiver_fixture_dsi(r), &q) == WD_OK) && wlan_hmi_tick(r, 10) &&
           r->core.hmi.kind == DM_COMMAND_UI &&
           r->core.events.transaction[CP_EVENT_COMMAND].pending == 1);
    struct ap_http_request reply = {0};
    strcpy(reply.method, "RTSP/1.0");
    reply.response = 1;
    strcpy(reply.path, "200");
    strcpy(reply.cseq, "1");
    assert(handle_peer_response(r, &r->event, &reply) &&
           r->core.events.transaction[CP_EVENT_COMMAND].pending == 1);
    wlan_hmi_written(r);
    r->event.tx_n = r->event.tx_at = 0;
    q.kind = DM_COMMAND_BUTTON;
    q.argument = 1;
    q.button_state = 0;
    assert((dsicarplay_admit(receiver_fixture_dsi(r), &q) == WD_OK) && wlan_hmi_tick(r, 20) &&
           r->core.hmi.buttons == 1 && r->core.events.transaction[CP_EVENT_COMMAND].write_end);
    wlan_hmi_written(r);
    assert(!r->core.events.transaction[CP_EVENT_COMMAND].pending);
    mode.screen = 2;
    dsicarplay_state(receiver_fixture_dsi(r), &mode);
    r->event.tx_n = r->event.tx_at = 0;
    assert(wlan_hmi_tick(r, 25) && !r->core.hmi.buttons &&
           r->core.events.transaction[CP_EVENT_COMMAND].write_end);
    wlan_hmi_written(r);
    mode.screen = 1;
    dsicarplay_state(receiver_fixture_dsi(r), &mode);
    receiver_fixture_dsi(r)->clients[0].id = 17;
    q.client = 17;
    r->event.tx_n = r->event.tx_at = 0;
    assert((dsicarplay_admit(receiver_fixture_dsi(r), &q) == WD_OK) && wlan_hmi_tick(r, 26) &&
           r->core.hmi.buttons);
    wlan_hmi_written(r);
    receiver_fixture_dsi(r)->clients[0].id = 0;
    r->event.tx_n = r->event.tx_at = 0;
    assert(wlan_hmi_tick(r, 27) && !r->core.hmi.buttons);
    wlan_hmi_written(r);
    q.client = 0;
    mode.screen = 2;
    dsicarplay_state(receiver_fixture_dsi(r), &mode);
    /* A release without its press holds no slot and is not queued. */
    struct dm_request unpaired = q;
    unpaired.argument = DM_BUTTON_BACK;
    unpaired.button_state = DM_BUTTON_RELEASED;
    unsigned queued = receiver_fixture_dsi(r)->count;
    assert((dsicarplay_admit(receiver_fixture_dsi(r), &unpaired) == WD_OK) &&
           receiver_fixture_dsi(r)->count == queued);
    /* Every button release has a reserved slot; an unpaired Siri STOP on a
     * full queue is still undeliverable and ends the session. */
    struct dm_request ui = {0}, stop = {0};
    ui.kind = DM_COMMAND_UI;
    ui.argument = DM_UI_HOME;
    for (unsigned i = 0;
         i < DM_QUEUE_CAPACITY && (dsicarplay_admit(receiver_fixture_dsi(r), &ui) == WD_OK); i++) {
    }
    stop.kind = DM_COMMAND_SIRI;
    stop.argument = DM_SIRI_STOP;
    assert(dsicarplay_admit(receiver_fixture_dsi(r), &stop) == WD_ERR_QUEUE_FULL &&
           dsicarplay_input_failed(receiver_fixture_dsi(r)));
    assert(!wlan_hmi_tick(r, 30));
    receiver_fixture_dsi(r)->clients[0].id = 17;
    dsicarplay_complete_request(receiver_fixture_dsi(r), 17, DM_COMMAND_UI, WD_ERR_PHONE_RESPONSE,
                                8, 503);
    assert(receiver_fixture_dsi(r)
               ->clients[0]
               .failures[DM_COMMAND_UI][WD_ERR_PHONE_RESPONSE]
               .request_type == 1006);
    dsicarplay_complete(receiver_fixture_dsi(r), 17, WD_ERR_PHONE_RESPONSE, 9, 500);
    assert(
        receiver_fixture_dsi(r)->clients[0].failures[DM_COMMAND_UI][WD_ERR_PHONE_RESPONSE].cseq ==
        8);
    assert(receiver_fixture_dsi(r)
               ->clients[0]
               .failures[DM_COMMAND_MODES][WD_ERR_PHONE_RESPONSE]
               .cseq == 9);
    wlan_hmi_close(r);
    assert(!dsicarplay_input_failed(receiver_fixture_dsi(r)) && !r->core.hmi.buttons);
    receiver_fixture_platform_stop(r);
    free(r);
    cp_log_stop();
    return 0;
}
