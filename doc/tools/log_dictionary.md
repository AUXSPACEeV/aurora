# Decoding dictionary logs

**Source:** Zephyr's
[`scripts/logging/dictionary/log_parser.py`](https://github.com/zephyrproject-rtos/zephyr/tree/main/scripts/logging/dictionary)
(part of the west-managed Zephyr tree, not of `aurora/tools`)

With `CONFIG_LOG_BACKEND_FS_OUTPUT_DICTIONARY=y`, the file log backend does
not write text to `/MMC:/LOGS/LOG.NNNN`. It writes binary records that hold
only the address of each format string and the raw arguments. The strings
themselves stay in the firmware image. This makes log files a lot smaller
and logging cheaper on the target, but a log file can only be read on the
host, together with the dictionary database of the exact build that wrote
it.

It is enabled on every board that has MCUmgr, since those are the boards
whose logs are downloaded over the cable:

| Board | Log files | Board config |
|---|---|---|
| micrometer (all revisions) | `/MMC:/LOGS/LOG.NNNN` | `sensor_board/boards/micrometer_esp32s3_procpu.conf` |
| core65 | `/MMC:/LOGS/LOG.NNNN` | `sensor_board/boards/core65_esp32s3_procpu.conf` |
| native_sim | `/RAM:/logs/log.NNNN` | `sensor_board/boards/native_sim.conf`, see [native_sim](#native_sim) |

Only the files are affected. The console stays in text mode (the UART
backend on the hardware, the stdout backend on native_sim).

## Usage

Get the log file, either from the SD card or over USB with
[`aurora_logs.py`](aurora_logs.md):

```sh
python3 tools/aurora_logs.py -p /dev/ttyACM1 get /MMC:/LOGS/LOG.0030
```

Decode it with the database from the build directory. Run this from `aurora/`:

```sh
python3 ../zephyr/scripts/logging/dictionary/log_parser.py \
    build/sensor_board/zephyr/log_dictionary.json LOG.0030
```

The output goes to stdout:

```text
[         6] <inf> LSM6DSO: Initialize device lsm6dso32@6b
*** Booting AURORA 41d10b597304 ***
[      1027] <inf> main: Auxspace AURORA 1.1.0
[      1032] <inf> baro: Seeded ref pressure at 95.351843 kPa
I (BLE_INIT): BT controller compile version [51d9dfd]
[      1560] <inf> pad_link: advertising as AURORA-Rocket
```

- **Timestamps** are milliseconds since boot. `CONFIG_LOG_TIMESTAMP_USE_REALTIME`
  sets the log clock to 1 kHz, and nothing sets the real-time clock, so it
  counts from boot. The parser prints the raw value; `1027` is
  `00:00:01.027` in a text log.
- **Thread names** (`[  0 main]` in text logs) are not part of the
  dictionary format and are missing.
- **Raw output** that does not go through the logging subsystem, such as
  the ESP-IDF Bluetooth controller's `I (BLE_INIT): ...` lines, is stored as
  plain text and printed as is.
- **Other options:** `--debug` prints details for every record. `--hex` and
  `--rawhex` are for logs captured as hex strings, for example from a
  console. They are not needed for files from the SD card.

## The database must match the build

`log_dictionary.json` is generated with every build, next to `zephyr.elf`.
A database is only valid for the exact image it was generated from. Any
code or config change moves the strings to other addresses.

**The parser does not check whether the database belongs to the log.** With
a database from another build, it looks up strings at the wrong addresses.
You may get wrong messages that still look plausible, broken arguments, or a
parse error part of the way through.

Neither the database nor the log identifies the build:

- The database's `build_id` field, like the hash in
  `*** Booting AURORA <hash> ***`, is `BUILD_VERSION`: the commit of the
  **Zephyr** tree, not of aurora. Every aurora build on the same Zephyr
  revision has the same ID, and uncommitted changes do not show up in it.
- The banner is a dictionary string as well. The decoded banner shows
  whatever the database you passed contains, not what the board printed.

So:

- Decode a log with the database of the firmware that was running when it
  was written. Compare the build time of `log_dictionary.json` with the
  time of the file on the card.
- If you will still want to read logs from the current firmware, copy
  `log_dictionary.json` before you rebuild, and name the copy after the
  aurora commit and the date, e.g.
  `log_dictionary-8ffd346a9af5-20261218.json`. Every rebuild overwrites
  the file in `build/`, and logs written with the old firmware can no
  longer be decoded.

### Released firmware and CI builds

For firmware that was not built locally, the database comes with the
binaries:

- **Releases:** `<board>.tar.xz` contains `<board>.log_dictionary.json`, e.g.
  `micrometer_v2.log_dictionary.json` in `micrometer_v2.tar.xz`.
- **CI builds:** the `twister-artifacts-*` artifact of the CI workflow
  contains a `log_dictionary.json` next to each `zephyr.elf`. GitHub deletes
  these artifacts after a while, so save the database if you keep using the
  firmware.

Only boards with dictionary logging have the file. Use the database from the
same archive as the flashed binary: a local build of the same tag may differ.
For native_sim, the database in both places is already the correct one, made
from `zephyr.exe`.

## Partial files

The format has no sync markers. The parser starts at the first byte and
reads one record after another.

- **A file cut off at the end** (power loss, card pulled while writing)
  decodes up to the last complete record. The parser then reports
  `ERROR: Not all data was parsed, N bytes left unparsed`. The earlier
  output is still valid.
- **A file that does not start at a record boundary decodes to nothing.**
  This is why `aurora_logs.py get --tail` is of no use for dictionary logs:
  the tail starts in the middle of a record. Download the whole file. These
  logs are small, a full boot is about 1 KiB.
- Text logs from before the switch to dictionary output are plain text.
  Read them directly; the parser fails on them with
  `Unknown message type`.

(native_sim)=
## native_sim

On native_sim, `build/zephyr/log_dictionary.json` is **wrong**. The build
generates it from `zephyr.elf`, which native_sim only uses as an
intermediate object. The native simulator links it again into `zephyr.exe`,
and the strings end up at other addresses. Decoded with that database,
every line reads `<err> unknown<0:6>: <string@0x5462f0>`.

Generate the database from `zephyr.exe` instead:

```sh
python3 ../zephyr/scripts/logging/dictionary/database_gen.py \
    --json log_dictionary_exe.json build/zephyr/zephyr.exe
python3 ../zephyr/scripts/logging/dictionary/log_parser.py \
    log_dictionary_exe.json log.0000
```

To get the file out of the RAM disk, dump it over the shell console with
[`sim_fetch.py`](sim_fetch.md), e.g. `--fetch /RAM:/logs/log.0000 log.0000`.
