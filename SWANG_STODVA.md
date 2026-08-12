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

## Layered work plan

### 0. Scaffolding (this commit)
- [x] New app skeleton `applications/main/swang_stodva/` — registers in the
  apps menu, logs a startup line, exits on `FuriSignalExit`.
- [x] Metapackage `applications/main/application.fam` includes `swang_stodva`
  in the `f20`/`f21`/`f22` provides list.
- [x] This roadmap doc.

### 1. NWP-side central mode
- [ ] Confirm the SiWG917 firmware in `lib/wiseconnect_extra/connectivity_firmware`
  is compiled with `RSI_BLE_MAX_NBR_MASTERS`/central role enabled. If not,
  rebuild with central mode on.
- [ ] Verify `rsi_ble_start_scanning` / `rsi_ble_connect` /
  `rsi_ble_get_profiles_async` / `rsi_ble_att_read` /
  `rsi_ble_notification` callbacks are reachable from the current NWP image.

### 2. IPC opcodes
Extend `applications/services/ble/ble_command_engine.c` +
`ble_system_command.c` with:
- [ ] `scan_start(filter_name?)` / `scan_stop` — outbound commands.
- [ ] `connect(addr, addr_type)` / `disconnect` — outbound.
- [ ] `discover_services` / `subscribe_char(handle)` — outbound.
- [ ] `scan_report(addr, name, rssi, adv_data)` — inbound async event.
- [ ] `connection_state(state, reason)` — inbound async event.
- [ ] `notification(handle, data)` — inbound async event.

### 3. Central-side BLE worker
- [ ] New worker under `applications/services/ble/worker/` (or new file
  hierarchy) that mirrors the existing peripheral worker's state machine but
  for a central role: scanning → connecting → discovering → subscribed.
- [ ] Emit decoded events to a public API the swang-stodva app consumes.

### 4. App: display + interaction
- [ ] Render on the 72×16 front matrix: a bar readout, e.g. `"42 KM/H"` in
  large digits, or a scrolling "speed | battery | power" sequence.
- [ ] Render on the 160×80 rear OLED: full dashboard (speed, SoC%, power W,
  V, A, motor temp °C, assist level, brake/lights icons).
- [ ] Wire the BLE central worker: start scan on app entry, filter for
  name `swang-stodva`, auto-connect and subscribe on match, auto-reconnect
  on disconnect.
- [ ] Handle back button → return to apps menu.

### 5. Nice-to-haves (later)
- [ ] Settings page: pick which SW102 to pair with (address + name).
- [ ] Reconnect + retry backoff.
- [ ] Log ride to storage (odometer, avg speed) — Busy Bar has SD.
- [ ] Expose live telemetry via Busy Bar's MQTT bridge for HA integration.

## Reference

- swang-stodva firmware: https://github.com/OmoYauhen/swang-stodva
- swang-stodva phone companion (the proof-of-concept for the BLE subscribe
  flow): https://github.com/OmoYauhen/swang-stodva-app
- SW102 BLE peripheral impl: `swang-stodva/src/sw102/ble_services.c`
- Existing BLE-peripheral service in this repo:
  `applications/services/ble/`
