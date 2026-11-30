# Input Filtering

AURORA is built to use different filter techniques for apogee detection,
controlled by `CONFIG_FILTER_TYPE`.

## Kalman Filter

One implementation uses a 2-state Kalman filter with vertical
acceleration as a control input
(guarded by `CONFIG_FILTER` and `CONFIG_FILTER_KALMAN`).
The filter tracks a two-element state vector, consisting of altitude and
vertical velocity, and is fed barometric altitude measurements that the baro
library converts from pressure via the ISA hypsometric formula.

On every state-machine tick the filter runs a predict/update cycle:

- The predict step propagates altitude and velocity forward using the
  world-frame vertical acceleration as a control input
  ($B = [\tfrac{1}{2} \Delta t^2,\; \Delta t]^\top$) while
  growing the covariance by a process-noise term scaled with
  $\Delta t$. If $\Delta t$ is longer than 1 s, the predict
  step is **skipped** to prevent filter blow-up.
- The update step corrects the state with the latest barometric
  altitude reading through the standard Kalman gain. A
  normalised-innovation-squared (NIS / Mahalanobis) gate of 25
  ($\approx 5\sigma$) rejects obvious sensor glitches; the gate
  is disabled for the first 30 updates (about 0.3 s at 100 Hz) to ride out
  the initial transient. After that, it is only active while the altitude
  variance is not larger than the measurement noise
  ($P_{00} \leq R$).

Apogee detection combines three criteria evaluated on every call to
`filter_detect_apogee()`:

- velocity estimate has gone non-positive,
- the running peak altitude is no longer being beaten (descent), and
- the last applied vertical acceleration sits inside a
  $\pm 20\,\mathrm{m/s^2}$ coast band, which rejects boost-phase
  kinematics.

All three must hold for `CONFIG_FILTER_APOGEE_DEBOUNCE_SAMPLES`
consecutive samples before apogee is latched and the
$\text{BURNOUT} \rightarrow \text{APOGEE}$ state transition is
reported. `filter_detect_apogee()` returns 1 **only once**, on the call
that detects apogee. After that, it returns 0 until `filter_init()` is
called again.

Three tunable noise parameters (altitude process noise Q_alt, velocity
process noise Q_vel, and measurement noise R) plus the debounce sample
count are exposed as Kconfig options, so they can be adjusted without
changing the filter source. The firmware still has to be rebuilt and flashed.

A Python simulation tool
([tools/sim_flight_kalman.py](https://github.com/AUXSPACEeV/aurora/blob/main/tools/sim_flight_kalman.py))
reproduces the same algorithm with a realistic flight profile and MS5607
sensor-noise model, allowing the filter to be tuned and validated offline before
flight. See {doc}`/tools/sim_flight_kalman` for usage and example output.
For plotting recorded telemetry from real flights — including a replay of
the NIS gate and the three-vote apogee detector against the logged streams
— see {doc}`/tools/plot_flight_data`.

The filter and its hypsometric pipeline are covered by a ztest suite under
[aurora/tests/lib/filter/](https://github.com/AUXSPACEeV/aurora/tree/main/tests/lib/filter).

### Configuration

Noise parameters are integer-scaled by 1000 in Kconfig.
The actual float value is `CONFIG_FILTER_*_MILLISCALE / 1000.0`.

| Option | Default | Description |
| --- | --- | --- |
| `CONFIG_FILTER_Q_ALT_MILLISCALE` | 100 | Process noise for altitude state (Q_alt). Increase if altitude estimate lags behind reality. |
| `CONFIG_FILTER_Q_VEL_MILLISCALE` | 500 | Process noise for velocity state (Q_vel). Increase for more aggressive response during boost. |
| `CONFIG_FILTER_R_MILLISCALE` | 4000 | Measurement noise variance (R). Higher values trust the barometer less. |
| `CONFIG_FILTER_APOGEE_DEBOUNCE_SAMPLES` | 3 | Consecutive `filter_detect_apogee()` calls for which all apogee criteria ($v \leq 0$, no new peak, coast-band acceleration) must hold before apogee is latched. Not milliscaled. |

## API-Reference

```{doxygengroup} lib_filter
   :content-only:
```
