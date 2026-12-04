#ifndef CR_STOCK_RUNTIME_MATH_H
#define CR_STOCK_RUNTIME_MATH_H
#ifdef __cplusplus
extern "C" {
#endif
/* Legacy Y-up -> stock Z-up, uniform unit conversion.
 * Outputs must not alias the inputs. Clip-space output is multiplied
 * homogeneously to retain native distance-dependent fade units. */
int cr_stock_runtime_matrices(const float clip[16], const float view[16], float scale,
                              float stock_clip[16], float stock_view[16], float normal[16]);
#ifdef __cplusplus
}
#endif
#endif
