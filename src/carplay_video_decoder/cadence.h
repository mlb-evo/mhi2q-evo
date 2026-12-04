#ifndef VP_CADENCE_H
#define VP_CADENCE_H
/* First use is immediate. A backwards clock also triggers a fresh check. */
static int vp_cadence_due(double at, double last, int initialized) {
    return !initialized || at < last || at - last >= 0.25;
}
#endif
