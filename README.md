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

Setup zephyr using either the docker container in this directory or follow the
[Getting Started Guide](https://docs.zephyrproject.org/latest/develop/getting_started/index.html)
from the Zephyr project.

### Native

First, create a workspace:

```bash
mkdir zephyr_workspace && cd zephyr_workspace
```

Then, install the system dependencies for your distro:

<details> <summary> <b>Debian/Ubuntu packages (x86)</b> </summary>

```bash
sudo apt install --no-install-recommends git cmake ninja-build gperf \
  ccache dfu-util device-tree-compiler wget python3-dev python3-venv python3-tk \
  xz-utils file make gcc libsdl2-dev libmagic1

# x86 specific
sudo apt-get install -y --no-install-recommends \
    gcc-multilib g++-multilib
```

</details>

<details> <summary> <b>Fedora packages</b> </summary>

```bash
sudo dnf install -y \
    git cmake ninja-build gperf \
    ccache dfu-util dtc wget python3-devel python3-virtualenv python3-tkinter \
    xz file make gcc gcc-c++ glibc-devel.i686 libstdc++-devel.i686 \
    SDL2-devel file-libs
```

</details>

Using a python virtualenv, install west, zephyr's pythondependencies and
the zephyr sdk with the required toolchains:

```bash
# Setup python virtual environment
python3 -m venv .venv
source .venv/bin/activate

# Install west
python3 -m pip install west

# Initialize the zephyr workspace
west init -m https://github.com/AUXSPACEeV/aurora --mr main .
cd aurora
west update
west zephyr-export
west packages pip --install

# Install the desired toolchains
west sdk install -t \
    riscv64-zephyr-elf \
    arm-zephyr-eabi \
    xtensa-espressif_esp32s3_zephyr-elf \
    x86_64-zephyr-elf

# Add the binary blobs
west blobs fetch
```

This should leave a directory setup like so:

```bash
zephyr_workspace
├── aurora
├── modules
├── .venv
├── .west
└── zephyr
```

### Docker

<details> <summary> <b>Docker setup guide</b> </summary>

**Build Dependencies**

If you don't want to install all Zephyr dependencies by yourself and system-wide,
this repository also comes with a configured docker container.

To install docker, head to the
[docker install instructions](https://docs.docker.com/engine/install/),
select your distro and follow the instructions.

[podman](https://podman.io/docs/installation)
also works for this project and can be selected using the `--engine`
option in the `run.sh` wrapper.

**Directory setup**

Create a workspace and add the aurora app to it:

```bash
mkdir zephyr_workspace
cd zephyr_workspace
git clone -b main https://github.com/AUXSPACEeV/aurora.git aurora
cd aurora
```

**Container and Zephyr Workspace**

After installing docker, all requirements are met to run the setup:

```bash
# Open a shell in the development container for the AUX-Core board
./run.sh -b core65/esp32s3/procpu shell

# Inside the container: add the binary blobs (required for the ESP32-S3)
west blobs fetch
```

**note:** This can take a long time, since the docker container is quite big
and ghcr.io is rather slow.
Build the container yourself with the `--rebuild` option or just use `CTRL + C`
when the container is being pulled.

The Zephyr workspace is configured to be at *$(pwd)/..*.
Zephyr itself is then found at *zephyr_workspace/zephyr* and this
application at *zephyr_workspace/aurora*.

This should leave a directory setup like so:

```bash
zephyr_workspace
├── aurora
├── modules
├── .west
└── zephyr
```

*zephyr_workspace* is mounted into the container, so changes that you perform
inside the container will take effect outside and vice-versa.

Run `west update` in *zephyr_workspace/aurora* to update modules, followed by
`west blobs fetch` to make sure the binary blobs are still in place.

</details>

## :hammer: Build

The important directories in this project are

1. **\<zephyr_workspace\>**
2. **\<aurora\>**

If you ran
`west init -m https://github.com/AUXSPACEeV/aurora --mr main .`
in **~/zephyr_workspace** then **\<aurora\>** will be at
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
# In docker:
west twister -T tests -v --inline-logs
```

**note:** Make sure to install the necessary toolchain for a given test!
e.g. the basic tests require `x86_64-zephyr-elf`:

```bash
west sdk install -t x86_64-zephyr-elf
```
