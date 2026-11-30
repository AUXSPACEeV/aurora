# `AURORA`

> **AU**xspace **R**eal-time **O**nboard **R**ocket **A**vionics

[![CI](https://github.com/AUXSPACEeV/aurora/actions/workflows/build.yml/badge.svg)](https://github.com/AUXSPACEeV/aurora/actions/workflows/build.yml)
[![Release](https://img.shields.io/github/v/tag/AUXSPACEeV/aurora?label=Release&color=informational)](https://github.com/AUXSPACEeV/aurora/releases/latest)
[![License: Apache 2.0](https://img.shields.io/badge/License-Apache_2.0-blue.svg)](LICENSE)
[![RTOS: Zephyr](https://img.shields.io/badge/RTOS-Zephyr-7929c9.svg)](https://www.zephyrproject.org/)
[![Docs](https://img.shields.io/badge/Docs-aurora.auxspace.de-informational.svg)](https://aurora.auxspace.de/)

## General Info

### :warning: Disclaimer

This is the project's info page.
For detailed documentation head to
[aurora.auxspace.de](https://aurora.auxspace.de/).

### Technical Terms (for Student Newcomers)

<details> <summary> <b>Show technical terms</b> </summary>

* `RTOS`: **R**eal-**T**ime **O**perating **S**ystem
* `µC`: **Mi**cro**C**ontroller (µ - Controller)
* `MCU`: **M**icro**C**ontroller **U**nit
* `SOC`: **S**ystem **O**n **C**hip
* `Zephyr`: Open-Source RTOS Kernel for a large variety of MCUs and SOCs
(<https://www.zephyrproject.org/>)
* `fork`: A *forked* repository is a direct clone of another, with custom
modifications made
* `Docker`: "Docker Engine is an open source containerization technology
for building and containerizing your applications"
(<https://docs.docker.com/engine/>)
* `devicetree`: Tree-like configuration for hardware integration
(<https://docs.kernel.org/devicetree/index.html>)

</details>

### Introduction

**AURORA** is an open-source software project developed by Auxspace e.V.,
a student-driven initiative dedicated to building rockets and providing
hands-on aerospace engineering experience.
This project is specifically designed for the **Auxspace e.V. Rocket
Electronics Stack**, incorporating a modular electronics stack for
optimal performance and flexibility.

The **AURORA** system leverages a series of interconnected PCBs
communicating over **CAN**, with each PCB housing a microchip running
either the **AURORA** software or adding value to it (e.g. GPIO port
expanders, pyro ignition channels or long-range communication modules).
The primary purpose of **AURORA** is to serve as avionics software,
managing essential data such as air pressure, acceleration, gyro, and
magnetometer readings in a plug-and-play state machine with configurable
filters and events.
Using the [zephyr](https://docs.zephyrproject.org/latest/) kernel,
**AURORA** handles task scheduling and real-time operations, enabling
reliable and efficient communication between multiple **AURORA**
instances through **CAN**.

Join us as we continue to develop and refine **AURORA**,
contributing to the advancement of rocket technology and student
expertise in aerospace engineering!

## :hammer_and_wrench: Setup

There are two ways to set up AURORA:

| | Native | Container |
|---|---|---|
| **Good for** | Regular development and flashing boards | Building without installing the Zephyr SDK and its dependencies |
| **Needs** | Debian, Ubuntu or Fedora with Python 3.12 or newer | [Docker](https://docs.docker.com/engine/install/) or [podman](https://podman.io/docs/installation) |
| **Script** | `install.sh` | `run.sh` |

For both, first create a workspace and clone AURORA into it.
Zephyr and its modules are downloaded to the same workspace, so it should not
contain anything else:

```bash
mkdir zephyr_workspace
cd zephyr_workspace
git clone https://github.com/AUXSPACEeV/aurora
cd aurora
```

### Native

Run the installation script in the **\<aurora\>** dir:

```bash
./install.sh
```

It shows what it is going to do and asks for confirmation.
Then it installs everything that is missing:

* the system packages, using `sudo`
* a Python virtual environment with `west` in *zephyr_workspace/.venv*
* Zephyr, its modules, Python packages and binary blobs
* the Zephyr SDK with the toolchains for all boards and the unit tests
* the recorded flights in `flight_logs`, using Git LFS

A new installation downloads several GB, so it can take a while.
If something goes wrong, just run the script again.
Do not start it with `sudo`, it asks for your password when it is needed.

**Activate the virtual environment in every new terminal** before using `west`:

```bash
source ../.venv/bin/activate
```

<details> <summary> <b>Options of install.sh</b> </summary>

| Option | Description |
|---|---|
| `-n`, `--dry-run` | Only print what would be done |
| `-y`, `--yes` | Do not ask for confirmation |
| `-u`, `--update` | Switch all modules to the versions in `west.yml`, e.g. after `git pull` |
| `-t`, `--toolchain NAME` | Only install this toolchain, can be used repeatedly |
| `--sdk-base DIR` | Install the SDK in this directory instead of your home directory |
| `--skip-packages` | Do not install system packages, e.g. on other distros |
| `--skip-sdk` | Do not install the Zephyr SDK |

Without `--update`, the script does not change the versions in a workspace that
already has all modules.

</details>

<details> <summary> <b>Manual installation</b> </summary>

Use these steps if the script does not support your distro.
More information can be found in the
[Getting Started Guide](https://docs.zephyrproject.org/latest/develop/getting_started/index.html)
from the Zephyr project.

First, install the system dependencies.
On other distros, the packages can have different names.

Debian/Ubuntu:

```bash
sudo apt-get update
sudo apt-get install -y --no-install-recommends \
    git git-lfs cmake ninja-build gperf ccache dfu-util \
    device-tree-compiler wget python3-dev python3-venv python3-tk \
    xz-utils file make gcc libsdl2-dev libmagic1

# x86 specific
sudo apt-get install -y --no-install-recommends \
    gcc-multilib g++-multilib
```

Fedora:

```bash
sudo dnf install -y \
    git git-lfs cmake ninja-build gperf ccache dfu-util dtc wget which \
    python3-devel python3-tkinter xz file make gcc gcc-c++ \
    SDL2-devel file-libs

# x86 specific
sudo dnf install -y glibc-devel.i686 libstdc++-devel.i686
```

Then, run the following commands in the **\<aurora\>** dir.
Their order is important:

```bash
# Setup python virtual environment in the workspace
python3 -m venv ../.venv
source ../.venv/bin/activate

# Install west
python3 -m pip install west

# Initialize the zephyr workspace
west init --local .
west update

# Has to be done before the remaining commands
west packages pip --install
west zephyr-export

# Add the binary blobs
west blobs fetch

# Install the desired toolchains
west sdk install -t \
    riscv64-zephyr-elf \
    arm-zephyr-eabi \
    xtensa-espressif_esp32s3_zephyr-elf \
    x86_64-zephyr-elf

# Download the recorded flights
git lfs install --local
git lfs pull
```

</details>

### Container

After installing Docker or podman, build AURORA in the **\<aurora\>** dir:

```bash
# Build sensor_board for AUX-Core
./run.sh build

# Build for another board, or another application
./run.sh build -b micrometer@2/esp32s3/procpu
./run.sh build -b tel65/stm32wle5xx -a abby
```

The first call downloads the container image (more than 8 GB), Zephyr and its
modules, so it can take a while.
If the image cannot be downloaded, it is built on your computer instead.
The workspace is mounted into the container, so changes that you perform inside
the container will take effect outside and vice-versa.

Do not use `sudo` with `run.sh`.
If Docker does not work without it, follow the
[post-installation steps](https://docs.docker.com/engine/install/linux-postinstall/).

<details> <summary> <b>Commands and options of run.sh</b> </summary>

| Command | Description |
|---|---|
| `./run.sh build` | Build the application |
| `./run.sh menuconfig` | Open the menuconfig |
| `./run.sh shell` | Open a shell in the container |
| `./run.sh exec CMD` | Run any command, e.g. `./run.sh exec west update` |
| `./run.sh clean` | Delete all build output |
| `./run.sh container stop` | Stop the container, which otherwise keeps running |
| `./run.sh container rm` | Remove the container, the next command creates a new one |
| `./run.sh container rmi` | Remove the container and its images |

Docker is used if it is installed, otherwise podman.
Use `--engine` to select one of them.
All options are listed by `./run.sh --help`.

To change the defaults, create the file `aurora.env` next to `run.sh`:

```bash
ZEPHYR_BOARD="micrometer@2/esp32s3/procpu"
CONTAINER_ENGINE="podman"
```

**Good to know:**

* Every workspace has its own container.
* If `run.sh` warns that the container uses an older image, update it with
  `./run.sh container rm`.
  This discards everything you have installed in the container, but not your
  workspace.
* After changing `west.yml`, e.g. with `git pull`, update the modules with
  `./run.sh exec west update` and `./run.sh exec west blobs fetch`.
* Run `./run.sh clean` when you switch between native and container builds.
* Older versions of `run.sh` used a container called
  `auxspace-avionics-builder`.
  It is not used anymore.
  If you do not need anything in it, stop and remove it with
  `docker rm -f auxspace-avionics-builder`, or the same command with `podman`.

</details>

### Directory Structure

Both ways should leave a directory setup like so.
*.venv* only exists after the native setup:

```bash
zephyr_workspace
├── aurora
├── bootloader
├── modules
├── .venv
├── .west
└── zephyr
```

## :hammer: Build

The important directories in this project are

1. **\<zephyr_workspace\>**
2. **\<aurora\>**

If you created the workspace in **~/zephyr_workspace**, then **\<aurora\>** is at
**~/zephyr_workspace/aurora**.

The default target is the **AUX-Core** board (`core65`), which is based on an
ESP32-S3.
Run the following command from the **\<aurora\>** dir to build the
`sensor_board` application for it:

```bash
west build -p --sysbuild -b core65/esp32s3/procpu sensor_board
```

AUX-Core boots through MCUboot, so `--sysbuild` is required.
It builds the bootloader and the application together:

| File                                           | Description                      |
|------------------------------------------------|----------------------------------|
| `build/mcuboot/zephyr/zephyr.bin`              | MCUboot bootloader               |
| `build/sensor_board/zephyr/zephyr.signed.bin`  | Application image to be flashed  |
| `build/sensor_board/zephyr/zephyr.elf`         | Application with debug symbols   |

Other applications and boards are built similarly, e.g. the telemetry
application `abby` for AUX-Tel:

```bash
west build -p --sysbuild -b tel65/stm32wle5xx abby
```

The application's output is then found in `build/abby/zephyr/`.
Not every board uses `--sysbuild`, so see [Other Boards](#other-boards) for
board-specific instructions.

## :rocket: Deployment

This chapter shows how to deploy AURORA onto **AUX-Core**.
Run all commands from the **\<aurora\>** dir after building.

**note:** flashing from inside the docker container is currently
untested and unimplemented.

### West

Connect the board via USB-C and run:

```bash
west flash
```

This flashes MCUboot first and the application second.

### Esptool

If `west flash` does not work, put the board into download mode by holding
the `BOOT` button while powering it up.
Then flash both images at once using `esptool`, which is installed by
`west packages pip --install`:

```bash
# Replace /dev/ttyACM0 with the serial port of your board
esptool --chip esp32s3 -p /dev/ttyACM0 -b 921600 write-flash \
  0x0 build/mcuboot/zephyr/zephyr.bin \
  0x20000 build/sensor_board/zephyr/zephyr.signed.bin
```

Afterwards, power-cycle the board without holding `BOOT` to start the
application.

### Serial Console

The console and shell are available on the same USB-C connection.
Open them with a serial terminal of your choice, for example:

```bash
python3 -m serial.tools.miniterm /dev/ttyACM0 115200
```

### Other Boards

Flashing differs between boards, so follow the linked instructions:

| Board             | Build target                                              | Instructions                                                                        |
|-------------------|-----------------------------------------------------------|-------------------------------------------------------------------------------------|
| AUX-Core          | `core65/esp32s3/procpu`                                   | [core65.md](boards/auxspace/AUX-Core/esp32s3/doc/core65.md)                         |
| AUX-Tel           | `tel65/stm32wle5xx`                                       | [tel65.md](boards/auxspace/AUX-Tel/stm32wl/doc/tel65.md)                            |
| µMeter            | `micrometer/esp32s3/procpu`, `micrometer@2/esp32s3/procpu` | [micrometer.md](boards/auxspace/micrometer/esp32s3/doc/micrometer.md)              |
| sensor_board_v2   | `sensor_board_v2/rp2040`, `sensor_board_v2/rp2350a/hazard3` | [sensor_board_v2.md](boards/auxspace/sensor_board_v2/doc/sensor_board_v2.md)      |

**:warning: AUX-Tel:** read its instructions before flashing a new module.
AUX-Tel is flashed over SWD, and the first flash permanently erases the
module's factory firmware.

## :white_check_mark: Testing

Zephyr provides a testing environment called `twister`.
This repo adds twister compliant testcases under `tests/`:

```bash
# Native
west twister -T tests -v --inline-logs

# In the container
./run.sh exec west twister -T tests -v --inline-logs
```

**note:** Make sure to install the necessary toolchain for a given test!
e.g. the basic tests require `x86_64-zephyr-elf`.
`install.sh` installs it by default, unless you select other toolchains:

```bash
west sdk install -t x86_64-zephyr-elf
```

The container image for ARM computers does not include this toolchain.
