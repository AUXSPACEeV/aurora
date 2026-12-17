# Sensor Board

**Source:** [`sensor_board`](https://github.com/AUXSPACEeV/aurora/tree/main/sensor_board)

The sensor board application is a simple flight computer for model rocketry.

AURORA is built to run on multiple interconnected PCBs that communicate over CAN
bus, i2c or other fieldbus technologies.
`sensor_board` manages the IMU and barometric sensor data, uses the flight state
machine, pyrotechnic ignition, hardware notification and data logging and is
designed to deploy a parachute when the model rocket reaches apogee.

## Operating the Board in the Field

This section walks through what actually happens on the launch site, from the
moment you flip the power switch to the moment you walk back from recovery.
It is written for the person standing next to the rocket, not for the firmware
developer. For the internals, see the sections further down.

### What the board is telling you

The board talks to you through two channels: a **buzzer** and one or more
**status LEDs**. There might be no screens on the launchrail, so it is worth
getting used to both before the first real flight. The two backends signal the
same flight states, so you can rely on whichever is more practical for the
conditions (LED in a noisy crowd, buzzer once the rocket is out of sight).

```{important}
µMeter and AUX-Core have both. The current `sensor_board_v2` configuration has
notifications turned off, so that board gives **no buzzer or LED signals**.
```

**Buzzer**, in broad strokes:

- **Boot sound**: short jingle the moment the board is powered on. If you
  don't hear it on µMeter or AUX-Core, something is wrong. **Never take
  silence as a sign that the board is off or disarmed.**
- **Calibration started beeps**: two short, low beeps once the board
  begins its stationary IMU calibration window (it runs in the background
  during ``IDLE``, so this normally follows shortly after the boot sound,
  as soon as the rocket is standing still). Same pitch as the completion
  tone below, so both read as "calibration"; the rhythm tells them apart
  (two short = started, one long = done). You only hear this **once per
  ``IDLE`` cycle**: if the board restarts its window because you bumped
  the rail, it does *not* beep again. Hearing it a second time means the
  board went back to ``IDLE`` (e.g. it disarmed).
- **Calibration complete tone**: a single confirmation tone once IMU bias calibration finishes (it runs in the background during ``IDLE``).
- **Arming beep**: a shorter, higher beep as the board moves into ``ARMED``.
  On a board with pyros, this is your "pyros are now live" cue. If the arming
  condition is already met, it follows right after the calibration tone.
- **Landed song**: a longer tune that loops after touchdown. Reinstalling the
  pin on µMeter rev. 2 stops it; all other boards have to be powered off. This
  is your recovery beacon and shall help
  you find the rocket in a corn-field or a difficult place.

**Status LED**, in broad strokes:

- **Boot flash**: solid ON for half a second, then off. Pairs with the boot
  jingle and confirms the board has come up. **The LED then stays dark**,
  because the first ``IDLE`` state after boot has no pattern of its own.
- **Calibration complete**: a single, very short flash (50 ms), then off.
- **IDLE**: short, sparse pulses (about twice a second), but only when the
  board **returns** to ``IDLE``, e.g. after disarming. They stop once the next
  calibration is complete. The pyro channels are disarmed, but **their
  capacitors can still be charged**.
- **ARMED**: even, steady blink (long ON time, unlike the sparse ``IDLE``
  pulse). Calibration is done and pyros are live. If you see this from the
  launchpad walk-back, the board is ready.
- **In-flight (BOOST through REDUNDANT)**: LED stays dark. This is
  intentional. It saves battery and avoids optical noise during flight.
- **LANDED**: long pulses (mostly ON, brief OFF). Pairs with the landed song
  as a visual recovery beacon.
- **ERROR**: solid ON without blinking. The board refuses to arm because the
  flight log is offline, and the buzzer repeats its error beeps.

```{tip}
The full pattern tables are in {ref}`buzzer-patterns` and
{ref}`led-patterns`.
```

```{warning}
**A dark LED does not mean that the board is off or disarmed.** It is dark
after boot, after calibration and during the flight.
```

### How your board arms

Boards arm in different ways, so check yours **before** you power it on. The
modes are explained in {ref}`Arming <arming>`.

| Board | What arms it | How to disarm it before liftoff | Pyros in the current configuration |
|---|---|---|---|
| µMeter rev. 2 | Pulling the remove-before-flight pin | Reinstall the pin | **On** |
| µMeter rev. 1 | **Pressing and releasing the BOOT button** | Hold the button down or turn off the power. **Releasing the button arms it again.** | **On** |
| AUX-Core | **Powering it on** | Turn off its power | Off |
| `sensor_board_v2` | Raising it to at least `ARM_ANGLE` (85° by default) | Lay it below `DISARM_ANGLE` (30° by default), or turn off the power | Off |

On top of that, every board waits for a working flight log and a finished
calibration before it enters ``ARMED``.

```{danger}
**Do not connect igniters to AUX-Core or `sensor_board_v2`.** Their current
configurations do not control any pyros, and the steps for igniters below do
**not** apply to them:

- **AUX-Core** has no powered but disarmed state. It enters ``ARMED`` on its
  own once the log is ready and the calibration has finished.
- **`sensor_board_v2`** has no separate arm switch. Once the log is ready and
  the calibration has finished, raising it is enough to arm it.

Before pyros are enabled on one of these boards, a separate procedure for
connecting the igniters has to be defined and tested without live charges.
```

```{danger}
**Do not connect igniters to µMeter rev. 1 using this guide either.** It has
no pin that locks it in the safe state, and releasing the BOOT button arms it.
```

```{danger}
**Disarmed does not mean discharged.** On µMeter, disarming and `pyro secure`
stop charging (if **both** channels are disarmed), but neither discharges the
capacitor. Treat it as charged until you have measured that it is not. See
{ref}`Securing a channel <pyro-secure>`.
```

### Step-by-step commissioning

The following sequence assumes a board that has already been built and
flashed, with a charged battery and a µSD-card installed. Check the board's own
page under {doc}`/boards/index` for the physical detail, and always follow your
range's safety procedure.

Steps marked **µMeter rev. 2** only apply to that board. Skip them on all
others.

1. **Pre-flight check on the bench.** Battery charged, µSD-card inserted, **no
   igniters connected**. On µMeter rev. 2, install the remove-before-flight
   pin. Before going to the pad, turn off the power.
2. **Place the rocket on the launchrail.** Do this before powering on. The
   calibration only works if the board's configured "up" axis
   (`CONFIG_IMU_UP_AXIS_*`) is within 5° of vertical (the default of
   `CONFIG_IMU_CALIBRATION_RESTART_DEVIATION_DEG`). If you move the rocket
   after the calibration has finished, turn the power off and on again in its
   final position.
3. **Power on.** On µMeter rev. 2, check that the pin is still installed
   first. On boards with signals, you should hear the boot sound and see the
   LED light up for about half a second. The LED then goes dark. Once the
   rocket is standing still, the two short calibration-started beeps follow.

   **AUX-Core and `sensor_board_v2` can enter ``ARMED`` from here on without
   any further action.**
4. **Connect the igniters (µMeter rev. 2).** Only do this with the pin
   installed, the board in ``IDLE`` and the capacitor **measured** as
   discharged, following your range's safety procedure.
5. **Hold still.** Don't bump the rail, don't walk into the rocket, don't
   re-aim. If the board detects motion during calibration, it discards the
   samples it has collected and starts again on its own. Calibration finishes
   early once the estimate stops improving, rather than always waiting for a
   fixed duration. A longer tone and a short LED flash tell you that it is
   done.
6. **Arm the board (µMeter rev. 2).** Pull the pin. If the calibration has
   already finished, the board enters ``ARMED`` right away. Otherwise, it does
   so as soon as the calibration is done. If the board was powered on without
   the pin, install the pin and pull it again.
7. **Wait for the arming beep.** On boards with signals, the arming beep and
   the even ``ARMED`` blink tell you that the board is waiting for liftoff. On
   µMeter, **the pyros are now live**. Clear the pad.
8. **Need to abort or re-aim?** Follow your range's safety procedure, then
   disarm the board as described in
   [How your board arms](#how-your-board-arms):

   - **µMeter rev. 2:** reinstall the pin. If the board was ``ARMED``, it
     returns to ``IDLE`` and calibrates again. The capacitor can still be
     charged.
   - **AUX-Core:** turn off its power. It arms again on its own after it has
     been powered on.
   - **`sensor_board_v2`:** lay it down or turn off its power. Raising it again
     can arm it again.
9. **Launch.** The state machine takes over from here: BOOST, BURNOUT,
   APOGEE (drogue parachute deployment), descent, MAIN, REDUNDANT and finally
   LANDED. The parachutes are only deployed by boards with pyros. See the
   {ref}`state machine diagram <simple-state-machine-diagram>` for the full
   transition graph.
10. **Recovery.** When the board detects landing, boards with signals start
    playing the landed song, and the LED switches to the long-pulse landed
    pattern. Walk in the direction of the sound; if it is a bright day, the
    LED can also help once you are within line of sight.

    ```{danger}
    **The landed signal does not mean that the rocket is safe.** The firmware
    does not disarm the pyro channels when it lands. On µMeter, they can still
    be armed and charged, and a charge may not have fired. Follow your range's
    safety procedure before you approach or touch the rocket.
    ```

    On µMeter rev. 2, reinstall the pin to disarm the channels and stop the
    song. All other boards have to be powered off. In both cases, the
    capacitor can still be charged, so **measure it** before you handle the
    igniters.

```{note}
Usually it is not a problem, but removing the µSD card from the board should
only be done when the board is disconnected from the battery.
```

### Things that commonly go wrong

- **Calibration takes a long time / never finishes.** The board
  automatically restarts the calibration window whenever it detects
  motion, so persistent wind or vibration on a tall rail can keep it
  resetting indefinitely. The limit on the number of samples only helps while
  the rocket is still, because every restart sets the count back to zero.
  **Calibration also never finishes if the rail is tilted more than 5° from
  vertical** (see step 2). Make the rocket safe before you work on the rail.
- **Board disarms by itself (`sensor_board_v2` only).** The rail is tilted past
  the disarm angle threshold (see [Configuration](#configuration) below).
  Either re-aim the rail or relax the threshold for the campaign. The angle
  does not disarm µMeter or AUX-Core.
- **No landed song after recovery.** `sensor_board_v2` never plays one. On the
  other boards, either the battery is empty, the landing was not detected
  (e.g. it is still drifting under canopy in a tree), or a watchdog reset
  interrupted the flight or the song (see
  {ref}`A reset in flight <reset-in-flight>`). A full µSD card is not the
  reason: from ``BOOST`` on, the state machine ignores logging failures. **No
  song does not mean that the rocket is safe.**
- **LED stays solid ON without blinking.** That's the ERROR pattern, not a
  ready indicator. The flight log is offline, so the board refuses to arm.
  Make the rocket safe, power down, pull the µSD card and check it before
  flying. On µMeter rev. 2, reinstalling the pin clears the error, but the
  board needs a reboot to try the log again.
- **LED is dark.** This is normal after boot, after calibration and during the
  flight, and always on `sensor_board_v2`. If the LED of another board does
  not even light up at boot, check its power, wiring and configuration
  (`CONFIG_AURORA_NOTIFY_LED`).

## Techical Aspects

### Sensor Data Path

It's a tricky situation trying to fetch data from all sensors at the exact same
time and passing them on to the state machine, the state machine filter and the
data logger.
Here is a rough overview of how AURORA's data is passed between threads to the
state machine and the data logger:

![sensors datapath](/img/sensor_datapath.drawio.svg)

### Threads

`sensor_board` adds up to three Zephyr threads of its own:

| Thread | Guard | Prio | Stack | Purpose |
|---|---|---|---|---|
| `state_machine` | `CONFIG_AURORA_STATE_MACHINE` | 6 | 4 KB | Reads every configured sensor as it comes due, runs the state machine off the result and fires pyro channels on state transitions. |
| `logger_thread` | `CONFIG_DATA_LOGGER_BIN` | 8 | `CONFIG_DATA_LOGGER_LOGGER_STACK_SIZE` (2 KB by default, 4 KB on AUX-Core and µMeter) | Passes queued samples on to the flight log and flushes it once per second. |
| `converter_thread` | `CONFIG_DATA_LOGGER_CONVERT` | 9 | `CONFIG_DATA_LOGGER_CONVERTER_STACK_SIZE` (2 KB by default) | Converts the binary log after the flight. Not part of the AUX-Core and µMeter configurations. |

Libraries such as the watchdog, telemetry, notifications and some logging
backends add threads of their own.

One thread services all sensors rather than one thread per sensor, because
they share an I2C bus whose controller driver may serialise concurrent
transfers by *spinning* — two independent pollers would then burn CPU at
each other on every colliding transfer. Owning the bus from a single thread
removes the collision outright. Running the state machine on that same
thread removes the hand-off as well: the samples are used where they are
read, and no zbus round-trip or message-subscriber pool sits in between.

Priority 6 is preemptible, and deliberately placed above the data loggers
(8, 9) so an SD write stall cannot cost sensor samples, and above the
watchdog feeder (10) — if the flight thread ever spins, the feeder starves
and the board resets, which is the correct outcome.

Each sensor is read on a deadline, at `CONFIG_IMU_FREQUENCY` /
`CONFIG_BARO_FREQUENCY`. Where `CONFIG_IMU_TRIGGER` / `CONFIG_BARO_TRIGGER`
is set and the driver supports one, the sensor's data-ready handler runs
first, on the driver's own thread, and does the minimum the hardware
demands: it reads the sample off the chip and raises a flag. Everything
downstream of that — conversion, publishing, the attitude tracker, the state
machine, the loggers — still runs on `state_machine`, which picks the sample
up at its next deadline.

The read cannot be deferred with the rest. `lsm6dso_handle_interrupt()`
loops on `STATUS_REG` until both `XLDA` and `GDA` are clear, and only reading
the output registers clears them, so a handler that raised the flag and
returned would spin that thread forever — at a *cooperative* priority that
nothing, the watchdog feeder included, can preempt. `SENSOR_CHAN_ALL` is what
clears both; fetching only `SENSOR_CHAN_ACCEL_XYZ` leaves `GDA` set and hangs
just the same.

A sensor whose trigger cannot be installed logs a warning and falls back to
being polled.

```{note}
To get an overview of running threads, use the Zephyr-Shell builtin command
`kernel threads list`.
```

(configuration)=
### Configuration

#### State Machine Thresholds

These options are defined in `lib/state/Kconfig` under the
**State Machine => Flight thresholds (defaults)** menu.

They are only the *factory defaults*. Different vehicles need different
thresholds: a 200 m model and a 1 km vehicle disagree on every altitude
and timeout in the set. So the running values can be changed per vehicle
from the shell and are persisted across reboots. See
{ref}`the state machine threshold store <state-thresholds>`; the application
loads the stored set (falling back to these defaults) before starting the
state machine.

##### Flight Thresholds

| Option | Unit | Default | Description |
|---|---|---|---|
| `CONFIG_BOOST_ACCELERATION` | m/s² | 30 | Acceleration threshold for boost detection (ARMED -> BOOST). |
| `CONFIG_BOOST_ALTITUDE` | m | 50 | Altitude threshold for boost detection (ARMED -> BOOST). |
| `CONFIG_BURNOUT_ACCELERATION` | m/s² | 15 | Acceleration threshold for burnout detection (BOOST -> BURNOUT). |
| `CONFIG_MAIN_DESCENT_HEIGHT` | m | 200 | Descent altitude for main pyro event (APOGEE -> MAIN). |
| `CONFIG_LANDING_VELOCITY` | m/s | 2 | Velocity threshold for landing detection. |
| `CONFIG_ARM_ANGLE` | deg | 85 | Orientation threshold for arming (IDLE -> ARMED). 0 = horizontal, 90 = vertical. Tilt mode only. |
| `CONFIG_DISARM_ANGLE` | deg | 30 | Orientation threshold for disarming (ARMED -> IDLE). Tilt mode only. |
| `CONFIG_DISARM_ANGLE_SAMPLES` | n | 10 | Number of consecutive samples for disarming (ARMED -> IDLE). Tilt mode only. |

##### Timers and Timeouts

| Option | Unit | Default | Description |
|---|---|---|---|
| `CONFIG_BOOST_TIMER_MS` | ms | 900 | Duration that boost thresholds must be held before transitioning. |
| `CONFIG_LANDING_TIMER_MS` | ms | 500 | Duration that landing velocity must be held. |
| `CONFIG_APOGEE_TIMEOUT_MS` | ms | 60000 | Max time in APOGEE state before aborting to ERROR. |
| `CONFIG_MAIN_TIMEOUT_MS` | ms | 2000 | Delay between MAIN and REDUNDANT pyro events. |
| `CONFIG_REDUNDANT_TIMEOUT_MS` | ms | 900000 | Max time in REDUNDANT state before aborting. |

## Application Simulation

When built with `CONFIG_AURORA_FAKE_SENSORS=y` (typically together with the
`native_sim` board target), `sensor_board` replaces the real IMU and baro
*drivers* with a synthetic data source. Only the sample source changes: the
sensor thread still owns the schedule and reads the fake backend through the
same slot table it uses for hardware, at `CONFIG_IMU_FREQUENCY` /
`CONFIG_BARO_FREQUENCY`, publishing on the same zbus channels
(`imu_data_chan`, `baro_data_chan`). The thread layout of a simulated build
therefore matches a real one, and the state machine, filter, data logger and
pyro logic run unchanged.

Two backends sit behind the same shell interface:

| Backend | Kconfig | Source of samples |
|---|---|---|
| Synthetic profile | `AURORA_FAKE_SENSORS_SYNTH` (default) | Analytic ISA-troposphere flight profile generated on the fly. |
| Replay | `AURORA_FAKE_SENSORS_REPLAY` | Samples from a recorded `flights.csv`, embedded in the firmware at build time. |

### Synthetic profile

The default profile follows an ISA-troposphere altitude/pressure curve with
a constant-thrust boost phase, a ballistic coast to apogee and a
constant-rate parachute descent. It is controlled from the Zephyr shell via
the `sim` command group:

| Command | Description |
|---|---|
| `sim launch` | Start the synthetic flight profile. The uptime at which this command is issued is used as t=0. |
| `sim reset` | Return the profile to pad-stationary (altitude 0, accel = +g on the vertical axis). |
| `sim status` | Print the current flight time, altitude (m) and vertical proper-acceleration (m/s²), or `pad-stationary` if no launch is active. |

Using the `native_sim` board target, and the
[`sim_fetch.py`](/tools/sim_fetch.md) tool, it is possible to run application
simulations and create graphs from the data_logger output:

```{image} /flight_logs/sim_fetch/plots/flight1_light.png
:alt: flight1_light.png
:class: only-light
```

```{image} /flight_logs/sim_fetch/plots/flight1_dark.png
:alt: flight1_dark.png
:class: only-dark
```

### Replay backend

Setting `CONFIG_AURORA_FAKE_SENSORS_REPLAY=y` swaps the analytic profile
for a playback engine that streams a previously recorded flight back into
the system at the original cadence. The samples are baked into the
firmware image at build time, so no filesystem or network access is needed
at runtime. Useful for CI runs and for regression-testing the Kalman
filter / state machine against known-good data.

The recording is selected via:

```kconfig
CONFIG_AURORA_FAKE_SENSORS_REPLAY_INPUT="flight_logs/<campaign>/<flight>/flights.csv"
```

(Paths are relative to the aurora module root.) During the build, the
[`gen_flight_replay.py`](/tools/gen_flight_replay.md) tool turns the CSV
into a generated `replay_data.c`, trimmed to the
`[BOOST - 4 s, LANDED + 4 s]` window if the CSV's `state` column holds those
transitions (or a sibling `state_audit` file from older firmware does). The
generated file is linked into the firmware.

Before launch, the replay backend keeps the rocket "pad-stationary" by
returning the very first recorded sample, so attitude calibration converges
as it would on the real hardware. Issuing `sim launch` from the shell (or
letting `CONFIG_AURORA_SIM_AUTOTEST=y` do it automatically) then starts the
playback.

Playback follows the recording's own timeline: every fetch returns the
newest sample whose timestamp has already passed, exactly as reading a real
sensor returns whatever it holds at that instant. Sampling faster than the
recording repeats samples, sampling slower skips them, so keep
`CONFIG_IMU_FREQUENCY` / `CONFIG_BARO_FREQUENCY` at or above the rate the
flight was recorded at to see all of it.

## Supported Boards and Shields

Since `sensor_board` is an auxspace internal project, only auxspace hardware
is tested with the application.

- {doc}`AUX-Core <../boards/auxspace/AUX-Core/esp32s3/doc/core65>` - ESP32-S3 brain board of the AUX-Stack (default target, still under hardware bring-up)
- {doc}`Sensor Board v2 <../boards/auxspace/sensor_board_v2/doc/sensor_board_v2>` - RP2040 / RP2350 flight computer
- {doc}`ESP32-S3 Micrometer <../boards/auxspace/micrometer/esp32s3/doc/micrometer>` - ESP32-S3 based board

### Hardware Requirements

Any board that wants to run `sensor_board` has to provide the following
peripherals and wire them up via Zephyr `chosen` nodes. The chosen-node
names below are what the application looks up at boot. If a node is missing
the corresponding feature is silently disabled (or the build fails, in the
case of the sensors).

| Requirement | Chosen node | Notes |
|---|---|---|
| **IMU** | `auxspace,imu` | 6-DoF accelerometer + gyro. Needs at least >=100 Hz ODR to catch boost cleanly. Tested with LSM6DSO32. |
| **Barometric sensor** | `auxspace,baro` | Absolute pressure sensor for altitude. Tested with MS5607 and LPS22HH. |
| **Storage device** | `auxspace,mmc` | µSD-Card or eMMC. Flight computers often have no on-board storage, so an external card is required. Boards with the raw flight-log region need at least 15.75 GiB, so use a **32 GB card**: one sold as 16 GB only holds about 14.9 GiB. |
| **FAT filesystem** | `auxspace,ffs` | A `zephyr,fstab,fatfs` entry on top of the storage device, used for human-readable artefacts (configs, exported logs). With the `FS` logging backend (AUX-Core and µMeter), the flight log itself is stored here as well. |
| **Flight-log raw region (`DISK` backend only)** | `auxspace,flight-log-disk` | A reserved raw region on the same storage device. `sensor_board_v2` uses 7.75 GiB, starting 8 GiB into the card. AUX-Core and µMeter use the `FS` backend and do **not** use this region, even though their devicetrees define it. See {doc}`the data logger <../lib/data>`. |
| **Pyro driver** | `auxspace,pyro` | At least two pyro channels (drogue/main) plus a redundant channel if you want the `REDUNDANT` state to do anything. |
| **Battery** | - | Sized for at least the longest realistic flight + recovery window. The `LANDED` recovery beacon will keep the buzzer playing until the battery is empty or the board is powered off. |
| **Battery sense (optional)** | `auxspace,vbat` | A divider on the pack, read as a `SENSOR_CHAN_VOLTAGE` sensor and logged as telemetry every 500 ms. Optional - without it you fly blind on remaining charge. Note this is *not* a powerfail trigger: an ADC cannot interrupt on a threshold, see below. |
| **PWM buzzer (optional)** | `auxspace,buzzer` | Passive buzzer, a `pwm-buzzer` node (Zephyr buzzer driver). Used for boot, calibration, state-change and recovery cues. Optional - board still flies without it, but you lose the auditory cues. |
| **Status LED(s) (optional)** | `auxspace,led` | One or more LEDs as children of a `pwm-leds` node. Driven in lockstep. Optional - board still flies without it, but you lose the visual cues. |
| **Arm/disarm input (optional)** | `auxspace,rbf` | The remove-before-flight interlock: a GPIO-backed switch or magnetic key, asserted while it is installed (safe) and released to arm. Only used, and then required, with `CONFIG_AURORA_STATE_MACHINE_RBF`. The application passes its state to the state machine through `sm_get_armed()`. See {ref}`Arming <arming>` for the other modes. |
| **Power-fail monitor (optional)** | `auxspace,pfm` | A supply supervisor or comparator whose output is asserted while the rail is collapsing. Drives the {doc}`powerfail mitigation <../lib/powerfail>`, which stops new records from being logged. It does **not** flush or close the flight log. Optional. |
| **Fieldbus (optional)** | - | CAN, {math}`I^2C` or similar, if the board is part of a multi-PCB AURORA stack. Not required for a standalone flight. |

```{warning}
**The firmware can erase your µSD card.** Only use cards without other
important data:

- **With `CONFIG_DATA_LOGGER_DISK_AUTO_MKFS`** (`sensor_board_v2`), the FAT
  volume is formatted at boot if the raw region contains no flight log, even
  if the volume is fine. If there is a flight log but the FAT volume is
  unusable, it is formatted as well. The raw flight log is kept in both cases.
- **On any board with `CONFIG_FS_FATFS_MOUNT_MKFS`** (Zephyr's default), a
  card is formatted if no supported file system is found on it. This includes
  exFAT, which most cards above 32 GB come with and which is turned off by
  default (`CONFIG_FS_FATFS_EXFAT`). **This also applies to AUX-Core**, even
  though AURORA's own auto-format is turned off there.
```
