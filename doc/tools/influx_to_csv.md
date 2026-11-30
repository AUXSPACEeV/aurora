# influx_to_csv.py

**Source:** [`tools/influx_to_csv.py`](https://github.com/AUXSPACEeV/aurora/blob/main/tools/influx_to_csv.py)

Convert InfluxDB line protocol telemetry to CSV.

## What it does

The data logger can convert a flight log to InfluxDB line protocol
(`CONFIG_DATA_LOGGER_CONVERT_INFLUX`, see {doc}`/lib/data`). Each line holds
one measurement:

```
telemetry,type=<T> field1=v1,field2=v2 <ts_ns>
```

`influx_to_csv.py` sorts the measurements by time and groups them. A group
contains all measurements within `--window-ns` of its first one and becomes
one CSV row, so a row holds one snapshot of all sensors.

- `timestamp_ns` is the timestamp of the first measurement in the group.
- All other columns are named `<type>_<field>`, e.g. `accel_x`.
- Missing values are left empty. If a group contains the same field more than
  once, the latest value is used.
- Lines with a duplicate tag, which are a sign of an interrupted write, are
  skipped with a warning on stderr. Empty lines, comments and other lines that
  cannot be parsed are skipped without one.

To read a binary `.bin` log, use [`binlog.py`](binlog.md) instead.

## Usage

```
python3 tools/influx_to_csv.py INPUT [-o OUTPUT] [--window-ns NS]
```

- `INPUT` — InfluxDB line protocol file, or `-` for stdin.
- `-o`, `--output` — CSV file to write. Defaults to stdout.
- `--window-ns` — length of a group in nanoseconds. Defaults to `1000000`
  (1 ms).

Example:

```bash
python3 tools/influx_to_csv.py flight.influx -o flight.csv
```

## Requirements

- Python 3.10+. No additional packages are needed.
