#ifndef CARPLAY_VIDEO_DECODER_LIFETIME_H
#define CARPLAY_VIDEO_DECODER_LIFETIME_H
/* Local decoder lifetime policy, not media protocol limits. Zero follows the
 * owned live stream until EOF/cancellation; explicit probes remain bounded. */
#define CP_DECODER_SERVICE_SECONDS 0u
#define CP_DECODER_MIN_PROBE_SECONDS 10u
#define CP_DECODER_MAX_PROBE_SECONDS 300u
#define CP_DECODER_DEFAULT_PROBE_SECONDS 20u
#define CP_DECODER_STARTUP_WATCHDOG_SECONDS 25u
#define CP_DECODER_STALL_WATCHDOG_SECONDS 15u
#define CP_DECODER_CLEANUP_WATCHDOG_SECONDS 10u
#define CP_DECODER_OUTPUT_TIMEOUT_SECONDS 6u
/* OMX may retain pictures after returning all inputs. A quiet source is not
 * evidence of a decoder stall; active input and owned inputs remain bounded. */
static inline int cp_decoder_output_stalled(double at, double output_at, double input_at,
                                            int session, unsigned decoded, int input_owned,
                                            int packet_pending) {
    return at - output_at > CP_DECODER_OUTPUT_TIMEOUT_SECONDS &&
           (!session || !decoded || input_owned || packet_pending ||
            at - input_at <= CP_DECODER_OUTPUT_TIMEOUT_SECONDS);
}
#endif
