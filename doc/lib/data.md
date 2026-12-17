# Data Logger

Format-agnostic telemetry data logger for flight/sensor applications.
Sensor readings are captured as {c:struct}`datapoint` and serialised
through a pluggable formatter backend (vtable pattern).

## Built-in Formatters

The flight-time path uses a fixed-size **binary** formatter that writes
to a raw flash partition, to a raw region of a disk-access block device
or to a file. Two text formatters are provided as post-flight
conversion targets.

- **Binary** (`CONFIG_DATA_LOGGER_BIN`): live flight-time log. Three
  backends are selectable via `CONFIG_DATA_LOGGER_BIN_BACKEND`:

  - `DATA_LOGGER_BIN_BACKEND_FLASH` — internal flash partition,
    treated as a circular ring with **boost-freeze** semantics.
  - `DATA_LOGGER_BIN_BACKEND_DISK` — sector range of a Zephyr
    disk-access device (typically SD card), written linearly through a
    RAM ring buffer. Used by `sensor_board_v2`.
  - `DATA_LOGGER_BIN_BACKEND_FS` — ordinary file on a mounted filesystem,
    written linearly. Used by **AUX-Core and µMeter**.

  See {ref}`bin-format` below.

- **CSV** (`CONFIG_DATA_LOGGER_CONVERT_CSV`): conversion target. One
  header row, then one row per `CONFIG_DATA_LOGGER_CSV_WINDOW_NS`
  time window. Each row carries one full sensor snapshot — every
  datapoint whose timestamp falls within the window is merged into the
  same row. Cells for sensor groups that did not produce a sample in a
  given window are left empty. The last two columns are `state` and
  `event` (see {ref}`sm-audit`).

- **InfluxDB Line Protocol** (`CONFIG_DATA_LOGGER_CONVERT_INFLUX`):
  conversion target. One line per datapoint, no header row. The state
  machine state is a `state` tag, and audit entries are
  `type=sm_audit` lines (see {ref}`sm-audit`).

(bin-format)=

## Binary Flight-Time Log

The binary formatter is the live writer used during a flight. It
writes frame-aligned blocks to one of three backends. The flash and disk
backends bypass the filesystem; the filesystem backend writes the same
frames to a file. The on-storage layout is identical
across backends: a sequence of fixed-size *frames*
(`CONFIG_DATA_LOGGER_BIN_FRAME_SIZE`, typically one flash erase block
of 4096 bytes). Each frame begins with a 32-byte
{c:struct}`aurora_bin_frame_header` followed by densely packed 32-byte
{c:struct}`aurora_bin_record` entries; unused bytes at the tail of a
partial frame remain in the erased (`0xFF`) state. Records preserve
the {c:struct}`sensor_value` channels losslessly so post-flight tooling
can replay filters and the state machine bit-exactly.

### Flash Backend (circular)

Targets a fixed flash partition selected via the device-tree chosen
entry `auxspace,flight-log`:

```dts
&flash0 {
    partitions {
        compatible = "fixed-partitions";
        #address-cells = <1>;
        #size-cells  = <1>;
        flight_log: partition@300000 {
            label = "flight_log";
            reg   = <0x300000 DT_SIZE_M(1)>;
        };
    };
};
/ { chosen { auxspace,flight-log = &flight_log; }; };
```

The partition is treated as a **circular ring**. Pre-boost telemetry
overwrites old data continuously; once a {c:enumerator}`DLE_BOOST`
event is delivered via {c:func}`data_logger_event`, the ring is frozen
forward from that point and writes proceed linearly until the partition
fills or {c:enumerator}`DLE_LANDED` plus the post-landed pad window
closes the logger. This trades unbounded pre-boost history for a
guaranteed BOOST→LANDED window on partitions too small to hold a full
flight.

Producer-side records are memcpy'd into DMA-aligned RAM staging
buffers; `CONFIG_DATA_LOGGER_BIN_BUF_COUNT` (default 3, triple
buffering) absorbs the per-sector erase latency (~25 ms on QSPI NOR).
The writer thread issues one {c:func}`flash_area_erase` plus one
{c:func}`flash_area_write` per frame.

### Disk Backend (linear ring buffer)

Targets a sector range of a Zephyr disk-access device (typically an SD
card via `zephyr,sdmmc-disk`). The region is described by an
`auxspaceev,flight-log-disk` node referenced through the chosen entry
`auxspace,flight-log-disk`:

```dts
/ {
    chosen {
        auxspace,flight-log-disk = &flight_log_disk;
    };

    flight_log_disk: flight-log-disk {
        compatible = "auxspaceev,flight-log-disk";
        disk-name = "MMC";
        offset-bytes = <0x2 0x00000000>;  /* skip first 8 GiB of card */
        size-bytes   = <0x1 0xF0000000>;  /* 7.75 GiB region */
    };
};
```

