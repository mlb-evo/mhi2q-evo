/* Shared type-103 SETUP profile check: literal wire field names and values,
 * independent of the transport adapters and of the protocol headers' macros. */
#include "../src/carplay_manager/session/buffered_setup.h"
#include "../src/common/async_log.h"
#include <assert.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static unsigned char key[32];
static const unsigned char mode_default[] = "default";
static const unsigned char mode_other[] = "low";

static struct ap_setup_number integer(uint64_t value) {
    return (struct ap_setup_number){value, 1, 1, 1};
}
static struct ap_setup_number boolean(uint64_t value) {
    return (struct ap_setup_number){value, 1, 1, 0};
}
/* The captured wireless profile, written as literals. */
static struct ap_setup_descriptor profile(void) {
    struct ap_setup_descriptor d;
    memset(&d, 0, sizeof(d));
    d.dictionary_valid = 1;
    d.type = integer(103);
    d.role = AP_SETUP_ROLE_MEDIA;
    d.format_index = integer(23);
    d.format = integer(0x800000);
    d.apap = boolean(1);
    d.spf = integer(1024);
    d.buffered_key = key;
    d.buffered_key_size = 32;
    d.buffered_key_present = 1;
    return d;
}

static char log_path[] = "/tmp/session-buffered-setup.XXXXXX";
static int log_fd = -1;
static void log_begin(void) {
    assert(ftruncate(log_fd, 0) == 0);
    assert(lseek(log_fd, 0, SEEK_SET) == 0);
    assert(cp_log_start(log_fd, "buffered-setup-test") == 0);
}
static char *log_end(void) {
    static char text[16384];
    cp_log_stop();
    int fd = open(log_path, O_RDONLY);
    assert(fd >= 0);
    ssize_t n = read(fd, text, sizeof(text) - 1);
    assert(n >= 0);
    text[n] = 0;
    close(fd);
    return text;
}
static void rejected(const struct ap_setup_descriptor *d, bool main_buffered,
                     const char *const *expected) {
    log_begin();
    assert(!cp_buffered_setup_profile_matches(d, main_buffered));
    char *text = log_end();
    for (; *expected; ++expected) {
        if (!strstr(text, *expected)) {
            fprintf(stderr, "missing log: %s\nlog:\n%s", *expected, text);
            abort();
        }
    }
}

