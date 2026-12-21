# Getting Started

## Setup

Create a workspace and clone AURORA into it. Zephyr and its modules are
downloaded to the same workspace, so it should not contain anything else:

```shell
mkdir zephyr_workspace
cd zephyr_workspace
git clone https://github.com/AUXSPACEeV/aurora
cd aurora
```

Then choose one of the two ways to build AURORA:

| | Native | Container |
|---|---|---|
| **Good for** | Regular development and flashing boards | Building without installing the Zephyr SDK and its dependencies |
| **Needs** | Debian, Ubuntu or Fedora with Python 3.12 or newer | Docker or podman |
| **Script** | `install.sh` | `run.sh` |

### Native

```shell
./install.sh
```

The script shows what it is going to do and asks for confirmation. Then it
installs everything that is missing. A new installation downloads several GB
and needs about 10 GB of disk space. If something goes wrong, just run the
script again. Do not start it with `sudo`, it asks for your password when it is
needed.

**Activate the virtual environment in every new terminal** before using `west`:

```shell
source ../.venv/bin/activate
```

### Container

There is nothing to install except for Docker or podman. The first `run.sh`
command that needs the container sets everything up, see
[Using the container](#using-the-container). This downloads the container image
(more than 8 GB), Zephyr and its modules. Do not use `sudo` with `run.sh`.

```{seealso}
The [README](https://github.com/AUXSPACEeV/aurora#hammer_and_wrench-setup)
describes all options of both scripts, and how to install everything manually,
e.g. on other distros.
```

### Workspace

```{note}
Tagged builds are published on the
[GitHub releases page](https://github.com/AUXSPACEeV/aurora/releases/latest).
```

AURORA is built inside a `west` workspace.
The directory layout is:

```
zephyr_workspace/
├── aurora/          ← this repository
├── bootloader/
├── modules/
├── .venv/           ← only with the native setup
├── .west/
└── zephyr/
```

All commands below must be run from the `aurora/` directory.

After changing `west.yml`, e.g. with `git pull`, update the modules and the
binary blobs. The scripts do not change the versions in a workspace that
already has all modules, unless you tell them to:

```shell
# Native
./install.sh --update

# Container
./run.sh exec west update
./run.sh exec west blobs fetch
```

## Building

Build the primary `sensor_board` application for one of the supported boards.
These are the commands for the native setup. For the container, see
[Using the container](#using-the-container).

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

(signing-keys)=
### Image signing

All boards that use MCUboot (AUX-Core, µMeter, sensor_board_v2 on RP2040 and
AUX-Tel) sign the application with ECDSA P-256. A board only accepts images
that were signed with the key of its bootloader, so flash the bootloader and
the application from the same build, or sign with the same key.

By default, sysbuild uses the sample key of MCUboot (`root-ec-p256.pem`). It is
public, so it is fine on the bench, but **never use it for flight hardware**:
anyone can sign firmware that such a bootloader accepts. The build prints a
CMake warning whenever it falls back to this key.

Use your own key with the `-D` option:

```shell
west build -p --sysbuild -b core65/esp32s3/procpu sensor_board \
  -- -DSB_CONFIG_BOOT_SIGNATURE_KEY_FILE=\"$PWD/my-key.pem\"
```

Create a key with imgtool (`pip install imgtool`, it is also in the Zephyr
requirements):

```shell
imgtool keygen -k my-key.pem -t ecdsa-p256
```

You only create the key once. Keep it and use the same file for every later
build. A new key means a new bootloader, so boards that were flashed with the
old one reject your images.

Private keys must not be committed. `*.pem` is in `.gitignore`. For how signing
works, see {doc}`signing`. CI builds use keys from GitHub secrets, see
{ref}`Signing in CI <signing-ci>`.

### Interactive Kconfig

```shell
# Native
west build -p auto --sysbuild -b core65/esp32s3/procpu sensor_board -t menuconfig

# Container
./run.sh menuconfig -b core65/esp32s3/procpu
```

(using-the-container)=
### Using the container

`run.sh` builds `sensor_board` for AUX-Core by default. It always uses
`--sysbuild`, also for the RP2350, so the output is always in one subdirectory
per image:

```shell
# AUX-Core
./run.sh build

# Another board, or another application
./run.sh build -b micrometer@2/esp32s3/procpu
./run.sh build -b tel65/stm32wle5xx -a abby

# Open a shell in the container, or run a single command
./run.sh shell
./run.sh exec west twister -T tests -v --inline-logs

# Delete all build output
./run.sh clean
```

```{important}
Run `./run.sh clean` when you switch between native and container builds. They
use the same `build/` directory, and the next build fails otherwise.
```

Every workspace has its own container, which keeps running in the background.
Stop it with `./run.sh container stop`. All commands and options are listed by
`./run.sh --help`.

## Flashing

```{note}
Flashing from inside the container is not supported. `west flash` needs the
native setup and a native build. For a container build, use one of the methods
below that do not need `west`. The required tools, e.g. `esptool`, have to be
installed on your computer. The native setup already includes `esptool`.
```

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

### Firmware update over SMP (AUX-Core, µMeter)

A board that already runs AURORA can be updated without download mode,
through the shell port and MCUboot. Only the application is replaced, not
MCUboot:

```shell
python3 tools/aurora_update.py -p /dev/serial/by-id/... upload \
  build/sensor_board/zephyr/zephyr.signed.bin --test --reset --wait
python3 tools/aurora_update.py -p /dev/serial/by-id/... confirm
```

The new image runs on trial and the board refuses to arm until it is
confirmed. Confirm it or reset before flashing over USB again: during a
trial boot, MCUboot would swap the old image back over the flashed one. See [`aurora_update.py`](tools/aurora_update.md) and
{ref}`Firmware Update <mgmt-image>`.

### USB (sensor_board_v2)

For the RP2040, use `picotool` as described in
{doc}`Sensor Board v2 </boards/auxspace/sensor_board_v2/doc/sensor_board_v2>`,
since both MCUboot and the application have to be flashed.

For the RP2350, hold `BOOTSEL` while connecting the board, then copy the UF2
file:

```shell
# Build without --sysbuild
cp build/zephyr/zephyr.uf2 /media/${USER}/RP2350

# Build with --sysbuild, or in the container
cp build/sensor_board/zephyr/zephyr.uf2 /media/${USER}/RP2350
```
