# swang-stodva on Busy Bar — plan & status

A fork of `busy-app/busybar-firmware` that adds a native Busy Bar app which
receives live e-bike telemetry from the [swang-stodva][ss] SW102 display over
BLE and renders it on the Busy Bar's LED matrix + rear OLED.

[ss]: https://github.com/OmoYauhen/swang-stodva

## Why a fork

Stock busybar-firmware runs BLE in **peripheral role only** — the coprocessor
(SiWG917) can advertise + serve GATT, but the app layer exposes no APIs to scan
for other devices, connect as a central, or subscribe to remote notifications.
See `applications/services/ble/worker/device/ble_device_base.h`: *"Currently
BSB is a remote and phone is a central."*

The swang-stodva firmware publishes ride telemetry (speed, SoC, power, temp,
etc.) via a custom GATT service. A phone can subscribe to it (that's what
[`swang-stodva-app`][ssa] proves). To let the Busy Bar do the same, we need to
add BLE central capability to the busybar firmware.

[ssa]: https://github.com/OmoYauhen/swang-stodva-app

## Hardware map

| MCU | Role | Where in tree |
| --- | --- | --- |
| STM32U595 (`f20`/`f21`/`f22`) | App CPU: UI, LED matrix, buttons, storage | `applications/`, `targets/f2x` |
| SiWG917 (`f64`/`f65`) | Wireless coprocessor: Wi-Fi, BLE, Matter, crypto | `targets/f6x`, SiWG917 firmware in `lib/wiseconnect_extra/connectivity_firmware` |

The BLE stack (WiSeConnect / RSI) on the SiWG917 supports central mode natively
(`rsi_ble_start_scanning`, `rsi_ble_connect`, `rsi_ble_get_profiles_async`,
`rsi_ble_att_read`, notification callbacks). The gap is on the STM32U595 side
and in the IPC command engine between the two chips.

## Wire protocol (swang-stodva GATT)

From `swang-stodva-app/src/telemetry/`:

- Device advertises name `swang-stodva`. The 128-bit telemetry service is
  **not** advertised (only 16-bit standard UUIDs fit the 31-byte scan
  response). Match by name, discover after connecting.
- Telemetry service: `57430001-9a43-11e5-a58f-0002a5d5c51b`
- Telemetry characteristic (read + notify): `57430002-9a43-11e5-a58f-0002a5d5c51b`
- Payload: packed little-endian, 14 bytes. Version byte `1` first. Fields:
  speed×10 (i16 km/h), SoC (u8 %), power (i16 W, signed), volts×10 (u16 V),
  amps×5 (u16 A), motor temp (i8 °C, signed), assist level (u8), brake (u8
  bool), lights (u8 bool).

## What the initial scoping missed

An earlier draft of this plan assumed BLE central would need new IPC opcodes
between the STM32U595 and the SiWG917. Submodule init + reading the code proved
that wrong — the busybar app calls the RSI BLE SDK **directly** in-process
(`applications/services/ble/worker/**/*.c` all `#include "rsi_ble_apis.h"` and
invoke SDK functions without a command-engine hop). And the NWP config
(`targets/f64/config/ble_config.h`) already provisions one central slot:

```c
#define RSI_BLE_MAX_NBR_PERIPHERALS 1
#define RSI_BLE_MAX_NBR_CENTRALS    1
```

Plus scan/connection-interval defaults are all there (`LE_SCAN_INTERVAL 0x0100`,
`RSI_BLE_SCAN_TYPE SCAN_TYPE_ACTIVE`, `CONNECTION_INTERVAL_MIN/MAX 0x00A0`).
There's even a leftover Silabs test constant `RSI_REMOTE_DEVICE_NAME "Note10"`
that used to scan for a Samsung Note 10.

So the whole NWP/IPC/config layer is ready today. Central APIs available and
unused so far: `rsi_ble_start_scanning`, `rsi_ble_connect_with_params`,
`rsi_ble_disconnect`, `rsi_ble_get_profiles_async`,
`rsi_ble_get_char_services_async`, plus the `rsi_ble_event_adv_report` and
`rsi_ble_event_att_value` callbacks.

## Layered work plan

### 0. Scaffolding (this commit)
- [x] New app skeleton `applications/main/swang_stodva/` — registers in the
  apps menu, logs a startup line, exits on `FuriSignalExit`.
- [x] Metapackage `applications/main/application.fam` includes `swang_stodva`
  in the `f20`/`f21`/`f22` provides list.
- [x] This roadmap doc.

### 1. Central-side BLE client (in-app, no IPC needed)
- [ ] New module — either in the swang_stodva app or under
  `applications/services/ble/worker/client/` for reuse — that owns the state
  machine: scanning → connecting → discovering → subscribed → running.
- [ ] Register `rsi_ble_event_adv_report` callback. Filter reports by
  advertised name `swang-stodva`.
- [ ] On match: stop scanning, call `rsi_ble_connect_with_params()`.
- [ ] On `rsi_ble_event_enhance_conn_status_t`: `rsi_ble_get_profiles_async()`
  → find service `57430001-9a43-11e5-a58f-0002a5d5c51b`.
- [ ] Discover chars via `rsi_ble_get_char_services_async()` → find
  characteristic `57430002-…`. Discover its CCCD descriptor.
- [ ] Write `0x0001` to the CCCD to enable notifications.
- [ ] Register `rsi_ble_event_att_value` (indication/notification callback);
  parse the 14-byte telemetry packet in the handler.
- [ ] Handle disconnect → retry with backoff → back to scanning.

### 2. App: display + interaction
- [ ] Render on the 72×16 front matrix: a bar readout, e.g. `"42 KM/H"` in
  large digits, or a scrolling "speed | battery | power" sequence.
- [ ] Render on the 160×80 rear OLED: full dashboard (speed, SoC%, power W,
  V, A, motor temp °C, assist level, brake/lights icons).
- [ ] Show connection state before first packet lands (searching / connecting
  / stale — no-frames-for-Xs).
- [ ] Handle back button → return to apps menu.

### 3. Nice-to-haves (later)
- [ ] Settings page: pick which SW102 to pair with (address + name), in case
  more than one is in range.
- [ ] Persist last-seen SW102 address; skip the scan phase on next start.
- [ ] Reconnect + retry backoff.
- [ ] Log ride to storage (odometer, avg speed) — Busy Bar has SD.
- [ ] Expose live telemetry via Busy Bar's MQTT bridge for HA integration.

## Coexistence with the existing peripheral role

Because `RSI_BLE_MAX_NBR_PERIPHERALS = 1` and `RSI_BLE_MAX_NBR_CENTRALS = 1`,
the busybar can simultaneously:

- keep advertising to phones (existing `applications/services/ble/`), AND
- connect outward to the SW102 as central (this project).

The two roles share the RSI event dispatch, so any new callbacks the client
module registers have to co-exist with the existing peripheral ones. If they
collide (e.g. two consumers of `rsi_ble_event_att_value`), we'll need a small
event-router. First implementation can keep it simple and see what breaks.

## Reference

- swang-stodva firmware: https://github.com/OmoYauhen/swang-stodva
- swang-stodva phone companion (the proof-of-concept for the BLE subscribe
  flow): https://github.com/OmoYauhen/swang-stodva-app
- SW102 BLE peripheral impl: `swang-stodva/src/sw102/ble_services.c`
- Existing BLE-peripheral service in this repo:
  `applications/services/ble/`
