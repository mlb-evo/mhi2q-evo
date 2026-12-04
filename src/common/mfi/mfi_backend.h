#ifndef MFI_BACKEND_H
#define MFI_BACKEND_H
#define MFI_BACKEND_LIBRARY "/eso/lib/libairplay.so"
/* Fail closed unless the installed library matches the validated P5092 image. */
int mfi_backend_library_matches(void);
/* Lowercase hexadecimal input, as emitted by the helper callers. */
int mfi_backend_decode_hex_digit(char c);
#endif