Both values are 64-bit and written as two 32-bit cells, `<HI LO>`.
`size-bytes` is optional: without it, the region extends to the end of
the disk.

Both `offset-bytes` and `size-bytes` must be whole multiples of the
disk's logical sector size (queried at runtime via
`DISK_IOCTL_GET_SECTOR_SIZE` — always 512 on SD/MMC), and
`size-bytes` must additionally be a whole multiple of
`CONFIG_DATA_LOGGER_BIN_FRAME_SIZE`. The application is responsible for ensuring any
filesystem on the same card does not overlap this range.

#### Auto-formatting the companion FAT volume

`CONFIG_DATA_LOGGER_DISK_AUTO_MKFS` enables a guarded boot-time
`fs_mkfs()` of the FAT volume that shares the SD card with the raw
flight-log region. After Zephyr's fstab has tried to automount the
volume, the first sector of the flight-log raw region is read and
tested for the `AURORA_BIN_FRAME_MAGIC`:

- If a flight frame is present **and** the FAT volume can be mounted and
  written to, the card is left untouched.
- If a flight frame is present, but the FAT volume is corrupt, cannot be
  mounted or is read-only, **the FAT volume is formatted**. Its files are
  lost, but the raw flight log is kept.
- If there is no flight frame, the FAT volume is always formatted, even if
  it was healthy.

Formatting writes a new MBR with one FAT partition that ends at
`offset-bytes`, so it cannot reach the raw flight-log region behind it.
The volume is unmounted first (if fstab automounted it) and mounted again
afterwards.

If the disk cannot be initialised, its size cannot be read, the raw region
is misaligned or does not fit on the card, or its first sector cannot be
read, the card is left untouched. The flight log then stays offline, which
**prevents arming** until the problem is fixed and the board is rebooted.

Requires the DT chosen `auxspace,ffs` to point at the `zephyr,fstab,fatfs`
entry whose disk-name matches the flight-log-disk node.

```{warning}
Turning this option off does not rule out formatting.
`CONFIG_FS_FATFS_MOUNT_MKFS`, which Zephyr enables by default, also formats a
volume when mounting it finds no supported file system. This applies to the
`FS` backend as well, and includes exFAT cards unless
`CONFIG_FS_FATFS_EXFAT` is enabled.
```

The guard is exercised by the `aurora.lib.data.disk_auto_mkfs` ztest suites
under `aurora/tests/lib/data_disk_auto_mkfs`. They run on `native_sim`
against a RAM disk:

- `disk_auto_mkfs_blank` boots from a blank RAM disk, lets the
  `SYS_INIT` hook reformat and remount the FAT volume, and asserts
  that ordinary file I/O round-trips correctly.
- `disk_auto_mkfs_preserve` seeds the configured raw-region offset
  with `AURORA_BIN_FRAME_MAGIC`, re-invokes the auto-format entry
  point to mimic a reboot from a populated card, and asserts that the
  magic survives the call and the FAT volume remains mounted.
- `disk_auto_mkfs_corrupt` covers a corrupt FAT volume next to recorded
  flight data: the volume is rebuilt and the raw region is kept.

#### Writing

The disk writer is purely **linear** from the configured offset — the
region is sized for many minutes of flight, so circular wrap is not
used. {c:enumerator}`DLE_BOOST` is recorded but does not freeze a
ring.

Producer records are memcpy'd into a contiguous in-RAM ring of
`CONFIG_DATA_LOGGER_BIN_RING_FRAMES` slots (must be a power of two;
effective capacity is `RING_FRAMES - 1` committed frames since one
slot is always reserved for the producer). The writer thread coalesces
up to `CONFIG_DATA_LOGGER_BIN_MAX_BATCH_FRAMES` contiguous committed
frames into a single `disk_access_write()` call to amortise SD-stack
overhead and play to the card's preference for multi-block transfers.
At the default 16 slots × 4 KiB frames the ring buffers ~64 KiB of
telemetry, enough to ride out an SD card's 100+ ms internal
garbage-collection stall before the producer back-pressures.

### Filesystem Backend (linear, append)

Writes the flight log to `<name>_N.bin` in `CONFIG_DATA_LOGGER_BASE_PATH`. On
AUX-Core and µMeter, this is `/MMC:/DATA/flight_N.bin`. No raw region is
needed, and the devicetree chosen `auxspace,flight-log-disk` is not used.

