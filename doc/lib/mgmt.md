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
| aurora group | `CONFIG_AURORA_MGMT` | State machine status, the flight thresholds and a sensor snapshot (`CONFIG_AURORA_MGMT_SENSORS`). |
| Log files | `CONFIG_AURORA_MGMT_FILES` | Read-only download of the log directories, through MCUmgr's file group. |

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

**Reads pass**, so a ground station can watch an armed vehicle, with one
exception: **reads of the SD card** (the file group and the `files`
command) are refused the same way. They compete with the flight logger for
the card, and a stalled write costs flight data. The check runs on every
request, so a download that is running when the vehicle arms stops at its
next chunk.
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
| 3 | `sensors` | read | - | `uptime_ms` and one map per source, see below |
| 4 | `files` | read | `dir`, `start` | without `dir`: `dirs`; with it: `files`: list of `{name, size}`, `next` |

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

### Sensor Snapshot

`sensors` returns the latest sample of every source in one response, about
250 bytes. It is a read, so the flight lock lets it through in every state,
including in flight.

```text
{"uptime_ms": 81234,
 "imu":    {"age_ms": 4, "accel": [120, -40, 9806], "gyro": [1, -2, 0]},
 "baro":   {"age_ms": 7, "pressure": 101325, "temperature": 23450},
 "flight": {"age_ms": 7, "altitude": 412, "velocity": -20,
            "acceleration": 9810, "accel_vert": 30,
            "orientation": [89120, 1200, -300], "calibrated": true},
 "vbat":   {"age_ms": 210, "voltage": 7920}}
```

Every number is an integer in thousandths of the unit below, so no floats
travel on the wire:

| Map | Key | Unit on the wire | Source |
|-----|-----|------------------|--------|
| all | `age_ms` | ms since the sample was taken | |
| `imu` | `accel` [x, y, z] | mm/s² | IMU, sensor frame |
| `imu` | `gyro` [x, y, z] | mrad/s | IMU, sensor frame |
| `baro` | `pressure` | Pa | barometer |
| `baro` | `temperature` | m°C | barometer |
| `flight` | `altitude` | mm above the pad | state machine inputs (Kalman-filtered with `CONFIG_FILTER`) |
| `flight` | `velocity` | mm/s, vertical | state machine inputs |
| `flight` | `acceleration` | mm/s², magnitude | state machine inputs |
| `flight` | `accel_vert` | mm/s², vertical, gravity removed | state machine inputs |
| `flight` | `orientation` [yaw, pitch, roll] | m° | state machine inputs |
| `flight` | `calibrated` | bool | attitude calibration done |
| `vbat` | `voltage` | mV | battery sense (`CONFIG_VBAT`) |

A map is left out when its source is not built in or has not delivered a
sample since boot (`flight`: since the state machine was started), so a
tool must not expect all four. A `flight` value that is not a finite number
comes back as `null`.

The samples are copied when the sensors publish them, by zbus listeners in
the flight thread. A request only reads those copies. It never holds a
sensor channel, so polling cannot make a sensor publish fail. The
response is a snapshot: polling it is limited by the round trip over the
shell, not by the sensor rates.

### Log Files

The data logger (which also holds the state machine audit) and the file log
backend write to the SD card. With `CONFIG_AURORA_MGMT_FILES` (on by default when
`CONFIG_MCUMGR_GRP_FS` is enabled), a ground tool can download their files
without taking the card out:

- `files` without `dir` returns the exposed directories. They come from the
  `CONFIG_AURORA_MGMT_FILES_*_DIR` options, which default to the directories
  of the data logger and the log backend. The audit directory is empty by
  default: current firmware writes the audit into the flight log, and the
  option only exposes the `STATE/` directory older firmware left on a card.
- `files` with `dir` lists the files directly in it, with their sizes, as
  many as fit into one response. If more follow, `next` is the `start` to
  ask for next. A file created or deleted between two pages can shift the
  rest of the listing by one.
- MCUmgr's file group (fs_mgmt) downloads a file in chunks of about 1.4 KiB
  from any offset, and computes a CRC32 over any byte range.

Only files directly in an exposed directory can be read. Every other path,
and every upload, is refused with `MGMT_ERR_EACCESSDENIED` (rc 11).
fs_mgmt has no delete command, so the card cannot be changed over SMP.

A file that is still being written can be read. The download sees it as of
the writer's last sync, about once per second for the flight log.

[`aurora_logs.py`](/tools/aurora_logs.md) lists and downloads the files,
verifies every download against the device's CRC32, resumes interrupted
downloads and fetches only a time window of a large flight log.

### Errors

Generic errors use the stock MCUmgr codes in `rc`, so any client can
show them:

| rc | Meaning |
|----|---------|
| 1 (`EUNKNOWN`) | The state machine rejected the thresholds for an unexpected reason. |
| 3 (`EINVAL`) | Malformed request, or neither `values` nor `defaults` given. |
| 6 (`EBADSTATE`) | Refused by the flight lock, or not in `IDLE`. |
| 11 (`EACCESSDENIED`) | `files` or a file request for a path outside the exposed log directories, or an upload. |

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

## Thread Priority

The shell transport sends a response one byte at a time and waits for the
host to collect each byte, so the MCUmgr work queue keeps the CPU busy for
the whole response. At Zephyr's default priority (3) that thread runs above
the flight thread, and a ground tool polling `sensors` back to back cut the
sensor loop on micrometer@2 from 111 Hz to 25 Hz.

The board `.conf` files therefore set
`CONFIG_MCUMGR_TRANSPORT_WORKQUEUE_THREAD_PRIO=11`, below the flight thread
(6), the loggers (8, 9) and the watchdog feeder (10). With that the loop
keeps its full rate under any polling load; SMP answers up to ~115 requests
per second. A new board that enables MCUmgr needs the same setting.

## Testing

`tests/lib/mgmt` runs every command through the real SMP stack over the
dummy transport on `qemu_x86`, including the flight lock against
`os reset` and the sensor snapshot, fed by publishing on the sensor
channels.
