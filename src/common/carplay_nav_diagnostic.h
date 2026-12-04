#ifndef CP_CARPLAY_NAV_DIAGNOSTIC_H
#define CP_CARPLAY_NAV_DIAGNOSTIC_H
#include "carplay_nav.h"

/* Diagnostic policy only; never alters evidence admission or timestamps. */
enum { CP_NAV_DIAGNOSTIC_INTERVAL_MS = 5000 };
struct cp_nav_diagnostic {
    uint64_t logged_ms;
    unsigned state, initialized;
};
static inline int cp_nav_diagnostic_changed(struct cp_nav_diagnostic *d, unsigned state,
                                            uint64_t now) {
    if (d->initialized &&
        (state == d->state ||
         (now >= d->logged_ms && now - d->logged_ms < CP_NAV_DIAGNOSTIC_INTERVAL_MS))) {
        return 0;
    }
    d->initialized = 1;
    d->state = state;
    d->logged_ms = now;
    return 1;
}
enum cp_nav_fix_diagnostic {
    CP_NAV_FIX_ABSENT,
    CP_NAV_FIX_INVALID,
    CP_NAV_FIX_UNOWNED,
    CP_NAV_FIX_FUTURE,
    CP_NAV_FIX_STALE,
    CP_NAV_FIX_FRESH
};
static inline enum cp_nav_fix_diagnostic cp_nav_fix_diagnose(const struct cp_nav_fix *fix,
                                                             uint64_t now) {
    if (!fix) {
        return CP_NAV_FIX_ABSENT;
    }
    if (!fix->valid) {
        return CP_NAV_FIX_INVALID;
    }
    if (!fix->source_epoch) {
        return CP_NAV_FIX_UNOWNED;
    }
    if (now < fix->observed_ms) {
        return CP_NAV_FIX_FUTURE;
    }
    if (now - fix->observed_ms > CP_NAV_FRESH_MS) {
        return CP_NAV_FIX_STALE;
    }
    return CP_NAV_FIX_FRESH;
}
static inline const char *cp_nav_fix_diagnostic_name(enum cp_nav_fix_diagnostic state) {
    switch (state) {
    case CP_NAV_FIX_ABSENT:
        return "absent";
    case CP_NAV_FIX_INVALID:
        return "invalid";
    case CP_NAV_FIX_UNOWNED:
        return "unowned";
    case CP_NAV_FIX_FUTURE:
        return "future";
    case CP_NAV_FIX_STALE:
        return "stale";
    case CP_NAV_FIX_FRESH:
        return "fresh";
    }
    return "unknown";
}
#endif
