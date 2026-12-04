# Shared CarPlay session descriptions

`info.*` constructs the bounded binary-plist receiver description from a validated
live HMI configuration. `modes.*` owns AirPlay mode/input encoding and the reviewed
P5092 DSI value conversions, with separate namespaces for each wire contract.
`screen_commands.*` builds screen refresh/view commands for both transports.
The shared configuration validator and startup budget keep their HMI admission
contract aligned. `commands.h` names the command fields shared by transports. Reviewed OEM artwork
and HID descriptors live in `resources/info_payloads.h`; they contain no device
identity, pairing material or captured user data.

These files were extracted from `carplay_manager/wireless` for reuse by the wired
session. They own no sockets, receiver state, firmware provider or process
lifecycle. Interface selection, pairing/SAP and session resources remain with the
transport adapters. The current profile builder retains the existing wireless
capability contract; a wired adapter must select only capabilities backed by its
own implementation, not implicitly advertise wireless pairing/control semantics.

The independent profile and modes vectors remain in
`tests/wireless_info_profile_test.py` and `scripts/test_wireless_modes.sh`.
The historical test names describe the original consumer, not a library dependency.

`carplay_info_build(writer, transport, ...)` is the sole /info constructor for
both transports. One `info()` assembles the common dictionary, selecting only
transport-specific extensions. Field names, model, MAC validation/formatting,
features, Bonjour feature text and protocol source version have one owner here.
There is no wired_info builder/header or second set of WIRED_INFO_FIELD keys.
The transport enum is an internal argument, not a deployment/build option.
Wireless still requires a validated HMI configuration; wired currently retains
its six implemented bootstrap fields until the media/application backend and
complete capability profile are ready. This refactor does not advertise
unimplemented wired audio, pairing or application handlers.
