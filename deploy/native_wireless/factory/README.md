# Factory P5092 restore sources

Complete stock files of the factory state. The build takes their checksums
into `profile-targets.txt`; the bundle does not carry them, and restore uses
the copies install keeps on the unit. They are also the source of the
[manual factory restore](../../../docs/installation.md#manual-factory-restore).
They were extracted
unchanged from the MU1329 `MHI2Q_ER_AUG22_P5092` update package (`MMX2QC`):
`efs-sys/10/default/system.img`, paths `etc/eso/production/` and `etc/`.

| File | Destination | SHA-256 |
| --- | --- | --- |
| `smartphone_integrator.json` | `/mnt/system/etc/eso/production/` | `a4a95d6f177165b5652702ebcecf20c85b8f529d45117be12c8ddcefd43ee2a2` |
| `dsistartup.json` | `/mnt/system/etc/eso/production/` | `45eec54e44b65e89b2abdc400901af42324c3a896ef3314d7fb725f978e1ec0e` |
| `pf.conf` | `/mnt/system/etc/` | `d290998923a60d6862461a37008f75e54b7e9f9acf068271c90a723d20961a4b` |
| `pf.ecm0.conf` | `/mnt/system/etc/` | `de90305c6d92a4ab3f04f3c6e726e2f746cf90390681fb5edaf6d288de020f44` |
| `pf.mlan0.conf` | `/mnt/system/etc/` | `16b2e57e53cbc4d86ccc17c69cbf2105f8d590f016042481a27276da1a9f2806` |
| `pf.ppp0.conf` | `/mnt/system/etc/` | `71dcdab5df1321e312c08a540e8417b4e7b917059d26a60336ed7af2416fea5a` |

The factory `smartphone_integrator.json` launches `dio_manager` directly. The
stock PF profiles have no SSH (port 22) or SDIS allowances; those come from the
luka-dev package; our installed profiles extend that policy
(`../../wireless/firewall/*.original`). The factory app image
has no `/mnt/app/root/hooks` files and no `carplay_hook.jar`; its
`smartphone_integrator` and `btstack` match the pinned hashes in
`scripts/native_wireless_recovery.py`.
