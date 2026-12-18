# aurora_logs.py

**Source:** [`tools/aurora_logs.py`](https://github.com/AUXSPACEeV/aurora/blob/main/tools/aurora_logs.py)

Lists and downloads the flight computer's log files over the USB cable,
without taking out the SD card. It talks SMP (MCUmgr) on the shell port,
through the `files` command and MCUmgr's file group described in
{ref}`the MCUmgr docs <mgmt>`.

The device only answers while the vehicle is on the ground (`IDLE` or
landed). It serves read-only access to the log directories; nothing on
the card can be changed this way.

## Usage

```sh
# The exposed log directories, then the files of one of them
python3 tools/aurora_logs.py -p /dev/ttyACM1 ls
python3 tools/aurora_logs.py -p /dev/ttyACM1 ls /MMC:/DATA

# Time span of a binary flight log
python3 tools/aurora_logs.py -p /dev/ttyACM1 info /MMC:/DATA/flight_3.bin

# Download a whole file; run it again to resume after an interruption
python3 tools/aurora_logs.py -p /dev/ttyACM1 get /MMC:/DATA/flight_3.bin

# Only part of a large file
python3 tools/aurora_logs.py -p /dev/ttyACM1 get /MMC:/DATA/flight_3.bin --last 5m
python3 tools/aurora_logs.py -p /dev/ttyACM1 get /MMC:/DATA/flight_3.bin --from 1200s --to 1500s
python3 tools/aurora_logs.py -p /dev/ttyACM1 get /MMC:/LOGS/LOG.0004 --tail 200k
```

`-o FILE` names the local file (default: the remote name). Decode a
downloaded flight log with [`binlog.py`](binlog.md); a time window is a
valid flight log of its own.

## What it does

- **Verification.** After every download, the device computes a CRC32 over
  the same byte range and the tool compares it with the local file.
- **Resume.** If the local file already holds the start of the remote one,
  `get` continues from there. Whether it really is the start is checked by
  a CRC32 of that prefix on the device; a mismatching file is downloaded
  again from the beginning. `--restart` skips the check.
- **Time windows.** A binary flight log consists of fixed-size frames
  (`CONFIG_DATA_LOGGER_BIN_FRAME_SIZE`, 4096 B by default, `--frame-size`
  otherwise), each starting with a header that holds the uptime at which
  it began. `--last`, `--from` and `--to` find the frames of a window by
  a binary search over those headers, which takes a few requests however
  long the file is, and download only those frames.
- **Tails.** `--tail SIZE` downloads the end of any file, for the text
  logs of the file log backend, which can grow to 100 MB. It does not work
  for dictionary logs (`CONFIG_LOG_BACKEND_FS_OUTPUT_DICTIONARY`, the
  default on every board with MCUmgr): the tail starts in the middle of a record and
  decodes to nothing. Download those whole and decode them as described
  in [Decoding dictionary logs](log_dictionary.md).

Times are uptimes in the log's own clock, as `info` shows them. A flight
log appends across watchdog and fatal-error resets, so the clock can run
backwards inside one file. `info` lists the stretches in which it only runs
forward. `--last` refers to the last of them; `--from`/`--to` to the latest
one that overlaps the window.

The search reads only a few frame headers, so it can miss a reset whose
restarted clock overlaps the old one (a reset seconds after boot, for
example). Every downloaded window is therefore checked against all of its
headers afterwards, and the tool warns if time runs backwards inside it or
it does not cover the requested times. The whole file is always correct.

## Speed

Measured on micrometer@2 with an 8 MiB log:

| Request | Time |
|---|---|
| One download chunk (1486 B) | 6 ms |
| Whole 8 MiB file | 41 s (~230 KiB/s) |
| `--last 60s` window (~1 MiB) | 4 s |
| `info` or locating a window in a 60 MB log | ~30 header reads |

These numbers need the interrupt-driven SMP send of the shell transport
(`CONFIG_MCUMGR_TRANSPORT_SHELL_TX_IRQ`). With Zephyr 4.5's stock shell
transport, which sends byte by byte, a chunk takes ~48 ms (~30 KiB/s).

## Requirements

`pyserial` and `cbor2`, both in `tools/requirements.txt`. The SMP client is
[`aurora_smp.py`](https://github.com/AUXSPACEeV/aurora/blob/main/tools/aurora_smp.py),
which other tools can import.
