# CarPlay initialization screen

`initializing.png`, `initializing-small.png`, and `initializing-classic.png`
are the exact 1440x455 previews of the Full, Small, and Classic palette/RLE
resources in `initializing.h`. Regenerate all with Pillow:

    python3 scripts/generate_carplay_shell.py

Typography uses Audi Type SemiExtended (regular and bold). The fonts are licensed
for AUDI AG only and are not distributed with this repository. To regenerate the
images, place `AudiTypeSemiExtended.ttf` and `AudiTypeSemiExtendedBold.ttf` from
your own firmware in `local_logs/fonts/` (ignored by Git). The committed
`initializing.h` already contains the rendered images, so builds do not need them.
The design follows the owner's cluster reference: dark perspective grid,
thin silver message frame, cyan heading, centered icon and sentence-case text.
It does not reproduce or replace the cluster's status bars or gauges.
The card, heading and credit fit within each profile's safe rectangle from
`src/common/carplay_geometry.h`; generation checks their bounds. Small is positioned
in the left safe area. Narrow profiles use smaller type without stretching it.

CarPlay logo source supplied by the owner:
https://commons.wikimedia.org/wiki/File:Apple_CarPlay_Logo.svg
Original SVG: https://upload.wikimedia.org/wikipedia/commons/d/dc/Apple_CarPlay_Logo.svg
`carplay-logo.png` is its 288x288 rasterization. Apple CarPlay branding belongs to
Apple. The source is retained for provenance; no claim of ownership is made.

The service embeds all three images, expands them only at startup using one CPU
buffer, uploads three GL textures, and frees the CPU buffer. The textures contain
5.9 MB of RGB pixels in total (driver storage may differ). It selects the texture
from the current Java view mode immediately after polling control IPC, including
while no decoder is running. No font/image files need copying to the HU.
Host previews and builds do not replace checking all three layouts on the HU.
