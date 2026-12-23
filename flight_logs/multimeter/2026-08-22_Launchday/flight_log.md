# MULTIMETER Launch Day 2026-08-22

## Info

- AURORA Version: `0.5.2`
- Board: `esp32s3-micrometer/esp32s3/procpu`

## Plot command

The flights were recorded as raw binary logs (`DATA/flight_<n>.bin`).
`flight_log_gui.py` opens them directly and matches them with the state audits:

```bash
# Replace DATA_I with DATA_II, DATA_III or DATA_IV for the other flights
python3 tools/flight_log_gui.py flight_logs/multimeter/2026-08-22_Launchday/DATA_I
```

## Flight Protocol

Five flights are recorded in `DATA_I` to `DATA_IV`, one directory per SD card.
The numbering follows the directories, not the launch order:

| Flight   | Flight log                  | System log          | State audit              |
|----------|-----------------------------|---------------------|--------------------------|
| Flight 1 | `DATA_I/DATA/flight_0.bin`   | `DATA_I/LOGS/LOG.0017`   | `DATA_I/STATE/AUDIT.18`   |
| Flight 2 | `DATA_II/DATA/flight_0.bin`  | `DATA_II/LOGS/LOG.0008`  | `DATA_II/STATE/AUDIT.8`   |
| Flight 3 | `DATA_II/DATA/flight_1.bin`  | `DATA_II/LOGS/LOG.0017`  | `DATA_II/STATE/AUDIT.17`  |
| Flight 4 | `DATA_III/DATA/flight_0.bin` | `DATA_III/LOGS/LOG.0024` | `DATA_III/STATE/AUDIT.24` |
| Flight 5 | `DATA_IV/DATA/flight_0.bin`  | `DATA_IV/LOGS/LOG.0007`  | `DATA_IV/state/AUDIT.8`   |

- Flight 1
  - apogee at ~470 m, followed by a steady descent at ~4 m/s
  - state machine went from `APOGEE` to `ERROR` instead of `MAIN`
  - second pyro channel never fired
- Flight 2
  - state machine didn't go past `ARMED`, no pyro fired
  - barometer data is unusable
  - recording stops ~21 seconds after ignition
- Flight 3
  - apogee at ~137 m, followed by a steady descent at ~4 m/s
  - state machine cycled as expected
- Flight 4
  - state machine detected `BOOST`
  - recording stops ~1.5 seconds after ignition, with the motor still burning
- Flight 5
  - pyros fired too early, right after `BURNOUT`
  - state machine reached `LANDED` while the rocket was still moving
  - barometer data is unusable

## Results

### Flight 1

````{warning}
The `APOGEE` timeout (20 seconds) expired before the rocket had descended to
the `MAIN` altitude. The state machine reported `APOGEE_TIMEOUT`, returned to
`IDLE` and disarmed both pyro channels at ~390 m. The recording ends there, so
the landing is missing.
````

```{image} ./DATA_I/plots/flight_0_light.png
:alt: flight1_light.png
:class: only-light
```

```{image} ./DATA_I/plots/flight_0_dark.png
:alt: flight1_dark.png
:class: only-dark
```

### Flight 2

````{warning}
The barometer drifted on the pad and barely reacted to the launch. The altitude
threshold for `BOOST` was therefore never reached, although the accelerometer
shows a clear ignition.
The `BOOST` marker in the plot was recovered from the acceleration data.
There is currently no explanation on why the recording stops.
````

```{image} ./DATA_II/plots/flight_0_light.png
:alt: flight2_light.png
:class: only-light
```

```{image} ./DATA_II/plots/flight_0_dark.png
:alt: flight2_dark.png
:class: only-dark
```

### Flight 3

```{image} ./DATA_II/plots/flight_1_light.png
:alt: flight3_light.png
:class: only-light
```

```{image} ./DATA_II/plots/flight_1_dark.png
:alt: flight3_dark.png
:class: only-dark
```

### Flight 4

````{warning}
Flight log, system log and state audit all end during `BOOST`, and the next
boot reports a power-on reset. The battery voltage was stable at ~8.0 V until
the end. There is currently no explanation on why the recording stops.
````

```{image} ./DATA_III/plots/flight_0_light.png
:alt: flight4_light.png
:class: only-light
```

```{image} ./DATA_III/plots/flight_0_dark.png
:alt: flight4_dark.png
:class: only-dark
```

### Flight 5

````{warning}
The barometer read ~91 kPa on the pad, while the other boards measured
~97 kPa, and did not follow the ascent. With this altitude data, `APOGEE` was
detected less than 0.1 seconds after `BURNOUT` and both pyro channels fired
~4 seconds after ignition. The altitude and velocity graphs do not show the
real trajectory.
````

```{image} ./DATA_IV/plots/flight_0_light.png
:alt: flight5_light.png
:class: only-light
```

```{image} ./DATA_IV/plots/flight_0_dark.png
:alt: flight5_dark.png
:class: only-dark
```
