# Shared DSICarplay provider

USB and WLAN share this provider within the SI-managed `carplay_manager`.
`dsicarplay_provider.h` exposes the session model and HMI queue. The manager's
`shared_services` coordinator uses the provider's extension callbacks to attach
smartphone-app to the same COMM Agent. The firmware adapter uses the stock
framework and the pinned P5092 ABI.

- `dsicarplay_provider.c` owns the HMI model, request queue, audio focus and
  session-scoped publication.
- `dsicarplay_native.c` and the private native headers own COMM, HMI callbacks
  and publication on P5092. The vehicle native adapter owns the firmware
  subscriptions. Measurement state and iAP2 scheduling live in the manager's
  `vehicle_*` modules.
- `dsicarplay_vehicle.c` exposes vehicle snapshots and owns the short-lived
  lease consumed by the Java fuel-popup guard.
- `sources.list` is consumed separately from the WLAN receiver source list.

USB dispatches HMI requests through `usb/runtime` and `usb/airplay`.
WLAN dispatches them through `wlan/hmi_bridge`. Both use
the same provider without sharing transport queues or session sockets.

On P5092, `DSICarVehicleStates.updateDynamicVehicleInfoMidFrequent` reports
the transmission mode. The Park sample uses the same validity and P value as
stock `dio_manager`, stores the monotonic receive time, and clears on
invalidation or proxy retirement. The `vehicle_provider=gear_park` transition
log reports the preceding Park interval's sample count and maximum gap
between callbacks, including the callback ending that interval.
It also records the original transmission-mode integer, DSI validity, presence
and monotonic time on initial receipt or changes. Source retirement emits a
`gear_summary` with total callbacks and maximum gap, including runs where no
Park transition was observed. These diagnostics do not change permission logic.
