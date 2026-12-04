# wireless_net_observer

Collects evidence about the iPhone's transition from Bluetooth to the HU's Wi-Fi
network: AP station association, DHCP leases, ARP, routes and connection attempts.
This is a standalone diagnostic. The Bluetooth runtime does not embed or start
it automatically.

The program queries network state without changing interface or AP settings.
It samples every 15 seconds, up to 28 times within a seven-minute deadline,
and starts a passive `tcpdump` capture on `uap0` for ARP, DHCP, mDNS and TCP SYN
traffic (at most 2,000 packets, 512 bytes per packet). It writes local diagnostic
files; “read-only” refers to the observed network configuration.

When manually invoked, redirect stdout to `/tmp/bt_wireless_network.log`; packet capture
and its status go to `/tmp/bt_wireless_discovery.pcap` and
`/tmp/bt_wireless_discovery.status`. These are private captures: the initial
AP configuration query can include the passphrase.

## Build and verify

Run `bash scripts/build_wireless_receiver.sh` from the repository root.
Docker/QNX produces `build/wireless-receiver/wireless_net_observer` alongside
the receiver and SAP helper. The combined wireless bundle does not embed it or include it in its manifest.

`tests/wireless_net_observer_test.c`, run by `scripts/test_wireless_receiver.sh`,
checks the native observer on the host. Builds and host tests do not deploy or
validate the HU network utilities.
