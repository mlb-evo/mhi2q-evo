#ifndef CP_EXIT_MODEL_H
#define CP_EXIT_MODEL_H
#include <stddef.h>
#include <stdint.h>
/* Port of the P5092 libPathfinderApp ExitView connection model: identifier
 * decoding (A27BF0), validation (A2714C/A2765C/A26450), prepared lane rows
 * (136A468) and lane-marking events (1369A6C/1369F90/136A308/1369D9C).
 * Pure data: no map, phone, renderer or firmware state. Differentially tested
 * against native ARM emulation (tools/firmware/emulate_p5092_exit_identifier.py). */

/* Identifier text grammar, decoded by A27BF0 and A2437C/A244F4. */
#define CP_EXIT_ID_SECTION_SEPARATOR '+'
#define CP_EXIT_ID_TOKEN_SEPARATOR '-'
enum {
    CP_EXIT_ID_RADIX = 16,
    CP_EXIT_ID_RECORD_CHARS = 4, /* from, direction, to, flags */
    CP_EXIT_ID_LINKED_CHARS = 6, /* record plus second-maneuver direction, to */
    CP_EXIT_ID_FLAG_RECOMMENDED = 0x1,
    CP_EXIT_ID_FLAG_FORCED = 0x2, /* also implies recommended */
    CP_EXIT_ID_FLAG_LINK = 0x4,   /* set by the encoder on linked records; ignored when decoding */
    CP_EXIT_ID_FLAG_KIND = 0x8    /* record kind CP_EXIT_KIND_FLAGGED instead of ordinary */
};
/* Encoder formats (A258D0, A246A8, A245F0): uppercase hex, one digit per
 * field while values stay below CP_EXIT_ID_RADIX. */
#define CP_EXIT_ID_HEADER_FORMAT "%02X"
#define CP_EXIT_ID_FIELD_FORMAT "%X"
/* Native record kinds (+16). Only the two decoded values exist; the visual
 * meaning of the flagged kind is unconfirmed. */
enum { CP_EXIT_KIND_ORDINARY = 1, CP_EXIT_KIND_FLAGGED = 3 };
/* Native leg header byte (+4). Bits are named by their accessors; only
 * CP_EXIT_HEADER_KIND_EVENTS changes model output (A25584 in 1369A6C). */
enum {
    CP_EXIT_HEADER_DEFAULT = 0x80, /* descriptor constructor A25244 */
    CP_EXIT_HEADER_BIT1 = 0x02,    /* A254F8/A25518 */
    CP_EXIT_HEADER_BIT2 = 0x04,    /* A25524/A25544 */
    CP_EXIT_HEADER_KIND_EVENTS = 0x10,
    CP_EXIT_HEADER_BYTE_MASK = 0xFF
};
/* Native result codes stored at model +152. */
enum {
    CP_EXIT_MODEL_OK = 1,
    CP_EXIT_MODEL_BAD_TOKEN = 2,
    CP_EXIT_MODEL_ENTRANCE_GAP = 3, /* first lane not 0, or entrance lanes skip */
    CP_EXIT_MODEL_EXIT_GAP = 4,     /* a direction's exit lanes not 0.. contiguous */
    CP_EXIT_MODEL_CROSSING = 5,     /* direction increases along entrance lanes */
    CP_EXIT_MODEL_DUPLICATE = 6,
    CP_EXIT_MODEL_DIRECTIONS = 7, /* more than two directions in one leg */
    CP_EXIT_MODEL_EMPTY = 8,
    CP_EXIT_MODEL_LINK_MISMATCH = 10, /* linked records disagree on the route direction */
    /* Port-only refusals for input on which native code reads out of bounds,
     * or which exceeds the fixed capacities below. Never native results. */
    CP_EXIT_MODEL_UNSUPPORTED = 0x100,
    CP_EXIT_MODEL_CAPACITY = 0x101
};
enum {
    CP_EXIT_MODEL_LEG_CAPACITY = 2,
    CP_EXIT_MODEL_DIRECTION_CAPACITY = 2,
    CP_EXIT_MODEL_DIRECTION_LIMIT = 16, /* mask width in A2B210 */
    CP_EXIT_MODEL_RECORD_CAPACITY = 32,
    CP_EXIT_MODEL_EXTRA_CAPACITY = 16,
    /* 1369A6C <= 3 per adjacent pair, 1369F90 <= 2, 136A308 <= 1 per pair,
     * 1369D9C <= 1 per row. */
    CP_EXIT_MODEL_EVENT_CAPACITY = 5 * CP_EXIT_MODEL_RECORD_CAPACITY
};
/* Lane-marking events span native geometry stages [first_stage, last_stage];
 * stages 0/1 use entrance and 2..4 outgoing positions (renderer README).
 * Styles are named by the native condition that emits them; their drawing
 * meaning is not established here. */
