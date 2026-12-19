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
| Image guard | `CONFIG_AURORA_MGMT_IMAGE`, on with `CONFIG_MCUMGR_GRP_IMG` | Firmware update: board ID check and arm gate around MCUmgr's image group, see {ref}`mgmt-image`. |

## Flight Lock

MCUmgr groups can reset the board (`os reset`) and replace the firmware
(the image group).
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
| 0 | `state` | read | - | `state` (name), `state_id`, `type`, `in_flight`, `writable`, `image` |
| 1 | `thresholds` | read | - | `values`: `{NAME: int, ...}`, the running set |
| 1 | `thresholds` | write | `values`: `{NAME: int}`, `defaults`: bool, `save`: bool | `values`, `saved` |
| 2 | `threshold_info` | read | - | `fields`: list of `{name, unit, desc, min, max, default}` |
| 3 | `sensors` | read | - | `uptime_ms` and one map per source, see below |
| 4 | `files` | read | `dir`, `start` | without `dir`: `dirs`; with it: `files`: list of `{name, size}`, `next` |

`writable` in the `state` response tells a tool whether the flight lock
currently lets writes through. `image` is only present on boards with
MCUboot: `confirmed`, `unconfirmed` (trial boot), `pending` (a swap happens
at the next reset) or `unknown` (the boot trailer could not be read). The
vehicle only arms on `confirmed`; see {ref}`mgmt-image`.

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
| 5 | `IMAGE_WRONG_BOARD` | Image `test`: the uploaded image carries another board's ID. |
| 6 | `IMAGE_NO_BOARD_ID` | Image `test`: the uploaded image carries no board ID, or only half of one. |

Image group requests also return MCUmgr's own image errors as
`err: {group: 1, rc}` (`enum img_mgmt_err_code_t`);
[`aurora_update.py`](/tools/aurora_update.md) prints them in words.

(mgmt-image)=
## Firmware Update

core65 and micrometer enable MCUmgr's image group (`CONFIG_MCUMGR_GRP_IMG`)
on top of MCUboot, whose two slots of 1344 KiB each hold the running image
(slot 0) and the uploaded one (slot 1). An update has three steps, and the
firmware never does any of them by itself:

1. **Upload** into slot 1 (`image upload`). Erasing is done along the way
   (`CONFIG_IMG_ERASE_PROGRESSIVELY`), so the upload starts at once.
2. **Test** (`image state` write with `confirm: false`): the image is
   marked for one trial boot, and the next reset swaps it in.
3. **Confirm** (`image state` write with `confirm: true`, no hash) after
   the trial boot, once the ground tool's own checks have passed. A reset
   without confirming makes MCUboot swap the old image back.

Going back to the previous image after confirming takes a new upload of
its image file. With swap-using-offset, the swap leaves the old image one
sector earlier in slot 1 than an uploaded image starts, and only while a
revert is pending do img_mgmt and MCUboot look there. Once the new image
is confirmed, the image list no longer shows slot 1, and testing it is not
possible.
Confirming slot 1 directly, without a trial boot, is turned off
(`CONFIG_MCUMGR_GRP_IMG_ALLOW_CONFIRM_NON_ACTIVE_SLOT=n`, which swap-using-
offset otherwise enables), and so is MCUboot's own shell; both are checked
at build time in `lib/mgmt/image.c`.

[`aurora_update.py`](/tools/aurora_update.md) does every step from the
command line.

### Flight lock and arming

Upload, test, confirm and erase are writes, so the {ref}`flight lock
<mgmt>` refuses them unless the vehicle is on the ground. Reading the image
list and the slot info is always allowed.

The state machine in turn refuses to arm while an update is pending or the
running image is unconfirmed (see {ref}`state-image-gate`). Every image
write holds that arm gate from before the flight lock checks the state until
the command is done, and then rereads the image status. An upload therefore
cannot run while the vehicle arms, and the `image` field of `state` is
current as soon as a command has returned.

### Board ID

An image built for another board must never boot: a micrometer@1 image on a
micrometer@2 would talk to the wrong barometer. Every image carries the
board's ID as two protected TLVs that imgtool adds, `UUID_VID` and
`UUID_CID` (`CONFIG_MCUBOOT_IMGTOOL_UUID_VID_NAME` and `_CID_NAME`, set in
the board's `Kconfig.defconfig`):

| Board | CID |
|-------|-----|
| core65@1 | `1d0f00dc-7810-5a73-ab45-0e6f5b75b48e` |
| micrometer@1 | `4f3c44e2-dae6-516c-9fb9-c8418d8fc96e` |
| micrometer@2 | `a32aca7f-7432-59c2-b3ba-6a2777993546` |

The vendor ID is `2902aa7a-ee7c-5704-af37-4be41f6f500d`, uuid5 of
`auxspace.de`; each CID is uuid5 of the board name under it. A new board or
a revision that cannot run another's image needs its own CID.

Before `test` marks slot 1, the firmware reads the image's protected TLVs
and compares both IDs with its own (`CONFIG_AURORA_MGMT_IMAGE_VID`/`_CID`,
which default to the values above). A different ID fails with err 5, a
missing one with err 6, and the image stays unmarked. MCUboot itself does not
check the IDs (`CONFIG_MCUBOOT_UUID_CID` stays off), so this check is the
only one, and `test` is the only way to mark an image here: confirming slot 1
directly is disabled, as above.

The check is skipped in one state: right after a trial swap, where slot 1
holds the old image and img_mgmt refuses everything except confirming the
running image. An image from before board IDs existed has none, so it cannot
be tested any more; flash it over USB instead.

### Reboot

`os reset` gives the application a chance to clean up
(`CONFIG_MCUMGR_GRP_OS_RESET_HOOK`). After landing, the flight log is still
open for the post-landing window; the hook closes it, then drains the text
log to the card, for at most `CONFIG_SENSOR_BOARD_RESET_FLUSH_MS` (1.5 s)
together. A card that hangs delays the reset by that much and no more. The
hook never refuses a reset.

### Flashing over USB during a trial boot

`west flash` only rewrites the image, not MCUboot's state at the end of
slot 0. During a trial boot that state says "revert at the next boot", so
MCUboot swaps the previous image back over the one just flashed: the board
then runs the old firmware, confirmed, with the flashed one in slot 1.
End the trial boot first, with `confirm` or a reset, then flash. A USB
flash at any other time boots the flashed image as before.

### Corner case: a padded image

An image flashed with `imgtool --pad` (boot magic written, nothing else)
counts as unconfirmed for the arm gate, which asks MCUboot's
`boot_is_img_confirmed()`, but as confirmed for img_mgmt, so `confirm` does
nothing and the vehicle cannot arm. Test and confirm a new image, or flash
over USB. `west flash` does not produce such images.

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

The image tests upload real images (header, protected TLVs, hash TLV)
through img_mgmt into the simulated flash slots of `qemu_x86`, and check
the board ID, the `image` field, arming, and the flight lock in `ARMED`,
`BOOST` and `APOGEE`. MCUboot itself does not run there: the trailer of a
trial boot is written directly, so the swap and the revert after a reset
need hardware.
