# Getting Started

## Prerequisites

In the [AURORA git repository's README](https://github.com/AUXSPACEeV/aurora)
and the {external+zephyr:ref}`getting_started` guide from `zephyr` is everything
you need to install first.

```{note}
Tagged builds are published on the
[GitHub releases page](https://github.com/AUXSPACEeV/aurora/releases/latest).
```

AURORA is built inside a `west` workspace.
The directory layout is:

```
zephyr_workspace/
├── aurora/          ← this repository
├── modules/
├── .west/
└── zephyr/
```

All `west` commands must be run from the `aurora/` directory.

## Building

Build the primary `sensor_board` application for one of the supported boards:

```shell
# AUX-Core, ESP32-S3 (primary target)
west build -p --sysbuild -b core65/esp32s3/procpu sensor_board

# µMeter, ESP32-S3 (revision 2)
west build -p --sysbuild -b micrometer@2/esp32s3/procpu sensor_board

# sensor_board_v2, RP2040
west build -p --sysbuild -b sensor_board_v2/rp2040 sensor_board

# sensor_board_v2, RP2350 RISC-V (no MCUboot)
west build -p -b sensor_board_v2/rp2350a/hazard3 sensor_board
```

````{note}
`--sysbuild` creates one subdirectory per image. For boards that use MCUboot,
the bootloader is at `build/mcuboot/zephyr/zephyr.bin` and the application at
`build/sensor_board/zephyr/zephyr.signed.bin`.

Without `--sysbuild`, the output is in `build/zephyr/`, e.g.
`build/zephyr/zephyr.uf2` for the RP2350.
````

### Interactive Kconfig

```shell
# Using west
west build -b \<BOARD\> -t menuconfig \<APPLICATION\>

# Using the wrapper
./run.sh -b core65/esp32s3/procpu menuconfig
```

### Docker Container

```shell
# Open a shell inside the dev container
./run.sh -b core65/esp32s3/procpu shell
```

## Flashing

### Zephyr's West

```shell
west flash
```

````{note}
If an ESP32-S3 board has to be put into download mode by hand, `west flash`
needs this **twice** for sysbuild binaries, since flashing multiple binaries
requires multiple reboots. Using [esptool](#esptool-aux-core) instead avoids
this, as it flashes both binaries at once.

To use `west flash` anyway, start by booting in download mode, run the flashing
command and wait for the first binary to be flashed.

Reboot the board by cutting and re-establishing power to it, while still
asserting the switch that activates download mode.

Repeat until the flashing command has finished.
````

(esptool-aux-core)=
### Esptool (AUX-Core)

Hold `BOOT` while powering up the board, flash both images, then power-cycle
it without holding `BOOT`:

```shell
# Replace /dev/ttyACM0 with the serial port of your board
esptool --chip esp32s3 -p /dev/ttyACM0 -b 921600 write-flash \
  0x0 build/mcuboot/zephyr/zephyr.bin \
  0x20000 build/sensor_board/zephyr/zephyr.signed.bin
```

See {doc}`AUX-Core </boards/auxspace/AUX-Core/esp32s3/doc/core65>` for more
information about the board.

### USB (sensor_board_v2)

For the RP2040, use `picotool` as described in
{doc}`Sensor Board v2 </boards/auxspace/sensor_board_v2/doc/sensor_board_v2>`,
since both MCUboot and the application have to be flashed.

For the RP2350, hold `BOOTSEL` while connecting the board, then copy the UF2
file of a build without `--sysbuild`:

```shell
cp build/zephyr/zephyr.uf2 /media/${USER}/RP2350
```
