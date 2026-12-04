#ifndef CR_STOCK_PSF_PROVIDER_H
#define CR_STOCK_PSF_PROVIDER_H
#include "stock_psf_scene.h"
#ifdef __cplusplus
extern "C" {
#endif
/* One fixed stock-source worker. Render-thread methods use trylock and never
 * perform file I/O, decompression, allocation or waits. No queued history.
 * Three bounded owner slots retain validated current/next/pending evidence; a
 * changed position invalidates its slot. A changed distance or phone geometry
 * invalidates the junction result. Route/source changes clear all slots.
 * A pending/failed/mismatched/expired result means immediate CarPlay geometry.
 * Road style uses only position freshness; junction scenes also require phone
 * geometry and distance freshness. Neither result authorizes the other. */
typedef struct cr_stock_psf_provider cr_stock_psf_provider_t;
cr_stock_psf_provider_t *cr_stock_psf_provider_create(void);
void cr_stock_psf_provider_destroy(cr_stock_psf_provider_t *);
void cr_stock_psf_provider_submit(cr_stock_psf_provider_t *, const cr_nav_snapshot_t *,
                                  uint64_t now);
int cr_stock_psf_provider_get(cr_stock_psf_provider_t *, const cr_nav_snapshot_t *, uint64_t now,
                              cr_stock_psf_scene_t *);
int cr_stock_psf_provider_road(cr_stock_psf_provider_t *, const cr_nav_snapshot_t *, uint64_t now,
                               cr_stock_road_style_t *);
#ifdef __cplusplus
}
#endif
#endif
