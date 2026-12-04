# Pinned AAC decoder source

Unmodified upstream FDK AAC 2.0.3, commit
`716f4394641d53f0d79c9ddac3fa93b03a49f278` (annotated tag `v2.0.3`,
tag object `cac04476081a23c870fed05c36228cd02c5e7c3d`).

Source: https://github.com/mstorsjo/fdk-aac/tree/716f4394641d53f0d79c9ddac3fa93b03a49f278

Downloaded tag archive SHA-256:
`e25671cd96b10bad896aa42ab91a695a9e573395262baed4e4a2ff178d6a3a78`.
Every retained upstream source file matches this archive. No vendor changes.
The project build selects decoder modules only, uses the raw AAC API and links
statically into a separate project-owned process. No encoder is advertised.

License: complete `fdk-aac/NOTICE`, reviewed 2026-10-09. Source/binary copyright
redistribution is permitted under its conditions; binary recipients must receive
the complete notice and be offered the complete source without charge. The
ordinary deployment bundle contains both NOTICE and a complete source archive.
No endorsement or copyright license fee. The license grants no patent license
and limits use to purposes authorized by appropriate patent licenses. This is
not an Apache/BSD license and this project does not assert patent authorization.

Host tests use independent synthetic FFmpeg native AAC encoder/decoder vectors;
they do not derive expected PCM from FDK. These public synthetic fixtures contain
no captured phone media, identities or credentials.
