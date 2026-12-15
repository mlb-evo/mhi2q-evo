#ifndef CP_SESSION_BUFFERED_SETUP_H
#define CP_SESSION_BUFFERED_SETUP_H
#include "../airplay/setup.h"
#include <stdbool.h>
/* Admission profile for a type-103 buffered main-audio SETUP entry, shared by
 * every transport. main_buffered is whether this session's SETUP enabled the
 * mainBuffered feature. Optional audioMode must be a string; its value does
 * not select the decoder or restrict admission. On mismatch, logs one buffered_setup
 * rejected=profile summary and one buffered_setup_field line per checked numeric field; never logs
 * key bytes. Expected values come from captured wireless sessions. */
bool cp_buffered_setup_profile_matches(const struct ap_setup_descriptor *d, bool main_buffered);
#endif
