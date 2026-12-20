```{zephyr:board} core65
```

# Overview

The Auxspace e.V. AUX-Core 65 PCB is the "brain board" at the heart of the
**AUX-Stack**, a modular avionics stack made up of interconnected PCBs.
It is built around an
[ESP32-S3-WROOM-1U-N16R8](https://www.espressif.com/en/products/modules/esp32-s3)
module (16 MB quad flash, 8 MB octal PSRAM) from
[Espressif](https://www.espressif.com/). The `-1U` variant has no PCB
antenna; Wi-Fi and Bluetooth need an external 2.4 GHz antenna on the
module's U.FL connector.

More about the SoC itself can be found in the zephyr docs of the
[ESP32-S3](https://docs.zephyrproject.org/latest/boards/espressif/esp32s3_devkitc/doc/index.html).

```{warning}
AUX-Core is still under active hardware bring-up. The devicetree describes
rev 01 of the board as built, and {doc}`sensor_board
</applications/sensor_board>` builds and declares every chosen node it
needs, but none of it has been verified against real hardware yet.
```

# Hardware

- Two identical AUX-Stack data connectors (top and bottom), for stacking
  further brain boards and shields (e.g.
  {doc}`AUX-Pwr </boards/shields/AUX-Pwr/doc/pwr65>`) above and below the
  board. See [Connections and IOs](#connections-and-ios) below.
- BOOT button, a green STATE LED and an SD-activity LED. A third LED is
  wired straight to +3V3 as a power indicator and is not under software
  control.
- PWM buzzer and notifier LED (disabled by default). The buzzer
  sounds on assertion; the notifier LED is the STATE LED on LEDC channel 1.
- Sensors on the on-board I2C bus:
  - ST LSM6DSO32 6-DoF IMU, address `0x6a`, INT1 wired
  - ST LSM6DSV320X 6-DoF IMU with a 320 g high-g accelerometer, address
    `0x6b`, INT1 wired
  - TE MS5607-02BA barometer, address `0x77`, polled (no interrupt pin)
  - ST LIS3MDL magnetometer, address `0x1c`, DRDY wired
- Native (4-bit) SDHC µSD-card slot. `CD/DAT3` is shared and the socket's
  card-detect switch is not connected, so there is no card-detect line.
- CAN/TWAI controller, shared between both AUX-Stack data connectors, behind
  a TI TCAN334 transceiver whose `STB` and `SHDN` pins are driven from GPIO
  (modelled as the `can_phy0` `can-transceiver-gpio` node).
- ESP32-S3 built-in Wi-Fi and Bluetooth LE (external antenna, see above).
  `sensor_board` uses neither: the BLE {doc}`pad link </lib/pad_link>` is
  off on AUX-Core for now.
- USB-C with a CH224A PD sink (9V PD); USB Serial/JTAG for console, programming
  and debugging
- 3-pin JST-SH debug header (J5) on `uart0`: pin 1 RX, pin 2 GND, pin 3 TX
- Test points on every SD line (TP1-TP6), on the sensor I2C bus (TP7/TP8)
  and on the stack I2C bus on both sides of the R5/R7 links (TP9-TP12)

There is no remove-before-flight connector on rev 01 and none is needed: the
AUX-Pwr board gates this board's power instead - see [Arming](#arming).

The board has no I2S or SPI peripherals: the pins those would use are taken
by the SD slot and the bottom connector's UART.

## Supported Features

```{zephyr:board-supported-hw}
```

## Connections and IOs

A physical pinout diagram is not yet available. The GPIO assignment of
rev 01, taken from the KiCad netlist, is:

| GPIO   | Function                                   | Devicetree                       |
|--------|--------------------------------------------|----------------------------------|
| 0      | BOOT button (SW3), strapping pin           | `button0`                        |
| 1 / 2  | UART TX / RX, top connector J1             | `uart1` (`aux_data_uart_top`)    |
| 3      | STATE LED (D4), strapping pin              | `ledc0` channel 1                |
| 4      | SD CLK                                     | `sdhc0`                          |
| 5 / 6  | SD DAT0 / DAT1                             | `sdhc0`                          |
| 7 / 9  | UART RX / TX, bottom connector J2          | `uart2` (`aux_data_uart_bottom`) |
| 8 / 18 | CAN RXD / TXD (TCAN334)                    | `twai`                           |
| 10     | LSM6DSV320X INT1                           | `lsm6dsv320x0`                   |
| 11 / 12| Sensor I2C SDA / SCL                       | `i2c0`                           |
| 13 / 14| Stack I2C **SCL / SDA**                    | `i2c1` (`aux_data_i2c`)          |
| 15     | `AUX_DATA_ARM`                             | `arm_status`                     |
| 16 / 17| TCAN334 STB / SHDN                         | `can_phy0`                       |
| 19 / 20| USB D- / D+                                | `usb_serial`                     |
| 21     | LSM6DSO32 INT1                             | `lsm6dso320`                     |
| 38     | SD-activity LED (D5)                       | `sd_activity_led`                |
| 39     | `AUX_DATA_PWRFLT`                          | `pwrflt_status`                  |
| 40     | SD CMD                                     | `sdhc0`                          |
| 41 / 42| SD DAT3 / DAT2                             | `sdhc0`                          |
| 43 / 44| Debug UART TX / RX (J5)                    | `uart0`                          |
| 45     | Buzzer (via Q1), strapping pin             | `ledc0` channel 0                |
| 46     | `AUX_DATA_LIFTOFF`, strapping pin          | `liftoff_status`                 |
| 48     | LIS3MDL DRDY                               | `lis3mdl0`                       |

GPIO35-37 are taken by the octal PSRAM, and GPIO47 is not connected.
Note that the stack I2C bus has SCL on the lower GPIO, the opposite of the
sensor bus.

### AUX-Stack data connectors

AUX-Core exposes two `auxspaceev,aux-stack-data-connector` connectors,
`top_data_connector` and `bottom_data_connector`, for stacking further
boards above and below it. Both connectors share the same CAN bus and the
same I2C bus (`aux_data_i2c`), but each has its own dedicated UART
(`aux_data_uart_top` / `uart1` for the top connector,
`aux_data_uart_bottom` / `uart2` for the bottom one).

Both connectors are wired in parallel for the stack-wide "information"
signals, so the two `gpio-map`s point at the same three MCU pins. The signal
names are defined in
`<auxspace/dt-bindings/gpio/auxspaceev-aux-stack-data-connector.h>`:

| Signal             | Purpose                       | GPIO | Asserted |
|--------------------|-------------------------------|------|----------|
| `AUX_DATA_ARM`     | Stack-wide arm/disarm state   | 15   | high    |
| `AUX_DATA_LIFTOFF` | Stack-wide liftoff indication | 46   | high    |
| `AUX_DATA_PWRFLT`  | Stack-wide power-fault signal | 39   | **low** |

All three are **outputs**, grouped as `status_signals`: they report this
board's own state to the rest of the stack. None of them is read back as an
input - see [Arming](#arming).

`AUX_DATA_BAT_ON` is carried between the two connectors but is not wired to
the MCU on this board, so it is absent from both `gpio-map`s.

### Arming

AUX-Core has no remove-before-flight input, and does not need one: the
{doc}`AUX-Pwr </boards/shields/AUX-Pwr/doc/pwr65>` board *is* the
remove-before-flight device. It withholds power from the Core board until
the vehicle should be armed, so the firmware running at all means the
vehicle is armed, and cutting that power is the disarm.

Applications therefore select `CONFIG_AURORA_STATE_MACHINE_ARM_POWER=y` and
declare no `auxspace,rbf` node. The orientation gate (`ARM_ANGLE` /
`DISARM_ANGLE`) does not apply in this mode either, and the state machine
cannot disarm itself.

`AUX_DATA_ARM` is an *output* under this scheme: it is how AUX-Core tells the
rest of the stack that it considers itself armed, not how it is told to arm.

After a watchdog reset, only a vehicle that was armed on the pad is restored
(see {ref}`Recovery After a Watchdog Reset <pad-recovery>`). This needs no
extra interlock check here: a power cycle latches `RESET_POR`, which the retain
module refuses, so cutting power brings the board up in `SM_IDLE` as the disarm
requires. Note that there is no RBF pin to re-sample before `SM_ARMED` is
restored.

The top and bottom connectors' UART and I2C pins are bridged by the 0 Ω
links R1/R3 (UART) and R5/R7 (I2C). The devicetree describes the I2C bridge
as fitted - both connectors name `aux_data_i2c` - and the UART bridge as
removed, giving each connector its own controller. Fitting R1/R3 shorts
`uart1` to `uart2`, so only one of the two may be enabled in that build.

Shields attach to a connector's I2C/UART pins (e.g.
{doc}`AUX-Pwr </boards/shields/AUX-Pwr/doc/pwr65>` attaches to
`aux_data_i2c`). CAN is a peer bus shared directly between brain boards and
does not go through the shield mechanism.

# Programming and Debugging

```{zephyr:board-supported-runners}
```

## Building

AUX-Core is built with `sysbuild` since it uses the MCUBoot boot loader.

```bash
west build -p -b core65/esp32s3/procpu --sysbuild sensor_board
```

## Flashing

The simplest way to flash is connecting the board via USB
and running:

```bash
west flash
```

Otherwise, put the board into download mode and flash both images
with `esptool`, then reset.
e.g. for the sensor_board application:

```bash
esptool --chip esp32s3 -p /dev/tty<ESP_DEV> -b 921600 write-flash \
  --flash-size detect \
  0x0 build/mcuboot/zephyr/zephyr.bin \
  0x20000 build/sensor_board/zephyr/zephyr.signed.bin
```

`--flash-size detect` matches what `west flash` does. The board defconfig
already sets `CONFIG_ESPTOOLPY_FLASHSIZE_16MB`, so the flag is only a
safeguard.

### Flash layout

AUX-Core uses Zephyr's 16 MB layout (`espressif/partitions_0x0_amp_16M.dtsi`):

| Partition          | Offset     | Size    |
|--------------------|------------|---------|
| MCUboot            | `0x0`      | 64 KiB  |
| `sys`              | `0x10000`  | 64 KiB  |
| `slot0` (image-0)  | `0x20000`  | 5952 KiB|
| `slot1` (image-1)  | `0x5f0000` | 5952 KiB|
| APP CPU slots      | `0xbc0000` | 2 × 1984 KiB |
| LP core slots      | `0xfa0000` | 2 × 32 KiB |
| `storage`          | `0xfb0000` | 192 KiB |
| `coredump`         | `0xfff000` | 4 KiB   |

`sensor_board` takes the last 4 KiB of `storage` (`0xfdf000`) for the
`sm-config` flight-threshold page, which leaves 188 KiB of `storage`.

```{note}
Boards flashed before the switch to this layout (December 2026) had their
slots at the 4 MB layout's offsets. Flash them once over USB; an SMP
update from the old layout writes to the wrong place.
```
