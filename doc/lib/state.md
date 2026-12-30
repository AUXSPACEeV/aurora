# State Machine

The state machine library provides a generic interface for initializing,
updating, and querying the flight state.
As almost everything else in AURORA, it features a dynamic selection of state
machine types via Kconfig `CONFIG_AURORA_STATE_MACHINE_TYPE`.
Currently only the simple state machine is implemented and it uses the
following flight sequence:

## Simple State Machine

The simple state machine
implementation defines a 9-state flight sequence driven by sensor thresholds.

(simple-state-machine-diagram)=

```{image} /img/aurora_simple_state_machine.drawio.svg
:alt: states
```

```{table} Signals
| Signal | Comment |
| --- | --- |
| Arm Condition | See table {ref}`Arm Modes <arming>` below.  |
| Log online | Flight log is online and not busy with a conversion. |
| Attitude calibration | Attitude calibration has finished. |
| Log offline | Flight log is offline. |
| Disarm Condition | See table {ref}`Arm Modes <arming>` below. |
```

```{table} Sensor Readings
| Sensor Reading | Comment |
| --- | --- |
| T<sub>AB</sub> | Acceleration needed to go from ARMED to BOOST |
| T<sub>H</sub> | Altitude needed to go from ARMED to BOOST |
| T<sub>BB</sub> | Acceleration needed to go from BOOST to BURNOUT |
| T<sub>M</sub> | Altitude needed to go from APOGEE to MAIN |
| T<sub>L</sub> | Velocity needed to signal LANDED |
```

```{table} Timers
| Timer | Comment |
| --- | --- |
| DT<sub>AB</sub> | Time that T_AB and T_H shall be asserted for |
| DT<sub>L</sub> | Time that T_L shall be asserted |
```

```{table} Timeouts
| Timeout | Comment |
| --- | --- |
| TO<sub>A</sub> | Timeout for APOGEE state |
| TO<sub>R</sub> | Timeout for REDUNDANT state |
```

State transitions are also driven by sensor thresholds configured via Kconfig
(boost acceleration, main descent height, apogee timeout, etc.).

(arming)=
## Arming

The state machine has three arming modes. Exactly one is active, selected by
the `CONFIG_AURORA_STATE_MACHINE_ARM_SOURCE` choice:

```{table} Arm Modes
| Mode | Option | What arms the vehicle | What disarms it before liftoff | Used by |
| --- | --- | --- | --- | --- |
| Tilt (default) | `CONFIG_AURORA_STATE_MACHINE_ARM_TILT` | Raising it to at least `ARM_ANGLE` | Staying below `DISARM_ANGLE` for `DISARM_ANGLE_SAMPLES` updates | `sensor_board_v2` |
| Power | `CONFIG_AURORA_STATE_MACHINE_ARM_POWER` | Powering the board | Cutting the power | AUX-Core |
| RBF | `CONFIG_AURORA_STATE_MACHINE_RBF` | Releasing the {ref}`RBF input <rbf>` | Asserting the RBF input | µMeter |
```

In every mode, the machine only goes from `IDLE` to `ARMED` once:

- the arming condition of the active mode is met,
- the flight log is online and not busy with a conversion,
- the attitude calibration has finished, and
- on boards with MCUboot, the running firmware is confirmed and no update is
  pending (see {ref}`Firmware updates <state-image-gate>`).

If the log is offline, the machine goes to `ERROR` instead. The two
orientation thresholds are only used in tilt mode.

```{warning}
Power mode has **no powered but disarmed state**: the board enters `ARMED` on
its own as soon as the log is ready and the calibration has finished. In tilt
mode, orientation is the only interlock, so raising the vehicle has the same
effect.
```

### How the application passes the arm signal

`sm_update()` uses `sm_inputs.armed` exactly as the application sets it. It
does **not** read the RBF input itself. The application has to fill in the
field with {c:func}`sm_get_armed` on every update, as `sensor_board` does:

```c
struct sm_inputs inputs = {
   .armed = sm_get_armed(),
   /* ... */
};

sm_update(&inputs);
```

{c:func}`sm_get_armed` returns:

- **RBF mode:** the debounced state of the RBF input. In flight (`BOOST` to
  `REDUNDANT`) it always returns armed, so the input cannot disarm the
  vehicle in the air.
- **Tilt and power mode:** always armed. In tilt mode, the orientation check
  inside the state machine is the actual interlock.

As a result, only RBF mode can leave `LANDED` or a held `ERROR` by disarming.
In the other modes, the board has to be power-cycled.

