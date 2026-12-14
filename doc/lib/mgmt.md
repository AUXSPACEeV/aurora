(mgmt)=
# MCUmgr Management

The flight computer speaks [SMP](https://docs.zephyrproject.org/latest/services/device_mgmt/smp_protocol.html),
the protocol of Zephyr's MCUmgr, so ground tools can read and configure it
without scraping shell output.
SMP shares the shell console: the shell recognizes SMP frames and passes
them on, so the same USB cable carries both.

The sensor_board application enables it on the ESP32-S3 boards and on
`native_sim` (see the board `.conf` files); the RP2040/RP2350 boards do not
support it yet. Two parts live in `lib/mgmt`:

| Part | Kconfig | Purpose |
|------|---------|---------|
| Flight lock | always on with MCUmgr and the state machine | Refuses every SMP write unless the vehicle is on the ground and safe. |
| aurora group | `CONFIG_AURORA_MGMT` | State machine status and the flight thresholds. |

## Flight Lock

MCUmgr groups can reset the board (`os reset`), and later ones will replace
the firmware or write files.
None of that may reach a vehicle that is armed or in the air.
One hook sees every SMP request before its handler runs. It refuses every
**write**, in any group, with `MGMT_ERR_EBADSTATE` (rc 6) unless the
state machine is:

- in `IDLE`, or
- landed: neither on the pad nor in flight, and not in `SM_ERROR`, which
  may have been entered mid-flight.

**Reads always pass**, so a ground station can watch an armed vehicle.
`os echo` is a write by protocol, but harmless, and is always allowed as a
connectivity check.

The lock has no Kconfig switch: any build with MCUmgr and the state machine
gets it, including groups that are enabled later.

## The aurora Group

Group ID `CONFIG_AURORA_MGMT_GROUP_ID` (default 64, the first ID MCUmgr
leaves to applications). Payloads are CBOR maps, SMP version 2.

| ID | Command | Op | Request | Response |
|----|---------|----|---------|----------|
| 0 | `state` | read | - | `state` (name), `state_id`, `type`, `in_flight`, `writable` |
| 1 | `thresholds` | read | - | `values`: `{NAME: int, ...}`, the running set |
| 1 | `thresholds` | write | `values`: `{NAME: int}`, `defaults`: bool, `save`: bool | `values`, `saved` |
| 2 | `threshold_info` | read | - | `fields`: list of `{name, unit, desc, min, max, default}` |

`writable` in the `state` response tells a tool whether the flight lock
currently lets writes through.

### Writing Thresholds

The thresholds are the same set as in
{ref}`the state machine docs <state-thresholds>`, with the same names,
units and limits as `state_machine config`.

A write is all-or-nothing: every name and range is checked before anything
is applied, and one bad entry rejects the whole request.

- `values` holds only the thresholds to change (names are
  case-insensitive). The rest keep their running value.
- `defaults: true` starts from the factory (Kconfig) defaults instead of
  the running set, then applies `values` on top. `{"defaults": true}` on its
  own restores the factory set.
- `save` (default true) persists the result to the threshold store.
  `saved: false` in the response means the change only lasts until reboot,
  either because `save` was false or because the board has no store.

Thresholds only change in `IDLE`. After landing the flight lock lets
writes through, but a thresholds write still fails with
`MGMT_ERR_EBADSTATE`.

### Errors

Generic errors use the stock MCUmgr codes in `rc`, so any client can
show them:

| rc | Meaning |
|----|---------|
| 1 (`EUNKNOWN`) | The state machine rejected the thresholds for an unexpected reason. |
| 3 (`EINVAL`) | Malformed request, or neither `values` nor `defaults` given. |
| 6 (`EBADSTATE`) | Refused by the flight lock, or not in `IDLE`. |

Errors specific to the group come back as `err: {group, rc}` with the
`rc` values from `enum aurora_mgmt_err`. The two field errors also name
the field under `field`:

| err.rc | Name | Meaning |
|--------|------|---------|
| 1 | `UNKNOWN` | Reserved catch-all (MCUmgr convention); not sent by the current firmware. |
| 2 | `FIELD_UNKNOWN` | No threshold has this name. |
| 3 | `FIELD_RANGE` | Value outside the field's `min`/`max`. |
| 4 | `STORE_FAILED` | Applied, but writing the store failed. |

## Console Channels

SMP frames travel on the shell UART. The UART log backend must not write to
that UART: it prints from the log thread, byte by byte, so a log line would
land in the middle of an SMP response and the client would drop it. A build
that puts the two on the same UART fails with a `BUILD_ASSERT`
(`lib/mgmt/shell_channel.c`).

| Board | Shell and SMP | Logs and printk |
|-------|---------------|-----------------|
| core65@1 | USB-Serial-JTAG (USB-C) | `uart0`, pin header |
| micrometer@2 | USB-Serial-JTAG (USB-C) | `uart0` header (no HC-12 in this build) |
| micrometer@1 | `uart0` | SD card only, no UART log backend |
| native_sim | shell pty | none on the console |

The SD-card log backend runs on every board, so the flight record is
complete either way. On micrometer@1 nothing is printed on the console
outside of shell output, which includes the output of a fatal error. Use a
debug build with coredumps (`coredump.conf`) to investigate crashes there.

## Testing

`tests/lib/mgmt` runs every command through the real SMP stack over the
dummy transport on `qemu_x86`, including the flight lock against
`os reset`.
