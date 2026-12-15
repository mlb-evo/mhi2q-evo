# mhi2q-evo

Wired and wireless Apple CarPlay for the Audi **MHI2Q** infotainment system,
built into the head unit itself and extended to the Virtual Cockpit and HUD.

No dongle and no extra hardware: the project runs its own CarPlay receiver on
the head unit and uses the unit's built-in Bluetooth and Wi-Fi. The phone appears
in the stock MMI device list like any other phone. CarPlay video, maps, route
guidance, phone and media data also reach the instrument cluster.

Questions, feedback and news: Telegram channel **[@mhi2qevo](https://t.me/mhi2qevo)**.

> **Experimental.** This project replaces and hooks firmware components of your
> car's infotainment unit. It currently supports one firmware version (P5092).
> Many features are verified in host tests and ARM emulation and still need
> checks in a car. Use it at your own risk; see the [disclaimer](#disclaimer).

## Contents

- [Features](#features)
- [CarPlay route guidance (RGI)](#carplay-route-guidance-rgi)
- [How it differs from other solutions](#how-it-differs-from-other-solutions)
- [Supported hardware](#supported-hardware)
- [Building](#building)
- [Installing and restoring](#installing-and-restoring)
- [Development](#development)
- [Roadmap](#roadmap)
- [Repository layout](#repository-layout)
- [Documentation](#documentation)
- [Contact](#contact)
- [Sources and credits](#sources-and-credits)
- [License](#license)
- [Disclaimer](#disclaimer)

## Features

**Connection**

- **Wireless CarPlay** over the head unit's own Bluetooth and Wi-Fi, set up through
  the stock MMI phone pairing and device list.
- **Wired CarPlay** over USB through the same project-owned receiver, so both
  transports share one implementation and feature set.

**Main screen**

- Full-screen 1024×480 CarPlay with hardware H.264 decoding.
- MMI rotary knob, joystick, Select/Back and touchpad input.

**Virtual Cockpit and HUD**

- **CarPlay map in the instrument cluster.** CarPlay's second "instrument
  cluster" display is rendered in the Virtual Cockpit. Select it with the stock
  VC map menu (**Traffic**). Full and Small view sizes follow the cluster layout.
- Day / Night / Auto appearance follows the stock map setting.
- **Turn-by-turn guidance** from CarPlay navigation apps that publish route
  guidance (for example Apple Maps and Google Maps) on the HUD and in the
  cluster: maneuvers, lanes, distance bargraph,
  ETA and destination.
- **Stock-style maneuver graphics.** The GLES renderer draws KDK junctions and
  ExitView lane guidance over the CarPlay map or the stock map.
- Now-playing **album art** in the cluster media widget.
- Cluster **phone tab** with recents, favourites and call controls from the iPhone.

**Steering wheel**

- Short voice-button press starts **Siri** while CarPlay is connected. Without
  CarPlay, the button controls the stock voice assistant as usual.
- Next/previous track from the steering wheel and the MMI.
- Left roller: rotation zooms the cluster map, a press toggles the route-info
  readout. Holding the roller for two seconds opens a **service menu** with live
  video metrics and build information.

**Audio**

- Media as AAC-LC 48 kHz stereo, including buffered (type 103) playback.
- Siri, calls and navigation prompts with Opus decoding, packet-loss concealment
  and the car microphone.

**Vehicle data**

- Vehicle speed and GNSS position are sent to the iPhone for better positioning.

**Safe installation**

- One reproducible package, with complete-file replacements, pinned hashes,
  installer locks, on-unit verification and full restore to the reviewed base.
  Firmware boot scripts and the stock framework configuration are never modified.

## CarPlay route guidance (RGI)

The mhi2q-evo receiver reads iAP2 route guidance from the iPhone over wired and
wireless CarPlay. The iPhone supplies the route and upcoming maneuver. The
CarPlay manager selects the guidance view and publishes a complete scene for the
current maneuver. The Virtual Cockpit renderer draws that scene, and the Java
bridge sends the corresponding maneuver descriptor to the HUD through Audi's
BAP interface.

| KDK junction view | ExitView lane guidance |
| --- | --- |
| ![KDK preview of a right turn with a blue 3D arrow over the junction](assets/rgi/kdk.png) | ![ExitView preview of two through lanes and one recommended right-hand exit lane](assets/rgi/exitview.png) |

*Local previews of project-generated scenes. The ExitView example is the
scene of a stock layout identifier, rasterized on the host without the
original shaders. In-car validation on P5092 is pending.*

- **KDK** shows a 3D arrow through the maneuver and the junction approaches.
  When the current position, course and maneuver match a compatible PSF road
  graph, KDK can use the junction geometry from the car's navigation database.
- **ExitView** turns the iPhone's lane plan into the stock layout identifier
  and draws it with the generator ported from the stock firmware: lane
  openings and closings, forks, bifurcations, markings and a blue arrow on
  each recommended lane. Verified PSF lane connections can also supply a
  missing lane panel for supported two-lane splits. An explicit hide request
  from CarPlay takes precedence.
- **Automatic map selection** checks the coverage of installed regional Basic
  PSFs and uses map data when only one candidate matches. With ambiguous maps
  or no match, the manager uses the guidance available from the phone.

See the [navigation component](src/carplay_manager/navigation/README.md) for
supported layouts, map selection and host tests.

## How it differs from other solutions

| | Stock MHI2Q CarPlay | Wireless CarPlay dongles | [mib2q-carplay-rgi](https://github.com/luka-dev/mib2q-carplay-rgi) | [mib2q-carplay](https://github.com/kamgurgul/mib2q-carplay) | **mhi2q-evo** |
| --- | :---: | :---: | :---: | :---: | :---: |
| Wired CarPlay | ✅ | — | ✅ (stock) | ✅ (stock) | ✅ |
| Wireless CarPlay | — | ✅ | — | Via a dongle | ✅ Built in |
| Extra hardware for wireless | — | Dongle in the USB port | — | Dongle in the USB port | — |
| CarPlay map in the Virtual Cockpit | — | — | — | ✅ (experimental) | ✅ |
| Route guidance in HUD / cluster | — | — | ✅ | ✅ | ✅ |
| Album art and phone tab in the cluster | — | — | ✅ | ✅ | ✅ |
| Siri on the steering-wheel voice button | — | — | ✅ | ✅ (opt-in) | ✅ |
| Android Auto in the cluster | — | — | — | ✅ | — |
| Firmware | All | All | MHI2Q | P5152, P5092, P5087 | P5092 |
| CarPlay implementation | Stock | Stock wired CarPlay behind a Wi-Fi bridge | Stock, hooked | Stock, hooked | Project-owned receiver |

- **Stock firmware** supports wired CarPlay on the main screen only. The cluster
  and HUD show nothing from CarPlay navigation.
- **Wireless dongles** convert wireless CarPlay into wired CarPlay for the stock
  receiver. They need extra hardware and add latency and start-up time. They
  inherit every limit of the stock integration.
- **[mib2q-carplay-rgi](https://github.com/luka-dev/mib2q-carplay-rgi)**, the
  project this one grew out of, hooks the stock `dio_manager` to forward route
  guidance, cover art and phone lists from stock wired CarPlay to the cluster
  and HUD.
- **[kamgurgul/mib2q-carplay](https://github.com/kamgurgul/mib2q-carplay)** is
  another project based on mib2q-carplay-rgi. It also hooks the stock CarPlay
  and adds Android Auto in the cluster, an experimental CarPlay cluster map
  (AltScreen) and an SD-card installer through M.I.B. It supports more firmware
  versions. Wireless needs a dongle.
- **mhi2q-evo** replaces the stock CarPlay session with its own implementation of
  the AirPlay and iAP2 protocols. It keeps the stock HMI, device management and
  audio routing. That is what enables wireless CarPlay without a dongle, through
  the unit's own Bluetooth and Wi-Fi. The same receiver drives the cluster map,
  route guidance and audio for wired and wireless sessions.

## Supported hardware

| | |
| --- | --- |
| Head unit | Audi MHI2Q, MU1329 |
| Firmware | **P5092** (`MU1329-MHI2Q_ER_AUG22_P5092`) |
| Cluster | Virtual Cockpit (FPK); HUD where fitted |
| Phone | iPhone with CarPlay |

The installer verifies firmware hashes before changing anything, so other firmware
versions are refused. Porting to another version means re-checking the pinned
binaries and ABI offsets in the hooks.

## Building

Requirements: Docker, Python 3 with Unicorn, a local
`qnx65-armv7-toolchain:latest` Docker image (QNX 6.5 ARMv7; not distributed),
and firmware files extracted from your own unit. They are listed in
[firmware inputs](docs/installation.md#firmware-inputs).

```sh
python3 scripts/build_native_wireless.py
```

This full rebuild compiles the Java patch, hooks, launchers, manager, audio and
video services, decoders and maneuver renderer. It runs the ARM ABI checks and
produces the verified package `build/p5092-native-wireless`. See
[building, installing and restoring](docs/installation.md).

## Installing and restoring

The deploy wrapper uploads and verifies the complete package over SSH (host
alias `mmi`). It keeps a local recovery session for every installation.

```sh
./scripts/deploy.sh install    # install or update; restart the MMI afterwards
./scripts/deploy.sh collect    # download logs from /tmp
./scripts/deploy.sh restore    # return to the factory state (stock PF: no SSH)
```

Read [the installation guide](docs/installation.md) before your first install.
It covers prerequisites, the manual fallback, logs and the in-car checklist.

## Development

Host regression suites (C with sanitizers, Java and Python) run without a car:

```sh
./scripts/test_airplay_alt.sh
./scripts/test_map_probe_java.sh
python3 tests/deploy_test.py
```

Each component README lists its own test scripts under `scripts/test_*.sh` and
`tests/`.

`scripts/test_host.sh` runs the C and Python suites in the `host-tests` Docker
image (`docker/host-tests.Dockerfile`), which carries every compiler, library
and Python package they need. Linux artifacts go to `build/linux/`:

```sh
./scripts/test_host.sh                       # every host suite
./scripts/test_host.sh test_airplay test_wireless_receiver
./scripts/test_host.sh --list
```

Suites that start their own Docker image (Java, QNX), need a firmware file
argument (`test_stock_psf*`) or the macOS CommonCrypto oracle
(`test_airplay_alt`) run directly on the host. The image stands in for
platform pieces with test-only substitutes: `<net/if_dl.h>`,
`<OpenGL/gl.h>` and the AES-CTR exports of the firmware `libairplay.so`
(OpenSSL).

First-party C/C++ follows the root `.clang-format`. Run the formatter through
Docker Compose on the files you changed:

```sh
docker compose build clang-format
docker compose run --rm --user "$(id -u):$(id -g)" clang-format -i -style=file path/to/file.c
```

Diagnostics use the asynchronous logger in `src/common/async_log.h`. Protocol
constants live in the owning protocol header, never inline. HU shell scripts
must respect the [platform constraints](docs/platform-constraints.md). For
example, the unit has no `printf`, `mkdir` or `cksum`.

## Roadmap

1. **Enhanced route guidance.** Validate map switching and PSF-assisted junction
   and lane guidance on P5092, and extend coverage to more lane layouts.
2. **CarPlay video.** Video playback from the iPhone through CarPlay.
3. **Custom settings.** User-configurable options for the project's features.
4. **Easier setup from an SD card.** Install, update and restore from an SD card,
   without an SSH connection from a computer.

## Repository layout

| Path | Purpose |
| --- | --- |
| [`src/carplay_manager/`](src/carplay_manager/README.md) | CarPlay session manager: USB and Wi-Fi transports, AirPlay, iAP2, DSICarplay HMI provider, route guidance, telephony, cover art, vehicle data |
| [`src/hook_smartphone_integrator/`](src/hook_smartphone_integrator/README.md) | Hook in the stock `smartphone_integrator`: device selection and manager lifecycle |
| [`src/hook_btstack/`](src/hook_btstack/README.md) | Hook in the stock `btstack`: wireless CarPlay Bluetooth bootstrap |
| [`src/carplay_video_service/`](src/carplay_video_service/README.md), [`src/carplay_video_decoder/`](src/carplay_video_decoder/README.md) | Video reception, decryption and OMX/EGL decoding for the main screen and the cluster |
| [`src/carplay_audio_service/`](src/carplay_audio_service/README.md) | Audio playback (AAC, Opus, PCM) and the microphone |
| [`src/maneuver_render/`](src/maneuver_render/README.md) | GLES maneuver and junction renderer for the cluster |
| [`src/common/`](src/common/README.md) | Cross-process IPC contracts, crypto, iAP2 and QNX Screen helpers |
| `java_patch/` | Patches to the stock HMI (Java): cluster contexts, BAP route guidance, phone tab, keys |
| [`deploy/`](deploy/README.md) | Reviewed replacement files, factory files they are checked against, and installer |
| [`scripts/`](scripts/README.md) | Build, test, packaging and deployment entry points |
| `tests/` | Host regression tests and firmware stubs |
| [`tools/`](tools/firmware/README.md) | Host tools: firmware inspection and ARM emulation, maneuver preview, wireless replay |
| `third_party/` | Vendored Mbed TLS, Monocypher, FDK AAC, Opus, LZMA, stb and OpenMAX IL headers |
| `toolchain/qnx65-abi/` | QNX Screen ABI headers used for cross-compilation |

## Documentation

- [Architecture](docs/architecture.md): processes, threads, transports, video and audio pipelines.
- [Building, installing and restoring](docs/installation.md).
- [Platform constraints](docs/platform-constraints.md): confirmed QNX and head-unit behaviour.

Each component directory has a README describing its sources, protocols and tests.

## Contact

Join the Telegram channel **[@mhi2qevo](https://t.me/mhi2qevo)** to ask questions, report
results from your car and follow development. Bugs and pull requests are welcome
on GitHub.

## Sources and credits

This project builds on the work and published research of others:

- [luka-dev/mib2q-carplay-rgi](https://github.com/luka-dev/mib2q-carplay-rgi) by LuKa:
  the original MHI2Q CarPlay route guidance, cover art and phone integration.
  This repository started from it, and its Java bridge, maneuver renderer and
  telephony are ported from it.
- [ludwig-v/wireless-carplay-dongle-reverse-engineering](https://github.com/ludwig-v/wireless-carplay-dongle-reverse-engineering):
  wireless CarPlay dongle internals and protocol notes.
- [shilapi/xcertplay](https://github.com/shilapi/xcertplay): reference for iAP2
  messages, HID reports and the CarPlay session flow.
- [maaiika/Carplay](https://github.com/maaiika/Carplay) and
  [openairplay/openairplay](https://github.com/openairplay/openairplay): AirPlay
  receiver `/info` and feature references.
- DiPlay: reference for audio stream and buffered audio declarations.
- [EthanArbuckle/iPhone18-3_26.1_23B85_Restore](https://github.com/EthanArbuckle/iPhone18-3_26.1_23B85_Restore):
  iOS system binaries used to check the protocols statically.
- [adi961/mib2-android-auto-vc](https://github.com/adi961/mib2-android-auto-vc):
  earlier work on navigation in the MIB2 Virtual Cockpit.
- [@fifthBro](https://t.me/fifthBro): MHI2Q knowledge and help.

Everything else comes from static analysis of the saved P5092 firmware and iOS
binaries, plus logs captured on a real car. No Apple or Audi code is
distributed.

## License

Original project code and documentation are licensed under
[GNU GPL version 3](LICENSE) (GPL-3.0-only), with limited
[additional permissions for FDK AAC and firmware integration](LICENSE-EXCEPTIONS.md).
Third-party code, SDK headers, firmware and captured stock configurations keep
their own terms; see [licensing scope and notices](LICENSE-EXCEPTIONS.md#scope).

If you distribute a modified version, make the corresponding source, including
your changes, available to recipients under the GPL. Pull requests are welcome.

## Disclaimer

This project modifies firmware binaries and system configuration of your
infotainment unit. Back up everything, keep the recovery sessions the deploy
script creates, and only proceed if you can recover the unit yourself. The authors
are not responsible for damage, bricked units or warranty issues. Audi, MMI,
Virtual Cockpit, Apple, CarPlay, iPhone and Siri are trademarks of their
respective owners; this project is not affiliated with or endorsed by them.

---

<sub>What are you doing all the way down here? There's nothing to see…</sub>

<details>
<summary>…or is there?</summary>

<br>

### 🚀 Coming soon. Maybe. Someday. No promises.

- **Multichannel audio support** - from stereo up to 6- or even 8-channel
- **Apple Spatial Audio**
- **Dolby Atmos** - High Quality 5.1.2 masters

Stay tuned. 👀

</details>