(state-image-gate)=
### Firmware updates

On a board with MCUboot, a firmware update over SMP (see {ref}`mgmt-image`)
changes the image at the next reset. Two situations would make that reset
dangerous on the pad or in the air:

- **An update is pending**: a new image is marked for test or permanent use,
  and the next reset, a watchdog reset for example, swaps it in.
- **The running image is unconfirmed**: it is on its trial boot, and the
  next reset makes MCUboot swap the old image back.

The machine therefore refuses `IDLE` → `ARMED` while either holds, or while
the image status cannot be read from flash. It stays in `IDLE`, not
`ERROR`: confirming the image (or erasing the pending one) is enough to arm.
The refusal is logged once per reason and recorded as the audit event
`arm refused: firmware update not finished`.

Details:

- **Only this step is gated.** `sm_get_armed()` and `sm_inputs.armed` are
  untouched, and nothing changes from `ARMED` on: a vehicle that is armed or
  in flight never looks at the image status.
- **No flash reads in the loop.** The status is read at boot and after
  every SMP image command, and kept in RAM.
- **No race with SMP.** An image write holds the gate from before the
  flight lock checks the state until the command is done, so an upload
  cannot slip in while the vehicle arms, and the vehicle cannot arm on a
  status that a running command is about to change.
- **Boards flashed over USB arm as before.** `west flash` leaves the boot
  trailer blank, which MCUboot treats as confirmed.
- **Without MCUboot** (`CONFIG_MCUBOOT_BOOTUTIL_LIB` off), the gate is not
  built (`CONFIG_AURORA_STATE_MACHINE_IMAGE_GATE`).

The `state` command of the {ref}`aurora SMP group <mgmt>` reports the status
as `image`: `confirmed`, `unconfirmed`, `pending` or `unknown`. Only
`confirmed` lets the vehicle arm.

(rbf)=
## Remove Before Flight

With `CONFIG_AURORA_STATE_MACHINE_RBF`, the arm signal comes from a mechanical
safety lock: the key or shorting plug that is pulled off the rocket on the pad.

The GPIO is selected by the `auxspace,rbf` chosen node and follows the usual
"safe when made" convention:

```devicetree
/ {
   chosen {
      auxspace,rbf = &rbf_in;
   };

   buttons {
      compatible = "gpio-keys";

      rbf_in: rbf_in {
         gpios = <&gpio1 6 (GPIO_PULL_UP | GPIO_ACTIVE_LOW)>;
         label = "RBF Button";
      };
   };
}
```

| "Remove Before Flight"-Plug | Line | Vehicle |
| --------------------------- | ---- | ------- |
| installed | asserted | `SAFE`: machine held in `IDLE` |
| removed | deasserted | `ARMED`: machine free to leave `IDLE` |

Every edge restarts a debounce window
(`CONFIG_AURORA_STATE_MACHINE_RBF_DEBOUNCE_MS`, default 50 ms) and the level is
only sampled once the contact has been quiet for a full window, so a chattering
plug cannot arm and disarm the machine repeatedly. Changes are recorded in the
audit log.

The level is **not** latched the first time `sm_init()` runs after boot. A
board that boots with the interlock already pulled reports safe until it sees
an edge, so the plug has to be installed and pulled again to arm it. If the pin
cannot be brought up at all the interlock reports safe, holding the machine in
`IDLE` rather than arming on an input it cannot read.

```{note}
This used to be done by pointing the {doc}`powerfail <powerfail>` subsystem at
the RBF pin and treating "power failing" as "disarmed". That is no longer the
case: powerfail watches the battery, the state machine watches the interlock,
and the two are independent.
```

(state-thresholds)=
## Flight Thresholds

The thresholds that drive the transitions are per-vehicle data, not a
firmware constant: a 200 m model and a 1 km vehicle disagree on every
altitude and timeout in the set. The Kconfig options
(see {ref}`the sensor_board tables <configuration>`) are the factory
defaults; the running values are edited from the shell and persisted, so a
board flashed with one firmware image can fly either rocket.

The store is a single flash erase page selected by the `auxspace,sm-config`
chosen node, holding one record: a magic, a layout version, a CRC and the
threshold struct. Every save erases and rewrites the whole page. A blank
page, a firmware update that reshuffled `struct sm_thresholds`, or a write
cut short by a power loss all fail their check and fall back to the
defaults, so a half-written set is never flown.

Reserve the page in the board devicetree, e.g. for micrometer rev.2:

