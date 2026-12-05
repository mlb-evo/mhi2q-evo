# P5092 smartphone_integrator launcher

`si_loader_launcher` replaces the SI application executable for the experiment,
preserving PID and argv. When `libsi_wireless.so` and the prepared host are
installed, it adds the library to the existing preload environment and execs the
full prepared copy `/mnt/app/root/hooks/smartphone_integrator.hook-host`. There
is no enable file: the installer commits this launcher after the hook files.
A missing library or prepared host, or a failed prepared exec, uses the complete unchanged
stock `/mnt/app/root/hooks/smartphone_integrator.stock` and the original preload
environment. It does not rewrite framework/startup configuration, fork, contact
radio services or write firmware partitions. Boot scripts/chain remain unchanged.

This application launcher avoids relying on a disk framework override: the
captured P5092 `/etc` framework is served by PID1 and earlier disk edits were
not visible there. SI child executables inherit preload, but the hook checks
the SI singleton symbol before opening a log, socket or worker. Non-SI children
therefore perform no hook work.

The independent `--cksum FILE` mode outputs POSIX CRC and size for installer
verification. It starts no worker and writes no log. Installation uses full
files, an exclusive lock, verified staging and installed-target checks. Hardware
validation of the launcher/loader/cache behavior is still required.


Prepared SI host update after the captured EACCES: installation now includes the
full `smartphone_integrator.hook-host` at `/mnt/app/root/hooks/`. Only ELF program
header byte 0xac changes from 5 to 7, adding PF_W to the existing RX PT_LOAD;
all instructions, sections and virtual addresses are identical to pinned stock.
The full stock file remains separately at `smartphone_integrator.stock`.
With the hook installed, launcher execs the prepared copy with hook; if the hook
or prepared copy is unavailable, it execs unchanged stock without adding hook.
Hook verifies the exact prepared image and restores executable SI pages to RX
before gateways/native main. Writable windows are scoped to entry patching;
cache/protection errors remain checked. Loader/mprotect behavior with PF_W is
an unverified HU hypothesis, not proof that integration is working. Restore the
previous retained session before installation. Neither startup.sh nor the boot
chain is changed. Check prepared-host launch, RX setup, gateway installation,
native bind and then phone activation; capture failures before another reboot.