int main(void) {
    log_fd = mkstemp(log_path);
    assert(log_fd >= 0);

    /* The full profile is accepted without diagnostics; optional fields may be
     * absent or carry their captured values; audioMode is optional string metadata. */
    struct ap_setup_descriptor d = profile();
    log_begin();
    assert(cp_buffered_setup_profile_matches(&d, true));
    d.samples_per_frame = integer(1024);
    d.sample_rate = integer(48000);
    d.data_port = integer(0);
    d.control_port = integer(0);
    d.is_media = boolean(1);
    d.compression = integer(4);
    d.audio_mode = mode_default;
    d.audio_mode_size = 7;
    d.audio_mode_present = d.audio_mode_valid = 1;
    assert(cp_buffered_setup_profile_matches(&d, true));
    assert(!strstr(log_end(), "buffered_setup"));

    /* Non-default modes must not reject an otherwise valid stream. These
     * synthetic labels do not identify the redacted mode from the car log. */
    const char *modes[] = {"low", "moviePlayback", "PRIVATE-BUFFERED-MODE\n", ""};
    log_begin();
    for (unsigned i = 0; i < sizeof(modes) / sizeof(modes[0]); ++i) {
        d = profile();
        d.audio_mode = (const unsigned char *)modes[i];
        d.audio_mode_size = strlen(modes[i]);
        d.audio_mode_present = d.audio_mode_valid = 1;
        d.apap = boolean(0); /* RTP, as in the rejected P5092 SETUP. */
        assert(cp_buffered_setup_profile_matches(&d, true));
    }
    assert(!strstr(log_end(), "buffered_setup"));
    d = profile();
    d.audio_mode_present = 1; /* A present value that was not a string. */
    rejected(&d, true, (const char *const[]){"audioMode=invalid_type mode_ok=0\n", NULL});

    /* Both negotiated packet formats survive the shared USB/WLAN profile check. */
    d = profile();
    d.apap = boolean(0);
    assert(cp_buffered_setup_profile_matches(&d, true));
    d.apap = integer(0);
    assert(cp_buffered_setup_profile_matches(&d, true));
    d.apap = integer(2);
    rejected(&d, true,
             (const char *const[]){"buffered_setup_field packetFormatAPAP "
                                   "result=unexpected_value type=integer value=2 expected=1\n",
                                   NULL});

    /* Session without mainBuffered: refused, every field still reported ok. */
    d = profile();
    rejected(&d, false,
             (const char *const[]){
                 "buffered_setup rejected=profile mainBuffered=0 audioType=media role_ok=1 "
                 "shk=ok shk_bytes=32 audioMode=absent mode_ok=1\n",
                 "buffered_setup_field audioFormatIndex result=ok type=integer value=23 "
                 "expected=23\n",
                 "buffered_setup_field audioFormat result=ok type=integer value=8388608 "
                 "expected=8388608\n",
                 "buffered_setup_field packetFormatAPAP result=ok type=boolean value=1 "
                 "expected=1\n",
                 "buffered_setup_field spf result=ok type=integer value=1024 expected=1024\n",
                 "buffered_setup_field samplesPerFrame result=ok type=absent value=0 "
                 "expected=1024\n",
                 "buffered_setup_field sampleRate result=ok type=absent value=0 expected=48000\n",
                 "buffered_setup_field dataPort result=ok type=absent value=0 expected=0\n",
                 "buffered_setup_field controlPort result=ok type=absent value=0 expected=0\n",
                 "buffered_setup_field isMedia result=ok type=absent value=0 expected=1\n",
                 "buffered_setup_field ct result=ok type=absent value=0 expected=4\n", NULL});

    /* Required fields: absent is missing. */
    d = profile();
    memset(&d.format_index, 0, sizeof(d.format_index));
    memset(&d.apap, 0, sizeof(d.apap));
    rejected(&d, true,
             (const char *const[]){
                 "buffered_setup rejected=profile mainBuffered=1 ",
                 "buffered_setup_field audioFormatIndex result=missing type=absent value=0 "
                 "expected=23\n",
                 "buffered_setup_field packetFormatAPAP result=missing type=absent value=0 "
                 "expected=1\n",
                 "buffered_setup_field spf result=ok ", NULL});

    /* Integer fields refuse a boolean; APAP and isMedia accept one. */
    d = profile();
    d.spf = boolean(1);
    d.is_media = boolean(0);
    rejected(&d, true,
             (const char *const[]){
                 "buffered_setup_field spf result=invalid_type type=boolean value=1 "
                 "expected=1024\n",
                 "buffered_setup_field isMedia result=unexpected_value type=boolean value=0 "
                 "expected=1\n",
                 NULL});

    /* A non-integer value of any kind is invalid. */
    d = profile();
    d.sample_rate = (struct ap_setup_number){0, 1, 0, 0};
    rejected(&d, true,
             (const char *const[]){"buffered_setup_field sampleRate result=invalid_type "
                                   "type=invalid value=0 expected=48000\n",
                                   NULL});

    /* Unexpected numeric values, including nonzero peer ports and other codecs. */
    d = profile();
    d.format = integer(0x400000);
    d.data_port = integer(7000);
    d.compression = integer(2);
    rejected(&d, true,
             (const char *const[]){
                 "buffered_setup_field audioFormat result=unexpected_value type=integer "
                 "value=4194304 expected=8388608\n",
                 "buffered_setup_field dataPort result=unexpected_value type=integer value=7000 "
                 "expected=0\n",
                 "buffered_setup_field ct result=unexpected_value type=integer value=2 "
                 "expected=4\n",
                 NULL});

    /* Role, key and mode are reported in the summary line. */
    d = profile();
    d.role = AP_SETUP_ROLE_ABSENT;
    d.buffered_key_present = 0;
    d.buffered_key = NULL;
    d.buffered_key_size = 0;
    d.audio_mode = mode_other;
    d.audio_mode_size = 3;
    d.audio_mode_present = d.audio_mode_valid = 1;
    rejected(&d, true,
             (const char *const[]){"buffered_setup rejected=profile mainBuffered=1 "
                                   "audioType=missing role_ok=0 shk=missing shk_bytes=0 "
                                   "audioMode=other mode_ok=1\n",
                                   NULL});
    d = profile();
    d.role = AP_SETUP_ROLE_TELEPHONY;
    d.buffered_key_size = 16;
    d.audio_mode_present = 1;
    rejected(&d, true,
             (const char *const[]){"audioType=telephony role_ok=0 shk=unexpected_length "
                                   "shk_bytes=16 audioMode=invalid_type mode_ok=0\n",
                                   NULL});
    d = profile();
    d.role = AP_SETUP_ROLE_INVALID;
    d.buffered_key_present = 1;
    d.buffered_key = NULL;
    rejected(&d, true,
             (const char *const[]){"audioType=invalid_type role_ok=0 shk=invalid_type", NULL});

    close(log_fd);
    unlink(log_path);
    puts("Shared buffered SETUP profile: literal accept, missing/type/value and summary "
         "diagnostics PASS");
    return 0;
}