```dts
/ {
	chosen {
		auxspace,sm-config = &sm_config_partition;
	};
};

&flash0 {
	partitions {
		sm_config_partition: partition@3df000 {
			compatible = "zephyr,mapped-partition";
			label = "sm-config";
			reg = <0x3df000 DT_SIZE_K(4)>;
		};
	};
};
```

Without the chosen node (or with `CONFIG_AURORA_STATE_MACHINE_CONFIG_STORE`
disabled) the thresholds still change at runtime, but the shell warns that
the change is lost on reboot.

Ground tools read and write the same thresholds over SMP, see
{ref}`MCUmgr management <mgmt>`.

Thresholds can only be changed in `IDLE`. Swapping one mid-flight would
compare fresh limits against timers already started under the old ones, so
`sm_set_thresholds()` returns `-EBUSY` outside `IDLE`.

(pad-recovery)=
## Recovery After a Watchdog Reset

With `CONFIG_AURORA_STATE_MACHINE_RETAIN`, a vehicle that was **armed on the
pad** stays armed after a watchdog reset. Without it, the board always starts
in `IDLE`. µMeter would then stay disarmed until its RBF input sees a new edge.

(reset-in-flight)=
### A reset in flight

```{danger}
**A flight is never resumed.** After a watchdog reset in flight, the board
starts in `IDLE`. From then on, **it deploys no parachute** and does not
continue the flight log. The same is true for any other reset in flight.
```

This is a deliberate decision. A reset loses the ground reference, the filter,
the timers and the armed recovery channels. Acting on wrong values could fire a
charge at the wrong altitude, or next to people after a landing that was not
detected. On a low flight, there would also be hardly any time left after the
reset.

**A reset in flight must therefore not happen in the first place.** Build and
test the boards accordingly, and do not count on the watchdog to save a flight.

- The landed song is not played after such a reset, and a reset in `LANDED`
  stops it.
- The recovery outputs are off in `IDLE`, but **a capacitor can still be charged
  and a charge may not have fired**. Treat the rocket as live.
- `IDLE` does not mean that the board stays disarmed. With AUX-Core and
  `sensor_board_v2`, it can enter `ARMED` again as soon as it is upright and
  still. µMeter first needs a new edge on its {ref}`RBF input <rbf>`, but a
  loose contact can cause one as well.

```{warning}
**A liftoff only counts once `BOOST` has been detected.** A watchdog reset
between the real liftoff and `BOOST` restores `ARMED` **in the air** and arms
the recovery channels. Altitude then starts near 0 m, so the liftoff may never be
detected, and **the rocket can land with armed recovery**.
```

### How it works

The record lives in RTC slow memory (`.rtc_noinit`), which the linker marks
NOLOAD and the startup code does not clear, so it survives the warm reset a
{doc}`watchdog <watchdog>` produces. It is written on every transition
through `sm_transition()`, which is the only sanctioned way to change state
and therefore the one place the record cannot drift out of sync.

The states in flight are saved too, even though they are never restored.
Otherwise, the record would still say `ARMED`, and a reset in flight would arm
the recovery in the air. `ERROR` is saved as `IDLE`: an error in `ARMED` disarms
the recovery, and a reset must not arm them again while someone may be on the way
to the rocket.

### Why not flash

Flash would also survive losing power, but the state machine writes on
*every* transition, including those in flight, which must not stall. A page
erase blocks for milliseconds with interrupts locked and contends with the
flight recorder already writing that device.

RTC memory costs a few stores, has no wear and needs no erase. The trade-off
is that it does **not** survive a power cycle or a brownout — see
{doc}`powerfail <powerfail>` for that failure, which needs a different
mitigation.

### When recovery happens

All of the following must hold, or the machine starts in `IDLE`:

- the reset cause latched at boot includes `RESET_WATCHDOG`,
- the record carries the expected magic, version and payload size,
- the CRC matches,
- it was written by the same state-machine backend (`sm_type`), so swapping
  implementations cannot resurrect a state ID that now means something else,
- **the vehicle was still on the pad** and not in `IDLE`, which leaves only
  `ARMED`,
- the firmware image is confirmed and no update is pending (see
  {ref}`Firmware updates <state-image-gate>`), and
- in RBF mode, the {ref}`RBF interlock <rbf>` reads *removed* when re-sampled.

A power-up, a reset button or a debugger attach therefore always lands in
`IDLE`. That is deliberate: the operator needs a reliable way to reach a
known-safe state.

### The interlock has to be re-sampled