enum {
    CP_EXIT_STAGE_ENTRANCE = 0,
    CP_EXIT_STAGE_ENTRANCE_END = 1, /* end at a merge */
    CP_EXIT_STAGE_OUTGOING = 2,     /* start after a fork */
    CP_EXIT_STAGE_BRANCH_END = 3,   /* end at a direction change */
    CP_EXIT_STAGE_END = 4,
    CP_EXIT_STYLE_LANE = 2,
    CP_EXIT_STYLE_BRANCH = 3,
    CP_EXIT_STYLE_EDGE_FORK = 4,
    CP_EXIT_STYLE_EDGE_FORK_BRANCH = 5,
    CP_EXIT_STYLE_BRANCH_BOUNDARY = 6,
    CP_EXIT_STYLE_INNER_FORK = 7,
    CP_EXIT_STYLE_KIND = 8
};
/* Width-rule codes (1368E08): which neighbour a forking or merging row tapers
 * against, relative to the middle row. */
enum { CP_EXIT_WIDTH_FIXED = 0, CP_EXIT_WIDTH_TOWARD_FIRST = 1, CP_EXIT_WIDTH_TOWARD_LAST = 2 };

typedef struct {
    uint8_t from, direction, to, forced, recommended, kind;
} cp_exit_record_t;
typedef struct {
    uint8_t header;
    unsigned direction_count, record_count, extra_count;
    uint8_t directions[CP_EXIT_MODEL_DIRECTION_CAPACITY];
    int recommended, route; /* direction, or -1 */
    cp_exit_record_t records[CP_EXIT_MODEL_RECORD_CAPACITY];
    cp_exit_record_t extras[CP_EXIT_MODEL_EXTRA_CAPACITY];
} cp_exit_leg_t;
typedef struct {
    int first, last;          /* entrance lane, exit lane across the leg */
    float entrance, outgoing; /* native lane-position units */
    unsigned entrance_width, outgoing_width;
    uint8_t fork_last, fork_first; /* native +28/+29 */
    uint8_t direction, kind;       /* of the source record */
} cp_exit_row_t;
typedef struct {
    float position;
    int first_stage, last_stage, style, row;
} cp_exit_event_t;
typedef struct {
    unsigned row_count, extra_count, event_count;
    cp_exit_row_t rows[CP_EXIT_MODEL_RECORD_CAPACITY];
    cp_exit_row_t extras[CP_EXIT_MODEL_EXTRA_CAPACITY];
    cp_exit_event_t events[CP_EXIT_MODEL_EVENT_CAPACITY];
} cp_exit_prepared_t;
typedef struct {
    int result;
    unsigned leg_count;
    cp_exit_leg_t legs[CP_EXIT_MODEL_LEG_CAPACITY];
    cp_exit_prepared_t prepared[CP_EXIT_MODEL_LEG_CAPACITY];
} cp_exit_model_t;

/* Empty model, as after native reset: one leg with the default header. */
void cp_exit_model_init(cp_exit_model_t *);
/* Record building, as the decoder does per token. Each returns
 * CP_EXIT_MODEL_OK or the code the decoder would stop with. A linked record
 * continues in the second maneuver from record->to with direction/to; all
 * linked records must share record->direction (the route into leg 1). */
int cp_exit_model_add(cp_exit_model_t *, const cp_exit_record_t *);
int cp_exit_model_add_linked(cp_exit_model_t *, const cp_exit_record_t *, uint8_t direction,
                             uint8_t to);
/* Additional ("+") lanes; a linked one requires an existing second leg. */
int cp_exit_model_add_extra(cp_exit_model_t *, const cp_exit_record_t *);
int cp_exit_model_add_extra_linked(cp_exit_model_t *, const cp_exit_record_t *, uint8_t direction,
                                   uint8_t to);
/* Native validation and preparation of the records added so far. On any
 * result other than CP_EXIT_MODEL_OK the model is reset, keeping the result. */
int cp_exit_model_finish(cp_exit_model_t *);
/* Native identifier decoding followed by cp_exit_model_finish. */
int cp_exit_model_parse(cp_exit_model_t *, const char *identifier);
/* A258D0: identifier of a model whose result is CP_EXIT_MODEL_OK, else "".
 * Records on the first leg's recommended direction carry their linked
 * continuations (none: the record is omitted). Additional lanes of the first
 * leg follow as 4-character sections. Returns the length, or -1 when out
 * (size bytes including the terminator) is too small. */
int cp_exit_model_identifier(const cp_exit_model_t *, char *out, size_t size);
/* The native record std::sort (comparator A242A4), shared by the builder. */
void cp_exit_model_sort_records(cp_exit_record_t *records, unsigned count);
#endif
