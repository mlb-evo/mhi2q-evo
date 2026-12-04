# Architecture

In the single supported installation profile, the stock `smartphone_integrator`
(SI) launches the project's `carplay_manager` for both USB and Wi-Fi CarPlay.
At any moment, one session owns the shared native provider. This document
describes the component boundaries in the source tree. Platform facts the design
relies on are listed in [platform constraints](platform-constraints.md).

```mermaid
flowchart LR
    phone["iPhone"]
    bt["btstack + BT hook"]
    si["smartphone_integrator + SI hook"]
    worker["USB worker"]
    hmi["Java patch / HMI"]
    audio["carplay_audio_service"]
    video["carplay_video_service"]

    subgraph manager["carplay_manager process"]
        runtime["unified_runtime"]
        usb["usb/runtime + usb/airplay"]
        wlan["wlan/receiver"]
        app["iap2/<br/>Phone and Now Playing"]
        dsi["One COMM Agent<br/>smartphone-app + DSICarplay"]
        runtime -->|"USB selected"| usb
        runtime -->|"WLAN selected"| wlan
        usb --> app
        wlan --> app
        usb <--> dsi
        wlan <--> dsi
    end

    phone <-->|"Bluetooth bootstrap"| bt
    bt <-->|"CBT1: listener and key"| si
    si -->|"Launch and session channel"| runtime
    si <-->|"smartphone-app RPC"| dsi
    phone <-->|"USB iAP2"| worker
    worker <-->|"Progress and application messages"| usb
    phone <-->|"AirPlay over carplay0 / IPv6"| usb
    phone <-->|"Wi-Fi AirPlay and iAP2 type 130"| wlan
    dsi <-->|"DSICarplay"| hmi
    manager -->|"WAI"| audio
    manager -->|"CVR2"| video
    phone <-->|"Audio streams"| audio
    phone -->|"Video streams"| video
```

## Components

| Component | Responsibility |
| --- | --- |
| [SI hook](../src/hook_smartphone_integrator/README.md) | Device and transport selection, manager launch and stop, watchdog and the barrier before the next session. USB and Wi-Fi use the same SI launch path. |
| [BT hook](../src/hook_btstack/README.md) | Bluetooth discovery, RFCOMM, iAP2/MFi and the bootstrap handoff to SI. BT receives the actual Wi-Fi listener parameters for CarPlay START. |
| [Manager](../src/carplay_manager/README.md) | Accepts session parameters. `unified_runtime` selects the transport, creates the USB runtime or runs the Wi-Fi receiver, and finishes the transport before the Agent closes. A USB worker isolates blocking I/O on `/dev/otg-cinemo`. |
| [USB](../src/carplay_manager/usb/runtime.c) and [Wi-Fi](../src/carplay_manager/wlan/README.md) | AirPlay negotiation, transport sockets, queues and delivery acknowledgements. Media streams are handed to separate services. |
| [DSICarplay](../src/carplay_manager/dsicarplay/README.md) | HMI model shared by both transports: modes, input, audio focus, Phone, Now Playing, cover art and vehicle data. `shared_services` attaches smartphone-app to the same COMM Agent and coordinates service shutdown. |
| [Manager libraries](../src/carplay_manager/README.md) | `airplay/`, `dnssd/`, `profile/`, `iap2/`, `vehicle_*`, `coverart/`, `route_guidance/`, `telephony/` and `cluster/` belong to the manager. |
| [Cross-process contracts](../src/common/README.md) | Session and BT bootstrap, WAI, CVR2, stream definitions, shared iAP2 and crypto primitives. |
| [Audio](../src/carplay_audio_service/README.md) | UDP/TCP reception, AAC and Opus decoding, PCM playback and the microphone. |
| [Video](../src/carplay_video_service/README.md) | Video stream reception, decryption, APV1 delivery and decoder supervision. Started by the service manager, independently of SI. |
| [Maneuver renderer](../src/maneuver_render/README.md) | GLES overlay with maneuver, lane and junction graphics for the cluster. Launched by the video service. |
| `java_patch/` | HMI receives state and sends commands through DSICarplay. Connects CarPlay to cluster screen contexts, BAP route guidance, the phone tab and steering-wheel keys. |

## iAP2 application data

USB forwards application messages from the worker to the parent over IPC.
Wi-Fi receives them from the protected type 130 tunnel in
`wlan/iap2_tunnel_session.*`. Readiness and session-generation checks are done in
the adapters.