Every committed frame is already part of a normal file. If the board stops
unexpectedly, you can therefore take the log straight from the card, without
a conversion:

- A full frame is written as soon as the next record no longer fits into it.
- `sensor_board` also flushes the log about once per second. The logger
  flushes it on {c:enumerator}`DLE_BOOST`, {c:enumerator}`DLE_LANDED` and when
  it is closed. A flush writes the current frame even if it is not full, and
  then syncs the file.
- There is no ring and no extra writer thread. A write error stops further
  records from being stored until the log is opened again.

Each boot session uses one file:

- Arming again appends to the same file, also after a watchdog or fatal-error
  reset. A flight that was interrupted by a reset is **not** recorded any
  further.
- A power-on, reset pin, brownout or debugger reset starts the next file.
- A file that ends in the middle of a frame is cut back to its last whole
  frame when it is opened again.

Once all file numbers up to `CONFIG_DATA_LOGGER_MAX_FILES` are taken, new
sessions are appended to the file with the highest number.

`CONFIG_DATA_LOGGER_CONVERT` is off by default with this backend. Decode the
log on your computer with [`binlog.py`](/tools/binlog.md) instead. If you
enable the conversion, it reads the file of the current session.
`CONFIG_DATA_LOGGER_BIN_FS_PATH` is only used if nothing has been logged since
boot.

(sm-audit)=

### State Machine Audit

The state machine's transitions and events are part of the flight log, so
one file holds the whole flight. Two things are recorded:

- **Audit records.** Every transition and event is a record of type
  {c:enumerator}`AURORA_DATA_SM_AUDIT` whose payload,
  {c:struct}`aurora_bin_sm_audit`, holds the kind, the states, the event id
  and a sequence number. It also holds the absolute time in ns, because
  some audit records are older than the frame they are stored in (see below).
- **The state of every record.** {c:func}`log_enqueue` stamps each
  datapoint with the state the last audit entry left (`flags` bit
  `AURORA_BIN_REC_FLAG_SM_STATE` and `sm_state`). Every measurement
  therefore says which flight phase it belongs to, even if the audit
  record of that transition was overwritten by the flash ring or dropped.

Both use bytes that format version 2 left reserved and zeroed, so the
version did not change. Logs written before have no state and no audit
records.

The state machine hands each entry to {c:func}`data_logger_sm_audit`. The
log only opens at arming, so entries wait in a queue of
`CONFIG_DATA_LOGGER_SM_AUDIT_BACKLOG` entries (default 32) until a log is
live. The logger thread writes them before the next datapoint, so a log
starts with the entries from before arming (boot, interlock, the arming
transition itself) at the times they happened. If the queue fills up
before arming, the oldest entry is dropped, and the gap in the sequence
numbers shows it. An entry that arrives while the log is closing stays
queued for the next log. Entries from a boot that never arms are not
written anywhere: the `state_machine audit` shell command still shows the
last ones from RAM.

States and events are stored as numbers. The text formatters ask the
weak hooks {c:func}`data_logger_sm_state_name` and
{c:func}`data_logger_sm_event_name` for names, which the state machine
library provides. Event ids index `SM_EVENT_LIST` in
`include/aurora/lib/state/audit.h`, which is append-only.

A converted CSV ends like this:

```
timestamp_ns,…,vbat_voltage,state,event
1283600000,…,,IDLE,"state machine initialized"
266164900000,…,,IDLE,"RBF removed"
266172700000,…,,IDLE=>ARMED,"attitude calibration complete, arming"
266196800000,…,,ARMED,
429749500000,…,,ARMED=>BOOST,"orientation, altitude and timing threshold reached"
429749500210,…,7.910000,BOOST,
```

Per-record state costs no storage and very little CPU. Measured on
`qemu_x86` with instruction counting, before and after:

| Path | Before | After |
| --- | --- | --- |
| {c:func}`log_enqueue` (about 590 calls/s in flight) | 155 instr | 183 instr |
| `data_logger_write` (bin) | 1586 instr | 1599 instr |
| {c:func}`data_logger_sm_audit` (about 20 per flight) | — | 222 instr |
| Conversion to CSV, per record | 4521 instr | 4771 instr |

On a 240 MHz ESP32-S3 the extra stamping is below 0.01 % of the CPU.

### Common Behaviour

With the flash and disk backends, if the producer cannot get a free buffer/slot within
`CONFIG_DATA_LOGGER_BIN_PRODUCER_TIMEOUT_MS` it drops records and
sets a sticky error on the logger context.

Only one binary logger instance can be live at a time;
{c:func}`data_logger_init` rejects a second concurrent open of the bin
formatter.

### Per-Flight Framing

