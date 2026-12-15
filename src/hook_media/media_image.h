#ifndef FP_MEDIA_IMAGE_H
#define FP_MEDIA_IMAGE_H
#include <stddef.h>
#include <stdint.h>
int fp_media_image_matches(const char *path, const uint8_t expected[64], size_t size);
#endif
