#include "buffered_setup.h"
#include "../../common/async_log.h"
#include "../../common/wireless_audio/buffered_audio.h"
#include <string.h>
bool cp_buffered_setup_profile_matches(const struct ap_setup_descriptor *d, bool main_buffered) {
    const struct {
        const char *name;
        const struct ap_setup_number *field;
        uint64_t expected;
        bool required, allow_boolean;
    } numbers[] = {
        {BAP_FIELD_INDEX, &d->format_index, BAP_AAC_INDEX, true, false},
        {WAC_FIELD_AUDIO_FORMAT, &d->format, WAC_FORMAT_REFERENCE_AAC_LC_48000, true, false},
        {BAP_FIELD_PACKET_FORMAT, &d->apap, true, true, true},
        {BAP_FIELD_SPF, &d->spf, WAC_AAC_FRAME_SAMPLES, true, false},
        {AP_SETUP_SAMPLES_PER_FRAME, &d->samples_per_frame, WAC_AAC_FRAME_SAMPLES, false, false},
        {AP_SETUP_SAMPLE_RATE, &d->sample_rate, WAC_MEDIA_RATE, false, false},
        {AP_STREAM_FIELD_DATA_PORT, &d->data_port, BAP_SETUP_UNUSED_PEER_PORT, false, false},
        {WAC_FIELD_CONTROL_PORT, &d->control_port, BAP_SETUP_UNUSED_PEER_PORT, false, false},
        {BAP_FIELD_IS_MEDIA, &d->is_media, true, false, true},
        {BAP_FIELD_COMPRESSION, &d->compression, BAP_COMPRESSION_AAC, false, false},
    };
    bool role_ok = d->role == AP_SETUP_ROLE_MEDIA;
    bool key_ok = d->buffered_key_size == WAI_KEY_BYTES;
    bool default_mode = d->audio_mode_valid &&
                        d->audio_mode_size == strlen(WAC_AUDIO_ROLE_DEFAULT) &&
                        memcmp(d->audio_mode, WAC_AUDIO_ROLE_DEFAULT, d->audio_mode_size) == 0;
    /* audioMode is metadata, not a codec selector (as in DiPlay). */
    bool mode_ok = !d->audio_mode_present || d->audio_mode_valid;
    bool matches = main_buffered && role_ok && key_ok && mode_ok;
    const char *results[sizeof(numbers) / sizeof(numbers[0])];
    for (size_t i = 0; i < sizeof(numbers) / sizeof(numbers[0]); ++i) {
        const struct ap_setup_number *field = numbers[i].field;
        results[i] = NULL;
        if (!field->present) {
            if (numbers[i].required) {
                results[i] = "missing";
            }
        } else if (!(numbers[i].allow_boolean ? field->valid : field->integer)) {
            results[i] = "invalid_type";
        } else if (field == &d->apap ? field->value > true : field->value != numbers[i].expected) {
            results[i] = "unexpected_value";
        }
        matches = matches && !results[i];
    }
    if (matches) {
        return true;
    }

    const char *role = ap_setup_role_name(d->role);
    if (!role) {
        role = d->role == AP_SETUP_ROLE_ABSENT    ? "missing"
               : d->role == AP_SETUP_ROLE_INVALID ? "invalid_type"
                                                  : "other";
    }
    cp_log_printf("buffered_setup rejected=profile mainBuffered=%u %s=%s role_ok=%u "
                  "%s=%s %s_bytes=%lu %s=%s mode_ok=%u\n",
                  (unsigned)main_buffered, WAC_FIELD_AUDIO_TYPE, role, (unsigned)role_ok,
                  BAP_FIELD_KEY,
                  !d->buffered_key_present ? "missing"
                  : !d->buffered_key       ? "invalid_type"
                  : key_ok                 ? "ok"
                                           : "unexpected_length",
                  BAP_FIELD_KEY, (unsigned long)d->buffered_key_size, BAP_FIELD_MODE,
                  !d->audio_mode_present ? "absent"
                  : !d->audio_mode_valid ? "invalid_type"
                  : default_mode         ? WAC_AUDIO_ROLE_DEFAULT
                                         : "other",
                  (unsigned)mode_ok);
    for (size_t i = 0; i < sizeof(numbers) / sizeof(numbers[0]); ++i) {
        const struct ap_setup_number *field = numbers[i].field;
        cp_log_printf("buffered_setup_field %s result=%s type=%s value=%llu expected=%llu\n",
                      numbers[i].name, results[i] ? results[i] : "ok",
                      !field->present  ? "absent"
                      : field->integer ? "integer"
                      : field->valid   ? "boolean"
                                       : "invalid",
                      (unsigned long long)field->value, (unsigned long long)numbers[i].expected);
    }
    return false;
}