Every frame header carries a `flight_id` (the high-resolution uptime
clock at the moment the logger was opened) and a monotonic `seq`
starting at 0. The converter walks frames from offset 0 and stops at
the first frame whose magic is invalid (== unwritten storage) **or**
whose `flight_id` differs from the first frame's — that is how the
boundary between the current flight and any leftover data from a
previous flight is detected. The raw storage regions are **not** erased
between flights; old data is simply ignored.

The filesystem backend is different: when it appends to a file, it keeps
the `flight_id` and continues the `seq` of that file, so everything in it
stays one readable log.

### Lifecycle Events

The upstream application drives flight transitions into the formatter
via {c:func}`data_logger_event`:

- {c:enumerator}`DLE_BOOST` — boost detected. The flash backend
  freezes its ring forward from this point; the disk backend records
  the event without behavioural change; the filesystem backend flushes
  the log.
- {c:enumerator}`DLE_LANDED` — landed. The upstream caller keeps the
  logger open for `CONFIG_DATA_LOGGER_BIN_POST_LANDED_PAD_MS` to
  capture post-landed telemetry, then closes it.

Combined with pre-boost data already captured by the circular ring on
the flash backend, the converted log spans roughly
[BOOST minus whatever pre-boost padding fits in the ring,
LANDED + post-landed pad].

### Post-Flight Conversion

With `CONFIG_DATA_LOGGER_CONVERT`, {c:func}`data_logger_convert` replays the
binary log through any text formatter after landing. The flash and disk
backends need this to make the log readable as a file. For the filesystem
backend, it is optional and off by default:

```c
/* Convert the on-storage log to CSV on the filesystem. */
data_logger_convert(&data_logger_csv_formatter, "/data/flight.csv");
```

The binary log is left intact. Conversion must not run
concurrently with active logging.

(arming-during-conv)=
#### Arming During a Conversion

If the conversion is enabled, `sensor_board` runs it in a dedicated converter
thread, woken by {c:func}`data_logger_convert_request` whenever a flight
log is closed (entry to `IDLE`, `LANDED` or `ERROR`). It can occupy the
card for minutes, and the state machine re-arms automatically a few
seconds after every disarm — comfortably inside that window.

{c:func}`data_logger_convert_busy` reports the whole window, from the
request rather than from the point the (lower-priority) converter thread
is first scheduled. The application feeds it into `sm_inputs.log_busy`,
which makes `IDLE` *wait* for the recorder instead of arming on top of a
log that is being read:

```c
inputs.log_ready = log_flight_log_online();  /* offline => ERROR */
inputs.log_busy  = log_flight_log_busy();    /* busy    => wait  */
```

The distinction matters: a low `log_ready` is a failure the operator has
to acknowledge, while `log_busy` clears by itself and arming resumes on
its own once it does. `state_machine status` prints both.

With `CONFIG_AURORA_NOTIFY`, the converter raises
{c:func}`notify_convert_start` / {c:func}`notify_convert_complete` around
the run, so the wait is audible rather than looking like a hung board
(see [Notification library](notify.md)).

## Example Usage

```c
static struct data_logger logger;

data_logger_init(&logger, "flight", &data_logger_bin_formatter);
data_logger_set_default(&logger);
data_logger_start(&logger);

struct datapoint dp = {
    .timestamp_ns = k_ticks_to_ns_floor64(k_uptime_ticks()),
    .type         = AURORA_DATA_BARO,
    .channel_count = 2,
    .channels = {
        { .val1 = 23, .val2 = 500000 },  /* temperature: 23.5 °C */
        { .val1 = 101325, .val2 = 0 },   /* pressure: 101325 Pa  */
    },
};

data_logger_log(&dp);                          /* default logger  */
data_logger_event(&logger, DLE_BOOST);         /* state-machine   */
/* ... */
data_logger_event(&logger, DLE_LANDED);
data_logger_flush(&logger);
data_logger_close(&logger);
```

## Shell Commands

Enabling `CONFIG_DATA_LOGGER_SHELL` registers the `data_logger`
command group. All commands operate on loggers registered through
{c:func}`data_logger_init` logger names tab-complete.

| Command | Description |
| --- | --- |
| `data_logger list` | List every registered logger with its formatter and current state (`running`, `stopped` or `closed`). |
| `data_logger start <name>` | Start a logger. Writes the formatter header if applicable. |
| `data_logger stop <name>` | Stop a logger. Subsequent writes are dropped until restarted. |
| `data_logger status <name>` | Show the state of a single logger. |
| `data_logger flush <name>` | Flush buffered data to the backing storage. |

## API Reference

```{doxygengroup} lib_data_logger
   :content-only:
```
