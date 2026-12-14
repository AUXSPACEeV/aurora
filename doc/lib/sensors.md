# Sensors

The AURORA sensors library is merely an extension of the zephyr sensor driver
api with helper functions, different sampling methods and specific workflows.

## IMU

Interface for the inertial measurement unit (e.g. LSM6DSO32). Provides
orientation (pitch and roll) and acceleration data.

```{doxygengroup} lib_imu
   :content-only:
```

## Attitude

Gyro-integrated body-frame gravity tracker. Anchors the body-frame "up"
direction from a stationary accelerometer calibration window, then propagates the gravity vector through flight
using gyro measurements to project body-frame acceleration onto the
world vertical axis for the filter.

Mounting orientation is configured via the `CONFIG_IMU_UP_AXIS_*`
choice.

In `sensor_board`, the calibration **only runs in `SM_IDLE`** and has to finish
before the state machine can enter `SM_ARMED`:

- It needs at least `CONFIG_IMU_CALIBRATION_SAMPLES` samples (200 by default).
  It finishes once the gyroscope bias has settled, or after five times that
  many samples at the latest.
- Every restart discards all samples collected so far, so the limit above only
  counts samples since the last restart.
- It restarts if the board turns faster than
  `CONFIG_IMU_CALIBRATION_RESTART_DEVIATION_DEG` (5 by default) in degrees per
  second. The same value in degrees limits how far the board may tilt, both
  from where the calibration started and from the configured "up" axis. The
  calibration therefore never finishes while that axis is more than 5° away
  from vertical.
- Returning to `SM_IDLE` from another state starts a new calibration.

```{doxygengroup} lib_attitude
   :content-only:
```

## Barometer

Interface for the barometric pressure sensor. Can compute altitude estimates
from pressure readings.

```{doxygengroup} lib_baro
   :content-only:
```

## Battery Voltage

Publishes battery voltage samples from the `auxspace,vbat` chosen node on
`vbat_data_chan` (`CONFIG_VBAT`, on by default when the node is enabled).
The application decides when to sample; the sensor_board samples every
500 ms from the flight loop. Readers in other threads, such as the
{ref}`MCUmgr sensors command <mgmt>`, subscribe to the channel instead of
touching the ADC.

```{doxygengroup} lib_vbat
   :content-only:
```
