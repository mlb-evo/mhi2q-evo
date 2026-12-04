# libopus 1.6.1

Unmodified upstream portable sources (src, celt, silk, include and upstream source lists; unused DNN, tests and build-system files omitted) from https://downloads.xiph.org/releases/opus/opus-1.6.1.tar.gz
SHA256: 6ffcb593207be92584df15b32466ed64bbec99109f007c82205f0194572411a1
License: COPYING (BSD). Download and hash verified 2026-10-10.

scripts/build_opus.py uses upstream source lists and the portable fixed-point
implementation, without platform assembly, SIMD, DNN or floating-point API.
Only the audio helper links this library. The deployment bundle carries COPYING.
