# Tools

The [`aurora/tools`](https://github.com/AUXSPACEeV/aurora/tree/main/tools)
directory collects standalone Python scripts used during development, testing
and log analysis. They are not part of the firmware build and are invoked
directly with `python3`.

All scripts share the same copyright header and SPDX identifier as the rest
of the repository and target Python 3.10+.

```{note}
Pip requirements are installed via `pip install -r tools/requirements.txt`
```

```{toctree}
:maxdepth: 1

aurora_logs
aurora_update
binlog
flight_log_gui
gen_flight_replay
influx_to_csv
log_dictionary
pad_link_central_example
plot_flight_data
rec_zephyr
sim_fetch
sim_flight_kalman
sweep_apogee
sync_defconfig
```

## Overview

| Script | Purpose |
|---|---|
| [`aurora_logs.py`](aurora_logs.md) | List and download the log files over the USB cable (SMP), whole, resumed or as a time window, CRC-checked. |
| [`aurora_update.py`](aurora_update.md) | Firmware update over the USB cable (SMP): upload, test, confirm, go back; checks the board ID of an image file. |
| [`binlog.py`](binlog.md) | Decode the data logger's binary flight logs on the host — no on-target CSV/Influx conversion pass needed. |
| [`flight_log_gui.py`](flight_log_gui.md) | Desktop viewer for recorded flights — open a `.bin`, a `DATA` directory or a whole SD card and browse the graphs. |
| [`gen_flight_replay.py`](gen_flight_replay.md) | Convert a recorded `flights.csv` into a generated C source file consumed by the replay sample source in `lib/sensor`. |
| [`influx_to_csv.py`](influx_to_csv.md) | Convert InfluxDB line protocol telemetry to CSV, with one sensor snapshot per row. |
| [`log_parser.py`](log_dictionary.md) (Zephyr) | Decode the binary dictionary logs that the boards with MCUmgr (micrometer, core65, native_sim) write, using the `log_dictionary.json` of the matching build. |
| [`pad_link_central_example.py`](pad_link_central_example.md) | Reference BLE central for the pad-link library — scans, connects, and prints SM state and computed kinematics from a rocket. |
| [`plot_flight_data.py`](plot_flight_data.md) | Plot recorded or simulated flight data — standalone CLI for telemetry logs, importable plotting module for `sim_flight_kalman`. |
| [`rec_zephyr.py`](rec_zephyr.md) | MicroPython ground-station receiver for HC-12 telemetry — runs on a Raspberry Pi Pico and prints decoded state-machine frames to the REPL. |
| [`sim_fetch.py`](sim_fetch.md) | Pull files out of a running `native_sim` Zephyr instance via the shell console. |
| [`sim_flight_kalman.py`](sim_flight_kalman.md) | Run a synthetic flight through a Python mirror of the AURORA Kalman filter and attitude tracker. |
| [`sweep_apogee.py`](sweep_apogee.md) | Grid-search Kalman filter tuning parameters against recorded flights. |
| [`sync_defconfig.py`](sync_defconfig.md) | Merge a minimal config saved by menuconfig into a board-specific `.conf`. |
