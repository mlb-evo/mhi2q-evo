#include "pcm_playout.h"
#include "../common/async_log.h"
#include "../../third_party/monocypher/monocypher.h"
#include <errno.h>
#include <string.h>
int pcm_playout_reset(struct pcm_playout *m) {
    if (!pcm_output_reset(&m->output)) {
        m->error = m->output.error;
        return 0;
    }
    pcm_playout_discard(m);
    return 1;
}
void pcm_playout_discard(struct pcm_playout *m) {
    crypto_wipe(m->slots, sizeof(m->slots));
    m->head = m->count = m->started = m->anchored = m->recovering = 0;
    m->origin = m->expected = 0;
    m->first = m->play_at = m->progress = 0;
}
int pcm_playout_enqueue(void *context, const unsigned char *bytes, size_t size,
                        const struct wac_packet *packet) {
    struct pcm_playout *m = context;
    struct pcm_slot *slot;
    unsigned frame_bytes = m->output.frame_bytes;
    if (!frame_bytes || !packet->samples || size > WAC_PCM_MAX_BYTES ||
        size != (size_t)packet->samples * frame_bytes ||
        (m->anchored && wai_difference(packet->timestamp, m->expected) < 0)) {
        m->error = EPROTO;
        return -1;
    }
    if (m->anchored && packet->timestamp != m->expected) {
        uint32_t gap = (uint32_t)wai_difference(packet->timestamp, m->expected);
        if (gap > m->rate) {
            m->error = EPROTO;
            return -1;
        }
        while (gap && m->count < WAI_PCM_SLOTS) {
            unsigned samples = WAC_PCM_MAX_BYTES / frame_bytes;
            if (samples > gap) {
                samples = gap;
            }
            slot = &m->slots[(m->head + m->count) % WAI_PCM_SLOTS];
            memset(slot, 0, sizeof(*slot));
            slot->packet = *packet;
            slot->packet.timestamp = m->expected;
            slot->packet.samples = samples;
            slot->packet.bytes = samples * frame_bytes;
            m->expected += samples;
            m->gap_samples += samples;
            ++m->count;
            gap -= samples;
        }
        if (gap || m->count == WAI_PCM_SLOTS) {
            return 0;
        }
    }
    if (m->count == WAI_PCM_SLOTS) {
        return 0;
    }
    slot = &m->slots[(m->head + m->count) % WAI_PCM_SLOTS];
    slot->packet = *packet;
    memcpy(slot->bytes, bytes, size);
    m->expected = packet->timestamp + packet->samples;
    m->anchored = 1;
    m->samples += packet->samples;
    if (!m->count && !m->started) {
        m->first = m->now;
    }
    ++m->count;
    return 1;
}
int pcm_playout_tick(struct pcm_playout *m, uint64_t now, uint64_t generation) {
    uint64_t queued_samples = 0;
    uint64_t start_samples =
        (uint64_t)m->rate * WAI_START_FRAMES * WAC_AAC_FRAME_SAMPLES / WAC_MEDIA_RATE;
    for (unsigned i = 0; i < m->count; ++i) {
        queued_samples += m->slots[(m->head + i) % WAI_PCM_SLOTS].packet.samples;
    }
    if (!m->started && m->count &&
        (queued_samples >= start_samples ||
         now - m->first >= start_samples * PCM_OUTPUT_MS_PER_SECOND / m->rate)) {
        m->origin = m->slots[m->head].packet.timestamp;
        m->play_at = now;
        m->started = 1;
        m->progress = now;
        cp_log_printf("audio_helper playout=start queued_frames=%u now_ms=%llu first_pcm_ms=%llu "
                      "accumulation_ms=%llu\n",
                      m->count, (unsigned long long)now, (unsigned long long)m->first,
                      (unsigned long long)(now - m->first));
    }
    /* Feed ahead only within the negotiated driver capacity. The driver
     * supplies backpressure; timestamp gaps remain outside this horizon. */
    for (unsigned attempt = 0; m->started && m->count && attempt < WAI_WRITE_ATTEMPTS_PER_TICK;
         ++attempt) {
        struct pcm_slot *slot = &m->slots[m->head];
        int64_t offset = wai_difference(slot->packet.timestamp, m->origin);
        uint64_t due;
        int rc;
        unsigned recoveries = m->output.underrun_recoveries;
        if (offset < 0) {
            m->error = EPROTO;
            return 0;
        }
        due = m->play_at + (uint64_t)offset * PCM_OUTPUT_MS_PER_SECOND / m->rate;
        if (due <= now + m->output.buffer_ms || m->output.pending) {
            rc = pcm_output_sink(&m->output, slot->bytes, slot->packet.bytes, &slot->packet);
            if (m->output.underrun_recoveries != recoveries) {
                m->recovering = 1;
                m->recovery_started_ms = now;
                m->origin = slot->packet.timestamp;
                m->play_at = now;
                cp_log_printf("audio_helper playout=reprime recoveries=%u pcm_queued=%u\n",
                              m->output.underrun_recoveries, m->count);
            }
            if (m->recovering && !m->output.underrun_streak) {
                m->recovery_duration_ms = now - m->recovery_started_ms;
                m->recovering = 0;
            }
            if (m->output.driver_bytes != m->last_bytes) {
                m->progress = now;
                m->last_bytes = m->output.driver_bytes;
            }
            if (rc < 0) {
                m->error = m->output.error;
                return 0;
            }
            if (rc > 0) {
                crypto_wipe(slot, sizeof(*slot));
                m->head = (m->head + 1) % WAI_PCM_SLOTS;
                --m->count;
                /* Empty application queue does not stop the running driver.
                 * Continue the same timeline as soon as another unit arrives. */
            } else if (now - m->progress >= WAI_DRIVER_STALL_MS) {
                cp_log_printf("audio_helper driver_stall generation=%llu age_ms=%llu "
                              "pcm_queued=%u\n",
                              (unsigned long long)generation,
                              (unsigned long long)(now - m->progress), m->count);
                pcm_output_snapshot(&m->output, "driver_stall");
                m->output.operation = "driver_stall";
                m->error = ETIMEDOUT;
                return 0;
            }
            if (rc == 0 && m->output.last_write_result <= 0 &&
                m->output.underrun_recoveries == recoveries) {
                break; /* One backpressure retry per tick; partial m->progress may continue. */
            }
        } else {
            break;
        }
    }
    return 1;
}
