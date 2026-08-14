# BLE two-MCU IPC — reference trace

Study-first output for the swang-stodva fork. Purpose: understand how a BLE
command flows between the STM32U595 (app CPU, `f2x`) and the SiWG917 (wireless
coprocessor, `f6x`) so a new command pair (`ble_scan_start` / `ble_scan_stop`)
plus a new async event (`ble_scan_report`) can follow the same shape.

## Architecture recap

- `f2x` (STM32U595, app CPU): app → `ble.h` (public API) → `ble_api.c` →
  `ble_command_engine.c` → intercom → across chip boundary
- `f6x` (SiWG917): intercom → `ble_command_engine.c` (917 side) →
  `ble_system_command_917.c` and `worker/*.c` → RSI SDK
- Async events (adv reports, disconnects) go the other way: RSI callback →
  `worker/_nwp_callbacks/*.c` → event processor → intercom → f2x side → app
  pubsub

## Forward path — `ble_start` traced end-to-end (app → radio)

| Step | File:Line | What happens |
|------|-----------|--------------|
| 1 | `applications/services/ble/ble.h:77` | Public API: `bool ble_start(Ble* ble)` declared |
| 2 | `applications/services/ble/ble_api.c:63-70` | `ble_start()` calls `ble_send_message(ble, BleCommandEnable, NULL, 0, &result)` |
| 3 | `applications/services/ble/ble_api.c:11-51` | `ble_send_message()` builds `BleIntercomFrameGeneric` with opcode `BleCommandEnable` and sends via custom event `BleEventTypeApiCommand` |
| 4 | `applications/services/ble/ble_command_engine.c:31-57` | Event loop triggers `ble_command_engine_run()` → dispatches to command handler (`item->request(frame, instance->ble)`) |
| 5 | `applications/services/ble/ble_system_command_u5.c:310-311` | U5 command array maps `BleCommandEnable` → `ble_command_enable_request` → `ble_command_request_process()` to forward to 917 |
| 6 | intercom (`ble_command_request_process`) | Frame sent across chip boundary via intercom |
| 7 | `applications/services/ble/ble_system_command_917.c:92-107` | 917 handler `ble_command_enable_request()` calls `ble_worker_start()` |
| 8 | `applications/services/ble/worker/ble_worker.c:87-94` | `ble_worker_start()` starts worker thread; state machine eventually reaches `ble_advertise.c:271` and calls `rsi_ble_start_ae_advertising(&ble_ae_adv)` |

## Reverse path — connection event (radio → app)

| Step | File:Line | What happens |
|------|-----------|--------------|
| 1 | `applications/services/ble/worker/_nwp_callbacks/ble_nwp_core_callbacks.c:51-57` | RSI callback `rsi_ble_gap_on_enhance_connect_event()` fires |
| 2 | (same file) | Calls `ble_incoming_nwp_event_processor_spawn_event(event_processor, BleIncomingNwpEventTypeConnected, sizeof(rsi_ble_event_enhance_conn_status_t), resp_enh_conn)` |
| 3 | `applications/services/ble/worker/event_processor/ble_incoming_nwp_event_processor.c:27-48` | Dispatcher: `BleIncomingNwpEventTypeConnected` → `ble_event_handler_gap_connected` (line 31) |
| 4 | `applications/services/ble/worker/event_processor/ble_event_handlers_gap.c:5-33` | Handler processes event, calls `ble_worker_invoke_connect_callback(instance)` |
| 5 | `applications/services/ble/worker/ble_worker.c:66-76` | `ble_worker_invoke_connect_callback()` fires `instance->on_connection_changed_cb(instance->on_connection_changed_ctx, true, remote_addr)` |
| 6 | `applications/services/ble/ble_system_command_917.c:22-53` | Callback is `ble_connection_changed_callback()`, builds intercom frame with `BleCommandSetStatus`, sends back to U5 |
| 7 | intercom | Frame back across chip boundary |
| 8 | `applications/services/ble/ble_system_command_u5.c:237-276` | U5 handler `ble_command_set_status_request()` updates `instance->status`, publishes via `furi_pubsub_publish(instance->on_status_change, (void*)response)` |
| 9 | `applications/services/ble/ble.h:97-101` | App subscribes via `ble_get_pubsub(ble)` |

## Opcode enum

`applications/services/ble/ble_system_command.h:16-27`

```c
typedef enum {
    BleCommandUnknown,
    BleCommandInit,
    BleCommandDeinit,
    BleCommandEnable,        // starts advertising
    BleCommandDisable,
    BleCommandGetStatus,
    BleCommandSetStatus,     // async status update 917 -> U5
    BleCommandForgetPairing,
    BleCommandCount
} BleSystemCommand;
```

