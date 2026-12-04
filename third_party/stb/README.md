# stb_image

Unmodified stb_image v2.30 by Sean Barrett and contributors, relocated from the
retired `src/hook_dio_manager/coverart` module. Copyright and dual public-domain /
MIT terms are embedded at the end of `stb_image.h`.

The wireless artwork worker and the maneuver renderer resource decoder each
provide one implementation translation unit in their separate executables.
Both disable stdio/TLS and bound dimensions before decoding. Renderer resource
input additionally requires the PNG signature; host preview tools also compile
the unmodified decoder for local verification.
