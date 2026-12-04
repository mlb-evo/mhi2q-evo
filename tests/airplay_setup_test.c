#include "../src/carplay_manager/airplay/setup.h"
#include <assert.h>
#include <string.h>
#include "fixtures/airplay-setup.inc"
static const uint64_t allowed_types[] = {100, 110};
static const enum ap_setup_role allowed_roles[] = {AP_SETUP_ROLE_ABSENT, AP_SETUP_ROLE_MEDIA};
static const struct ap_setup_policy policy = {allowed_types, 2, allowed_roles, 2};
static unsigned array(const struct bp_view *v) {
    unsigned out;
    assert(bp_dict(v, v->root, "streams", &out));
    return out;
}
int main(void) {
    struct bp_view v;
    struct ap_setup_descriptor d[9];
    unsigned count = 99;
    assert(bp_open(&v, streams_vector, sizeof(streams_vector)));
    assert(!ap_setup_parse_streams(&v, array(&v), &policy, d, 7, &count) && count == 99);
    assert(ap_setup_parse_streams(&v, array(&v), &policy, d, 8, &count) && count == 8);
    assert(d[0].dictionary_valid && d[0].type_allowed && d[0].role_allowed);
    assert(d[0].type.value == 100 && d[0].format.value == 32768);
    assert(d[0].role == AP_SETUP_ROLE_MEDIA && d[0].id.present && d[0].id.integer &&
           !d[0].id.value);
    assert(d[0].data_port.valid && !d[0].data_port.value && d[0].control_port.present);
    assert(d[0].sample_rate.value == 48000 && !d[0].samples_per_frame.present);
    assert(d[1].id.integer && d[1].id.value == UINT64_MAX && d[1].uuid_valid &&
           d[1].uuid_size == 36);
    assert(!memcmp(d[1].uuid, "01234567-89ab-cdef-0123-456789abcdef", 36));
    assert(d[2].type.value == 101 && !d[2].type_allowed && !d[2].id.present);
    assert(d[2].role == AP_SETUP_ROLE_DEFAULT && !d[2].role_allowed);
    assert(d[3].id.present && d[3].id.valid && !d[3].id.integer && d[3].id.value == 1);
    assert(d[4].id.present && !d[4].id.valid && !d[4].id.integer);
    assert(d[5].dictionary_valid && !d[5].type.present);
    assert(d[6].type.value == 103 && !d[6].type_allowed && d[6].role == AP_SETUP_ROLE_UNKNOWN);
    assert(!d[7].dictionary_valid && !d[7].type.valid);
    assert(bp_open(&v, roles_vector, sizeof(roles_vector)));
    assert(ap_setup_parse_streams(&v, array(&v), &policy, d, 9, &count) && count == 9);
    static const enum ap_setup_role selectors[] = {
        AP_SETUP_ROLE_COMPATIBILITY, AP_SETUP_ROLE_DEFAULT,   AP_SETUP_ROLE_ALERT,
        AP_SETUP_ROLE_MEDIA,         AP_SETUP_ROLE_TELEPHONY, AP_SETUP_ROLE_SPEECH_RECOGNITION,
        AP_SETUP_ROLE_SPEECH,        AP_SETUP_ROLE_UNKNOWN,   AP_SETUP_ROLE_INVALID};
    static const int pcm_roles[] = {
        -1, -1, WAI_PCM_ANNOUNCEMENT, WAI_PCM_MEDIA, WAI_PCM_TELEPHONY, WAI_PCM_SPEECH, -1, -1, -1};
    for (unsigned i = 0; i < count; ++i) {
        unsigned pcm = 99;
        assert(d[i].role == selectors[i]);
        int mapped = ap_setup_pcm_role(d[i].role, &pcm);
        assert(mapped == (pcm_roles[i] >= 0));
        if (mapped) {
            assert(pcm == (unsigned)pcm_roles[i]);
        }
        if (i < 7) {
            assert(ap_setup_role_name(d[i].role));
        } else {
            assert(!ap_setup_role_name(d[i].role));
        }
    }
    assert(bp_open(&v, data_vector, sizeof(data_vector)));
    assert(ap_setup_parse_streams(&v, array(&v), &policy, d, 9, &count) && count == 1);
    assert(d[0].type.value == 130 && !d[0].type_allowed);
    assert(d[0].seed.valid && d[0].seed.value == 9 && d[0].id.value == 7);
    assert(d[0].client_uuid_valid && d[0].client_uuid_size == 36 && !d[0].uuid_present);
    assert(!memcmp(d[0].client_uuid, "E9459FD0-BCAD-4C45-820F-1E72447EF2F2", 36));
    assert(!ap_setup_parse_streams(&v, v.root, &policy, d, 9, &count));
    assert(bp_open(&v, empty_vector, sizeof(empty_vector)));
    assert(!ap_setup_parse_streams(&v, array(&v), &policy, d, 9, &count));
    return 0;
}