`sm_rbf_init()` leaves the vehicle reported *safe* at boot and waits for an
edge, so that forgetting to install the plug cannot arm the machine. That is
right for a cold boot and wrong here: the plug was pulled before the reset,
no further edge is coming, and the machine would disarm itself on its first
update — undoing the recovery a few milliseconds after making it.

The recovery path therefore calls `sm_rbf_resync()` to adopt the pin's
present level, but only once it knows that the reset came from the watchdog
and that the vehicle was armed on the pad. Under those conditions the vehicle
was demonstrably armed already, which makes the pin the authority rather than
a guess. A plug that is still installed still reads safe, so resetting on the
pad still disarms.

### Attitude calibration comes back too

Calibration only runs while the machine is in `IDLE` (see the
{doc}`sensor board <../applications/sensor_board>` IMU handling), so a board
that is restored to `ARMED` cannot redo it. Without it, vertical acceleration
would stay at zero for the whole flight, which affects apogee detection.

The calibration is therefore saved in the same record as soon as it completes,
and handed back on recovery. If it is missing, the board logs an error and
stays armed without it.

### Reading the audit log

The audit is stored in the flight log, next to the measurements (see the
data logger's *State Machine Audit* section). `tools/binlog.py LOG.bin`
prints it, and the `state` and `event` columns of a converted CSV hold it.
The `state_machine audit` shell command shows the latest entries from RAM.

A recovery leaves a recognisable trace:

```
transition   IDLE   ARMED
event        ARMED  recovered after watchdog reset
```

A refusal leaves one of these events instead:

- `recovery refused: not on the pad`: the reset happened after `BOOST` was
  detected, or in `LANDED`.
- `recovery refused: interlock safe`: the RBF input reads safe.
- `recovery refused: firmware update not finished`: the reset booted an
  unconfirmed image or left an update pending, the same condition that
  {ref}`refuses arming <state-image-gate>`.

If you see the resume followed by an `ARMED -> IDLE` transition with **no event between
them**, that is the disarm check in the backend, not the orientation gate —
the orientation path logs `orientation below threshold` and the log-offline
path logs `arm aborted: flight log offline`, so an eventless transition
means `.armed` went false.

## Shell Commands

Enabling `CONFIG_AURORA_STATE_MACHINE_SHELL` registers the
`state_machine` command group. Audit-log commands are only available when
`CONFIG_AURORA_STATE_MACHINE_AUDIT` is also enabled.

| Command | Description |
| --- | --- |
| `state_machine status` | Print the active state-machine implementation and its current state. |
| `state_machine transition <STATE>` | **Force the machine into `<STATE>`. This can fire pyro charges.** The state name completes via tab. `IDLE` is applied immediately. Any other state prints a warning and has to be confirmed with `y` (`n` cancels). Ground testing only, with no igniters connected. |
| `state_machine config` | List the running thresholds next to the compiled-in defaults. |
| `state_machine config set <NAME> <VALUE>` | Set one threshold, apply it and save the whole set. The name completes via tab and is case-insensitive; out-of-range values are rejected. |
| `state_machine config default` | Restore the factory (Kconfig) thresholds and save them. |
| `state_machine config save` | Save the running thresholds as they are. |
| `state_machine audit` | Dump the audit log (timestamped transitions and events). Requires `CONFIG_AURORA_STATE_MACHINE_AUDIT`. |
| `state_machine audit_clear` | Clear the audit log. Requires `CONFIG_AURORA_STATE_MACHINE_AUDIT`. |

Setting the main deployment altitude to 400 m and keeping it:

```
uart:~$ state_machine config set T_M 400
T_M = 400 m
Applied and saved
```

Valid state names for `transition` are `IDLE`, `ARMED`, `BOOST`,
`BURNOUT`, `APOGEE`, `MAIN`, `REDUNDANT`, `LANDED` and `ERROR`.

:::{danger}
`state_machine transition` **really enters the requested state**. It skips all
flight checks and does not reset the machine or start the timers of the new
state. The application then reacts as it would in flight. On a board with
recovery, `ARMED` arms the channels, while `APOGEE`, `MAIN` and `REDUNDANT`
trigger them. A channel that is already armed **will fire**.

Never use this command with igniters connected, or in flight. Reboot the board
before using it for a flight.
:::

## API Reference

```{doxygengroup} lib_state
   :content-only:
```

```{doxygengroup} lib_state_config
   :content-only:
```

```{doxygengroup} lib_state_retain
   :content-only:
```