## Async event enum

`applications/services/ble/worker/event_processor/ble_incoming_nwp_event_type_enum.h:12-37`

```c
typedef enum {
    BleIncomingNwpEventTypeUnknown,
    BleIncomingNwpEventTypeExit,
    BleIncomingNwpEventTypeForgetPaired,
    BleIncomingNwpEventTypeConnected,       // RSI gap connect callback
    BleIncomingNwpEventTypeDisconnected,
    BleIncomingNwpEventTypePhyUpdateComplete,
    BleIncomingNwpEventTypeConnUpdate,
    BleIncomingNwpEventTypeDataLengthChange,
    // ...
    BleIncomingNwpEventTypeCount,
} BleIncomingNwpEventType;
```

## Files to touch when adding `ble_scan_start` / `ble_scan_stop`

1. `applications/services/ble/ble_system_command.h` — add
   `BleCommandScanStart`, `BleCommandScanStop`, `BleCommandScanReportNotify`
   before `BleCommandCount`.
2. `applications/services/ble/ble_api.c` — implement `ble_scan_start(cb, ctx)`
   and `ble_scan_stop()` on top of `ble_send_message`.
3. `applications/services/ble/ble.h` — declare the two public functions and,
   if we want a dedicated callback rather than reusing pubsub, declare the
   callback type.
4. `applications/services/ble/ble_system_command_u5.c` — request/response
   handler pair for start + stop; response handler for
   `BleCommandScanReportNotify` fires the app callback or publishes via a new
   pubsub.
5. `applications/services/ble/ble_system_command_917.c` — matching pair on
   the 917 side, plus a helper that packs `rsi_ble_event_adv_report_t` into
   a `BleCommandScanReportNotify` intercom frame back to U5.
6. `applications/services/ble/worker/ble_worker.h` — `ble_worker_scan_start`,
   `ble_worker_scan_stop`.
7. `applications/services/ble/worker/ble_worker.c` — call
   `rsi_ble_start_scanning()` / `rsi_ble_stop_scanning()`, potentially with
   `rsi_ble_ae_set_scan_params()` first for the extended-advertising API
   already in use for TX.

## Files to touch when adding `ble_scan_report` (async event)

1. `applications/services/ble/worker/event_processor/ble_incoming_nwp_event_type_enum.h`
   — add `BleIncomingNwpEventTypeScanReport` before `BleIncomingNwpEventTypeCount`.
2. `applications/services/ble/worker/_nwp_callbacks/ble_nwp_core_callbacks.c`
   — replace the current stub `rsi_ble_gap_on_adv_report_event` with a real
   forwarder:
   ```c
   ble_incoming_nwp_event_processor_spawn_event(
       event_processor,
       BleIncomingNwpEventTypeScanReport,
       sizeof(rsi_ble_event_adv_report_t),
       adv_report);
   ```
3. `applications/services/ble/worker/event_processor/ble_event_handlers_gap.c`
   — add `ble_event_handler_gap_scan_report()` that reads the copied payload
   and pushes it back to U5 via `BleCommandScanReportNotify`.
4. `applications/services/ble/worker/event_processor/ble_incoming_nwp_event_processor.c`
   — add dispatch entry for `BleIncomingNwpEventTypeScanReport` →
   `ble_event_handler_gap_scan_report`.

## Gotchas

- **Payload ownership**: RSI callback structs (`rsi_ble_event_*_t`) are only
  valid inside the callback. `ble_incoming_nwp_event_processor_spawn_event()`
  copies them into a heap-allocated `BleIncomingNwpEvent`; the handler owns
  that copy until it returns, then `ble_incoming_nwp_event_free()` runs. Do
  not stash the RSI pointer.
- **U5 vs 917 divergence**: two independent handler arrays
  (`ble_system_command_u5.c` vs `_917.c`). Both must have matching entries at
  the same opcode index — the arrays index by opcode.
- **Opcode space**: system commands 0..7 today; increment `BleCommandCount`.
- **Naming**: `BleCommand<Action>` for opcodes, `ble_command_<action>_request()`
  / `_response()` for handlers, `BleIncomingNwpEventType<Subject>` for events,
  `ble_event_handler_<domain>_<event>()` for their handlers.
- **Blocking vs async**: app-initiated commands are blocking (`ble_send_message`
  waits). Async events use pubsub, non-blocking — think about backpressure if
  scan reports are frequent.
- **Intercom timeout**: `BLE_INTERCOM_TX_TIMEOUT_MS = 1000`. Reports that
  arrive faster than U5 drains them may drop.
- **Scan reports are 917 → U5 uni-directional.** No dual sync pattern to
  copy — this is a new shape in the codebase.
