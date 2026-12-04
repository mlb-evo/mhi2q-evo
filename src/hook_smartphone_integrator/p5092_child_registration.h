#ifndef SI_P5092_CHILD_REGISTRATION_H
#define SI_P5092_CHILD_REGISTRATION_H
#include "child_session.h"
/* After complete loaded SI/COMM fingerprint, on SI thread. Retains the
 * caller's policy/producer callbacks and fills native factory/registry methods
 * from the actual controller. No registration or ownership changes on bind.
 * Failure leaves output unchanged; a not-yet-constructed registry may retry. */
int si_p5092_child_registration_bind(struct si_child_session_api *, void *controller, void *comm);
/* Same checks/output contract, with a static failure tag cleared on success. */
int si_p5092_child_registration_bind_diagnostic(struct si_child_session_api *, void *controller,
                                                void *comm, const char **failure_stage);
#endif
