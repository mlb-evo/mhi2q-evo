# MHI2Q / P5092 platform constraints

Confirmed behaviour of the MHI2Q head unit (QNX 6.5, firmware P5092) that the
project's code, installer and scripts depend on. Each entry was observed on the
unit or in saved firmware; the original research notes are not published.
Treat these as established facts rather than rediscovering them on another visit.

## Shell environment on the head unit

| Missing or restricted | Use instead |
| --- | --- |
| `printf` (`sh: printf: cannot execute`) | `echo`; fixed delimiters with `echo; echo MARKER`. Do not rely on `echo -e` |
| `dirname` | Shell parameter expansion (`${path%/*}`) |
| `cksum`, `cmp` | Read the file back over SCP and compare or hash it on the host |
| `mkdir` (`Function not implemented`) | Existing directories only. Shell locks use exclusive noclobber files: `set -C; : > "$lock"`, cleaned up with `rm -f` |

These limits apply to HU shell scripts, SSH command strings, installers,
restore paths and collectors. Host, macOS and Docker scripts are unaffected, as
is libc `printf`/`snprintf` in native code.

## File systems

- `/mnt/app` and `/mnt/system` are mounted **read-only** at boot. `/mnt/persist`
  is read-write. An install-time `mount -uw` does not survive a reboot.
  Runtime code must never create, update, rename or delete files on the
  read-only partitions, and must never remount them. Persistent mutable state
  belongs in existing directories under `/mnt/persist`; boot-local logs and
  locks belong in `/tmp`.
- `/tmp` is cleared on every reboot. A copy-and-run procedure must ship every
  binary, script and input it needs, with executable permissions.
- `rename()` on `/tmp` fails with `EXDEV` (errno 18), even within one directory.
  Do not use temp-file-then-rename there.
- Project PID and lock files in `/tmp` report `st_nlink == 2`. A link count alone
  does not identify physical aliases; validate regular-file type, owner, mode and
  opened-object identity instead.
- Cover art is published under the existing `/var/app/icab/tmp` directory: write
  an inactive PNG slot, create a relative temporary symlink, rename it over
  `coverart.png`, then retire the old slot.

## Transferring files

- The SCP receiver cannot create directories under `/tmp`
  (`scp: /tmp//NAME: Function not implemented`). Stage bundles on the app
  partition at `/mnt/app/root/hooks/` after remounting it read-write.
- Upload a whole bundle with **one** recursive `scp -O -r`. One connection per
  file is slow and the unit drops the connection. Read back the same way: one
  grouped recursive SCP.

## QNX C library

- `fcntl()` setter commands (`F_SETFL`, `F_SETFD`, …) may return a **positive**
  value on success. Treat only a negative result as failure (`fcntl(...) < 0`).
  Getter commands keep their own return meaning.
- Adding write permission to a stock executable mapping with `mprotect` fails
  with `EACCES`. The SI hook therefore launches a prepared copy of
  `smartphone_integrator` whose executable `PT_LOAD` also has `PF_W` set. No
  instructions, sections or addresses differ from stock. The hook restores RX
  protection before native `main` runs.

## Firmware integration rules

- Firmware `startup.sh`, the boot chain and the installed stock `framework.json`
  are never modified. Project processes start through project-owned launchers
  and the service manager configuration shipped in the bundle.
- Each replaced firmware file is replaced as a complete reviewed file. Both the
  captured original and the replacement are kept under `deploy/`. Nothing is
  patched in place on the unit.
- The CarPlay video service, decoders and maneuver renderer use QNX Screen
  displayables 3 (cluster CarPlay video), 59 (main MMI CarPlay video) and 98
  (maneuver overlay). The cluster composes them in contexts 80/81/82. See
  [architecture](architecture.md).
