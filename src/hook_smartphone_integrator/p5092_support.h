#ifndef SI_P5092_SUPPORT_H
#define SI_P5092_SUPPORT_H
#include "native_strings.h"
#include "p5092_md5.h"
struct si_p5092_support {
    struct si_native_string_api strings;
    struct si_md5_api md5;
    struct si_identity_queries queries;
    void (*string_construct)(void *string);
};
/* Before entry interception, with a handle for already-loaded libutil. Checks
 * complete byte gates and all six exports at consistent ELF-relative offsets.
 * Does not construct native objects or call stock queries in the constructor.
 * Output is unchanged on failure; caller retains the library handle for life.
 * Native object calls using these APIs belong exclusively to the SI thread.
 */
int si_p5092_support_prepare(struct si_p5092_support *api, void *libutil);
#endif