Both adapters decode and apply updates with `iap2_phone_apply_message` and
`iap2_now_playing_apply_message`. Each application session keeps its own state,
including revisions and partially received fields. A rejected message keeps the
previous state. The adapter publishes the result to DSI and handles publication
errors.

Cover art uses the shared `coverart/` worker, which decodes, converts and
prepares the PNG on its own thread. Vehicle data comes from native DSICarplay
subscriptions; `vehicle_session` schedules speed and GNSS (NMEA) reports to the
phone over iAP2. Route guidance (`0x5200`–`0x5204`) and the phone lists are
decoded in the manager and published to Java over the CPHB localhost bus.

See [Phone](../src/carplay_manager/iap2/iap2_phone.h),
[Now Playing](../src/carplay_manager/iap2/iap2_now_playing.h),
[route guidance](../src/carplay_manager/route_guidance/README.md),
[telephony](../src/carplay_manager/telephony/README.md),
[USB application](../src/carplay_manager/usb/iap2_application.c) and
[Wi-Fi application](../src/carplay_manager/wlan/iap2_tunnel_session.c).

## Video service and the two screens

The manager negotiates streams with the phone and passes parameters over CVR2.
Video bytes go over TCP directly from the phone to `carplay_video_service`.
USB uses AES-CTR, Wi-Fi uses ChaCha20-Poly1305.

```mermaid
flowchart TB
    manager["Manager USB / Wi-Fi<br/>AirPlay SETUP and commands"]
    phone["iPhone"]
    subgraph service["carplay_video_service process"]
        owner["receiver.c<br/>CVR2, owner admission and TCP accept"]
        cluster["Cluster, type 111<br/>screen_parser + video_pipeline"]
        delivery["apv_stream<br/>APV1 queue and sender thread"]
        mainvideo["MMI, type 110<br/>main_video/supervisor"]
        mainrx["main_video/<br/>screen_parser + session + apv_delivery"]
        owner --> cluster
        owner --> mainvideo
        cluster --> delivery
        mainvideo --> mainrx
        mainvideo -->|"IDR request"| owner
        delivery -->|"IDR and view commands"| owner
    end
    manager <-->|"CVR2"| owner
    phone -->|"TCP 111"| cluster
    phone -->|"TCP 110"| mainrx
    delivery -->|"Private APV1 socketpair"| clusterdecoder["carplay_video_decoder<br/>OMX + EGL, displayable 3"]
    mainrx -->|"Private APV1 socketpair"| maindecoder["wireless_video_decoder<br/>OMX + EGL, displayable 59"]
```

| Boundary | Owner |
| --- | --- |
| CVR2, splash, peer check and TCP accept | `receiver.c`, one receiver per IPC lane |
| Type 111 framing, decryption and AVC validation | `screen_parser.*`, `screen_aead.*`, `video_pipeline.*` |
| Type 111 APV1 queue, reconfiguration and fresh-IDR wait | `apv_stream.*`, own sender thread |
| Type 111 display permission, DisplayManager preflight and cluster decoder launch | `service.c` and `session_control.*`; the preflight runs the `dmdt_capture` child |
| Type 110 fixed MMI geometry, static-video policy and IDR requests | `main_video/supervisor.*` |
| Type 110 framing, geometry, network session and APV1 queue | `main_video/screen_parser.*`, `geometry.*`, `session.*`, `apv_delivery.*` |
| Type 110 decoder child launch, TERM/KILL and reaping | `main_video/decoder_child.*`, driven by the supervisor |
| Decoded buffers, OMX callbacks and EGL output | The decoder process |

The main supervisor starts the pipeline at 1024×480 and schedules bounded IDR
requests at start and once per idle episode. The receiver delivers commands to
the current CVR2 owner. `wvs_close` closes the main session and waits for the
decoder child to exit; repeated closing is safe.

Type 111 and type 110 have separate queues, decoder processes and lifecycles.
Both use the service's AEAD implementation and shared protocol definitions. The
shipped `wireless_video_decoder` renders the MMI screen for both transports.

The cluster shows the CarPlay map when **Traffic** is selected in the Virtual
Cockpit map menu; Standard and Google Earth keep the stock map. Java switches
the cluster to context 81 (CarPlay video), 80 (CarPlay video with the maneuver
overlay) or 82 (stock map with the maneuver overlay).

