```{zephyr:board} micrometer
```

# Overview

The Auxspace e.V. µMETER (micrometer) PCB is a minimal flight computer on a
4-layer PCB with an ESP32-S3-WROOM-1 from
[Espressif](https://www.espressif.com/).

# Hardware

ESP32-S3 is a low-power MCU-based system on a chip (SoC) with integrated 2.4 GHz
Wi-Fi and Bluetooth® Low Energy (Bluetooth LE). It consists of high-performance
dual-core microprocessor (Xtensa® 32-bit LX7), a low power coprocessor, a Wi-Fi
baseband, a Bluetooth LE baseband, RF module, and numerous peripherals.
More about that can be found in the zephyr docs of the
[ESP32-S3](https://docs.zephyrproject.org/latest/boards/espressif/esp32s3_devkitc/doc/index.html).

Specifically added features include:

- 6-DoF IMU
- Barometer
- Buzzer
- 2-channel Pyro ignition
- CAN-bus for communication with posible expansion PCBs
- µSD-Card slot

## Revisions

The µMETER PCB exists in two hardware revisions, selected via the Zephyr board
revision suffix.
Revision 1 is the default, so the bare board name resolves to it.

| Target                          | PCB | Notes                              |
|:--------------------------------|:---:|:-----------------------------------|
| `micrometer/esp32s3/procpu`     | v1  | default (same as `@1`)             |
| `micrometer@1/esp32s3/procpu`   | v1  | explicit rev. 1                    |
| `micrometer@2/esp32s3/procpu`   | v2  | updated sensors, dedicated ARM pin |

Revision 2 additionally changes to native (4-bit) SDHC instead of the
SPI-attached card, uses a faster and better barometer, adds a dedicated
"Remove Before Flight"-pin for launch-safety and a divider on the battery
that feeds voltage telemetry.

## Arming and Pyro Safety

µMeter uses the {ref}`RBF arming mode <rbf>`, but the input differs between
the revisions:

| Revision | RBF input | Safe | Armed |
|:---------|:----------|:-----|:------|
| 1 | BOOT button (GPIO0) | Button held down | Button released, after it has been pressed once since boot |
| 2 | Dedicated RBF pin (GPIO38) | Plug installed | Plug pulled while the board is running |

```{danger}
**Revision 1 has no remove-before-flight plug.** It starts out safe, but
pressing and releasing the BOOT button **arms it**. It cannot be locked in the
safe state: before liftoff, only holding the button or turning off the power
keeps it safe.
```

```{danger}
`pyro secure` **does not short the pyro channels or discharge the capacitor**
on either revision, because µMeter has no `short-gpios`. Both channels share
one arm output, so both have to be secured or disarmed to stop charging. Treat
the capacitor as charged until you have measured that it is not. See
{ref}`Securing a channel <pyro-secure>`.
```

## Supported Features

```{zephyr:board-supported-hw}
```

## Connections and IOs

- UART for programming and debugging
- SW1 for inputs
- Two seperated pin-pairs for the pyros
- Pins for battery
- 6-pin connector for expansion PCBs;
don't throw heavy loads an the 3V3 pin, it may overheat the LDO.
- `rev2`: USB-C

# Programming and Debugging

```{zephyr:board-supported-runners}
```

```{warning}
On revision 1, if no µSD-Card is inserted the board will have trouble booting,
since the SPI-SDHC driver has no way to detect card presence without a
card-detect-pin!
```

## Building

µMeter is built with `sysbuild` since it uses the MCUBoot boot loader:

```bash
# Revision 1 (default)
west build -p -b micrometer/esp32s3/procpu --sysbuild sensor_board

# Revision 2
west build -p -b micrometer@2/esp32s3/procpu --sysbuild sensor_board
```

## Flashing

`west flash` is unfortunately not working with this setup, since the ESP
requires the download mode to be set when booting and west flash is chain
loading both images after one another.

Instead, flash both images in download mode and then just reset, using
`esptool`:

```bash
esptool --chip esp32s3 -p /dev/tty<ESP_DEV> -b 921600 write-flash \
  0x0 build/mcuboot/zephyr/zephyr.bin \
  0x20000 build/sensor_board/zephyr/zephyr.signed.bin
```