See the [video service](../src/carplay_video_service/README.md),
[main MMI](../src/carplay_video_service/main_video/README.md),
[decoder](../src/carplay_video_decoder/README.md) and
[CVR2/APV1](../src/common/carplay_video/README.md).

## Threads

| Process / subsystem | Execution |
| --- | --- |
| Manager USB | The parent supervisor services the USB runtime. A child worker isolates USB I/O and link ACK/retry. |
| Manager Wi-Fi | The receiver services control sockets, iAP2, HMI and media adapters in one event loop. |
| Shared manager services | The DSICarplay coordinator and COMM ActiveObject publish state and receive firmware callbacks. |
| Cover art | Separate worker for image conversion and file publication. |
| Video service | The main loop manages presentation and the cluster decoder. CVR2 lanes have their own receiver threads. |
| Type 111 APV1 | Extra delivery thread to the cluster decoder. |
| Type 110 main supervisor | Receive, queueing and child supervision run on the main lane's receiver thread. |
| Decoder | OMX invokes callbacks. Input submission and EGL drawing share one decoder loop. |
| Audio service | One loop services all active playback roles and the microphone. |
| Diagnostic logger | One writer thread in each process that uses `async_log`. Formatting and enqueueing into the bounded queue happen on the caller. |

MMI windows are checked for `VISIBLE` before each redraw, with one retry on
`EFAULT`. `glFinish` completes reads of shared OMX/GPU buffers before they are
reused.

## Session stages

| Stage | USB | Wi-Fi |
| --- | --- | --- |
| Admission | SI selects the USB device and passes its descriptor to the manager. | BT hands the authenticated bootstrap to SI. SI passes the descriptor and bootstrap to the manager. A channel ACK confirms receipt. |
| `SETUP_COMPLETED` | The worker finished iAP2 Identify and MFi; the parent initialized the wired runtime. The `carplay0` listener may open later. | The receiver reported its actual listener. SI may pass the parameters to the Bluetooth worker for CarPlay START. |
| `STARTED` | HMI configured; wired AirPlay reached RECORD/event readiness. | RECORD reply delivered; pairing and protected control/event channels confirmed. The Wi-Fi session is owned by SI and the manager. |
| Teardown | The parent closes AirPlay and application sessions before stopping the USB worker. | The receiver releases session resources before returning to the manager. |
| Shared Agent | The manager finishes the transport and closes the shared provider. SI owns the barrier before the next launch. | Same contract. |

See the [USB supervisor](../src/carplay_manager/usb/supervisor.c),
[USB runtime](../src/carplay_manager/usb/runtime.c) and the
[manager orchestrator](../src/carplay_manager/unified_runtime.c).

## Bootstrap and IPC contracts

BT hands the bootstrap to SI over CBT1. SI passes the manager the session
descriptor and the attested BT owner over the session channel; Wi-Fi uses CSW1.
Its ACK confirms receipt of the parameters before native services are published.

The BT hook and the manager derive temporary bootstrap file names with the same
function, `cp_wlan_bootstrap_paths_init`, from the BT owner PID and connection
generation. The typed receiver configuration is passed to the Wi-Fi pipeline
inside the manager.

`src/common/` holds code used by several processes. Phone, Now Playing, AirPlay
sessions, profiles and DNS-SD belong to the manager.

See the [session channel](../src/common/carplay_session_channel.h),
[bootstrap paths](../src/common/carplay_bootstrap_paths.h),
[Wi-Fi configuration](../src/carplay_manager/wlan_bootstrap.c) and
[common ownership](../src/common/README.md).

## Packaging and recovery

The single package is built into `build/p5092-native-wireless`; see
[installation](installation.md). The set of complete file replacements is defined
by [`single_profile_bundle.py`](../scripts/single_profile_bundle.py).
[Direct SI launch](../deploy/smartphone_integrator/README.md) starts the manager
and [service manager configuration](../deploy/servicemgr/README.md) starts the
video service. Restore returns the reviewed `app.img` base.

## Verification scope

These diagrams match the current sources and the local host and QNX checks.
Host tests cover main MMI AES/IPv6 and AEAD/IPv4, static video, IDR scheduling,
EOF, repeated sessions and reaping a child that ignores TERM. Type 111 tests
cover framing, decryption, the IDR gate and decoder restart. The full build
verifies package hashes and freshly embedded helpers.

Video smoothness, the actual MMI and cluster output, audio and recovery on the
unit require manual checks in the car. `STARTED`, an accepted video frame and a
successful EGL present are separate stages.
