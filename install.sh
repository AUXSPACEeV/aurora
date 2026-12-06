#!/usr/bin/env bash
#
# Set up everything that is needed to build AURORA without a container
#
# Copyright (c) 2026 Auxspace e.V.
# SPDX-License-Identifier: Apache-2.0
#

set -e

################################################################################
# Variables and constants                                                      #
################################################################################

THISDIR="$(dirname -- "$(readlink -f -- "$0")")"
WORKSPACE="$(dirname -- "$THISDIR")"
VENV="$WORKSPACE/.venv"

# Keep in sync with PYTHON_MINIMUM_REQUIRED in zephyr/cmake/modules/python.cmake
PYTHON_MIN_MINOR=12

DEFAULT_TOOLCHAINS=(
    arm-zephyr-eabi
    riscv64-zephyr-elf
    x86_64-zephyr-elf
    xtensa-espressif_esp32s3_zephyr-elf
)

DEBIAN_PACKAGES=(
    git git-lfs cmake ninja-build gperf ccache dfu-util device-tree-compiler
    wget python3-dev python3-venv python3-tk xz-utils file make gcc
    libsdl2-dev libmagic1
)
DEBIAN_PACKAGES_X86=(gcc-multilib g++-multilib)

# which is required by the setup of the Zephyr SDK
FEDORA_PACKAGES=(
    git git-lfs cmake ninja-build gperf ccache dfu-util dtc wget which
    python3-devel python3-tkinter xz file make gcc gcc-c++ SDL2-devel file-libs
)
FEDORA_PACKAGES_X86=(glibc-devel.i686 libstdc++-devel.i686)

ASSUME_YES=0
DRY_RUN=0
INSTALL_PACKAGES=1
INSTALL_SDK=1
SDK_BASE=""
TOOLCHAINS=()
UPDATE=0

# shellcheck source=scripts/lib/log.sh
source "$THISDIR/scripts/lib/log.sh"

################################################################################
# Functions                                                                    #
################################################################################

function print_help() {
    cat << HELP
Usage:
  $0 [OPTIONS]

Set up everything that is needed to build AURORA without a container:

  1. System packages (Debian, Ubuntu, Fedora and distros based on Fedora,
     e.g. Nobara). Asks for your password with sudo, but only if packages are
     missing.
  2. A Python virtual environment with west in
     $VENV
  3. The Zephyr workspace in
     $WORKSPACE
  4. The Python packages and binary blobs that Zephyr needs.
  5. The Zephyr SDK with the toolchains for all boards and the unit tests.

Can be run again at any time, e.g. after it was interrupted. It only adds what
is missing. The versions in a complete workspace are only changed by --update.

Options:
  -h, --help             Print this help text.
  -n, --dry-run          Only print what would be done.
      --sdk-base DIR     Install the SDK in DIR/zephyr-sdk-<version>.
                         Default: your home directory
      --skip-packages    Do not install system packages.
      --skip-sdk         Do not install the Zephyr SDK.
  -t, --toolchain NAME   Only install this toolchain. Can be used repeatedly.
                         Default: ${DEFAULT_TOOLCHAINS[0]}
$(printf '                                  %s\n' "${DEFAULT_TOOLCHAINS[@]:1}")
  -u, --update           Switch all modules to the versions in west.yml.
  -y, --yes              Do not ask for confirmation. sudo can still ask for
                         your password.
HELP
}

function die() {
    log_err "$@"
    exit 1
}

# Usage: need_value "$@", with the option and everything after it
function need_value() {
    if [ $# -lt 2 ] || [ -z "$2" ]; then
        die "Option $1 needs a value. See '$0 --help'."
    fi
}

function run() {
    echo "+ $*"
    if [ "$DRY_RUN" = "0" ]; then
        "$@"
    fi
}

function run_as_root() {
    if [ "$(id -u)" -eq 0 ]; then
        run "$@"
    elif [ "$DRY_RUN" = "1" ] || command -v sudo > /dev/null 2>&1; then
        run sudo "$@"
    else
        die "sudo is not installed. Run this as root, then start this script" \
            "again: $*"
    fi
}

# Set DISTRO to debian, fedora, or unsupported.
function detect_distro() {
    local ids="" platform=""

    if [ -r /etc/os-release ]; then
        # shellcheck source=/dev/null
        ids="$(. /etc/os-release && echo "$ID $ID_LIKE")"
        # shellcheck source=/dev/null
        platform="$(. /etc/os-release && echo "$PLATFORM_ID")"
    fi

    # Not every distro that is similar to Fedora has all of the packages, e.g.
    # RHEL. Fedora and the distros that are built on its repositories, e.g.
    # Nobara, have a PLATFORM_ID like platform:f44. RHEL and its clones have
    # platform:el9, so they are not accepted.
    case " $ids " in
        *" debian "* | *" ubuntu "*) DISTRO="debian" ;;
        " fedora "*) DISTRO="fedora" ;;
        *" fedora "*)
            case "$platform" in
                platform:f[0-9]*) DISTRO="fedora" ;;
                *) DISTRO="unsupported" ;;
            esac
            ;;
        *) DISTRO="unsupported" ;;
    esac
}

function is_x86() {
    [ "$(uname -m)" = "x86_64" ]
}

# Print all packages that are not installed yet.
function missing_packages() {
    local package

    for package in "${PACKAGES[@]}"; do
        if [ "$DISTRO" = "fedora" ]; then
            rpm -q "$package" > /dev/null 2>&1 \
                || rpm -q --whatprovides "$package" > /dev/null 2>&1 \
                || echo "$package"
        else
            # On newer versions, some libraries are only provided by a package
            # with a different name, e.g. libmagic1t64.
            dpkg-query -W -f '${db:Status-Abbrev} ${Package} ${Provides}\n' \
                2> /dev/null \
                | grep -qE "^ii .*(^|[ ,])${package//+/\\+}([ ,(]|\$)" \
                || echo "$package"
        fi
    done
}

function install_packages() {
    local -a missing=()
    local package

    PACKAGES=()
    case "$DISTRO" in
        debian)
            PACKAGES=("${DEBIAN_PACKAGES[@]}")
            if is_x86; then
                PACKAGES+=("${DEBIAN_PACKAGES_X86[@]}")
            fi
            ;;
        fedora)
            PACKAGES=("${FEDORA_PACKAGES[@]}")
            if is_x86; then
                PACKAGES+=("${FEDORA_PACKAGES_X86[@]}")
            fi
            ;;
    esac

    while IFS= read -r package; do
        missing+=("$package")
    done < <(missing_packages)

    if [ ${#missing[@]} -eq 0 ]; then
        log_info "All system packages are already installed."
        return 0
    fi

    log_info "Installing missing system packages ..."
    if [ "$DISTRO" = "fedora" ]; then
        run_as_root dnf install -y "${missing[@]}"
    else
        run_as_root apt-get update
        # Otherwise, packages such as tzdata can ask questions. Set with env,
        # because sudo does not pass it on.
        run_as_root env DEBIAN_FRONTEND=noninteractive \
            apt-get install -y --no-install-recommends "${missing[@]}"
    fi
}

function python_is_supported() {
    "$1" -c "import sys; sys.exit(sys.version_info < (3, $PYTHON_MIN_MINOR))" \
        > /dev/null 2>&1
}

# Set PYTHON to a Python version that is new enough.
function find_python() {
    local candidate

    for candidate in python3 python3.14 python3.13 python3.12; do
        if python_is_supported "$candidate"; then
            PYTHON="$candidate"
            return 0
        fi
    done

    return 1
}

function check_python() {
    if ! find_python; then
        die "Python 3.$PYTHON_MIN_MINOR or newer is required. If your distro" \
            "does not have it, use the container instead (see README.md)."
    fi
}

function check_workspace() {
    local topdir manifest

    if [ -f "$WORKSPACE/.west/config" ]; then
        manifest="$(sed -n 's/^path *= *//p' "$WORKSPACE/.west/config" \
            | head -n 1)"
        if [ "$manifest" != "$(basename -- "$THISDIR")" ]; then
            die "$WORKSPACE is already the workspace of another project" \
                "($manifest). Move $THISDIR to a new, empty directory."
        fi
        return 0
    fi

    # west does not allow a workspace inside of another one
    topdir="$(dirname -- "$WORKSPACE")"
    while [ "$topdir" != "/" ]; do
        if [ -d "$topdir/.west" ]; then
            die "$WORKSPACE is inside of another workspace ($topdir)." \
                "Move it somewhere else."
        fi
        topdir="$(dirname -- "$topdir")"
    done
}

function confirm() {
    local answer

    echo "This sets up AURORA in $WORKSPACE"
    if [ "$INSTALL_PACKAGES" = "1" ]; then
        echo "  - Missing system packages are installed with sudo."
    fi
    if [ "$INSTALL_SDK" = "1" ]; then
        echo "  - The Zephyr SDK is installed in ${SDK_BASE:-$HOME}," \
            "if it is missing."
        echo "  - A new installation downloads several GB and needs about" \
            "10 GB of disk space."
    fi
    if [ "$UPDATE" = "1" ]; then
        echo "  - All modules are switched to the versions in west.yml."
    fi

    if [ "$ASSUME_YES" = "1" ] || [ "$DRY_RUN" = "1" ]; then
        return 0
    fi

    if [ ! -t 0 ]; then
        die "Cannot ask for confirmation. Use --yes to continue without it."
    fi

    read -r -p "Continue? [y/N] " answer
    case "$answer" in
        [yY] | [yY][eE][sS]) ;;
        *)
            echo "Nothing has been changed."
            exit 0
            ;;
    esac
}

function setup_venv() {
    if [ -e "$VENV" ]; then
        if ! python_is_supported "$VENV/bin/python3"; then
            die "$VENV is broken or uses an old version of Python. Remove" \
                "it, then start this script again."
        fi
        log_info "Using the existing virtual environment."
    else
        log_info "Creating the virtual environment ..."
        run "$PYTHON" -m venv "$VENV"
    fi

    # Same as 'source .venv/bin/activate'
    export VIRTUAL_ENV="$VENV"
    export PATH="$VENV/bin:$PATH"

    if [ ! -x "$VENV/bin/west" ]; then
        run "$VENV/bin/python3" -m pip install west
    fi
}

function setup_workspace() {
    if [ ! -f "$WORKSPACE/.west/config" ]; then
        log_info "Creating the workspace ..."
        run west init --local "$THISDIR"
    fi

    # Listing the commits fails if a module is missing
    if [ "$UPDATE" = "0" ] && [ -x "$VENV/bin/west" ] \
        && west list -f '{name} {sha}' > /dev/null 2>&1; then
        log_info "The workspace already has all modules. Use --update to" \
            "switch them to the versions in west.yml."
    else
        log_info "Downloading the modules ..."
        run west update
    fi

    # First, because the commands below need some of these packages
    log_info "Installing the Python packages ..."
    run west packages pip --install
    run west zephyr-export

    log_info "Downloading missing binary blobs ..."
    run west blobs fetch
}

function setup_sdk() {
    local -a args=()

    if [ -n "$SDK_BASE" ]; then
        run mkdir -p "$SDK_BASE"
        args+=(--install-base "$SDK_BASE")
    fi

    log_info "Installing missing parts of the Zephyr SDK ..."
    run west sdk install "${args[@]}" --gnu-toolchains "${TOOLCHAINS[@]}"
}

# Only needed for the recorded flights, so a failure is not fatal.
function setup_lfs() {
    if ! git lfs version > /dev/null 2>&1; then
        log_warn "git-lfs is not installed, so the recorded flights in" \
            "flight_logs are not available."
        return 0
    fi

    log_info "Downloading the recorded flights ..."
    if ! run git lfs install --local || ! run git lfs pull; then
        log_warn "Could not download the recorded flights in flight_logs." \
            "To try again, run 'git lfs pull'."
    fi
}

function print_next_steps() {
    echo
    if [ "$DRY_RUN" = "1" ]; then
        echo "Dry run: nothing has been changed."
        return 0
    fi

    cat << NEXT
AURORA is ready. To build it for AUX-Core, run:

  cd "$THISDIR"
  source "$VENV/bin/activate"
  west build -p --sysbuild -b core65/esp32s3/procpu sensor_board

Activate the virtual environment in every new terminal.
NEXT

    if [ "$(id -u)" -ne 0 ] && getent group dialout > /dev/null 2>&1 \
        && ! id -nG | grep -qw dialout; then
        cat << NEXT

Your user may not be allowed to flash boards over USB. If flashing fails with
"Permission denied", run this command, then log out and in again:

  sudo usermod -aG dialout "\$USER"
NEXT
    fi
}

################################################################################
# Commandline arg parser                                                       #
################################################################################

while [ $# -gt 0 ]; do
    case "$1" in
        -h | --help)
            print_help
            exit 0
            ;;
        -n | --dry-run)
            DRY_RUN=1
            shift
            ;;
        --sdk-base)
            need_value "$@"
            SDK_BASE="$2"
            shift 2
            ;;
        --skip-packages)
            INSTALL_PACKAGES=0
            shift
            ;;
        --skip-sdk)
            INSTALL_SDK=0
            shift
            ;;
        -t | --toolchain)
            need_value "$@"
            TOOLCHAINS+=("$2")
            shift 2
            ;;
        -u | --update)
            UPDATE=1
            shift
            ;;
        -y | --yes)
            ASSUME_YES=1
            shift
            ;;
        *)
            die "No such option: $1. See '$0 --help'."
            ;;
    esac
done

if [ ${#TOOLCHAINS[@]} -eq 0 ]; then
    TOOLCHAINS=("${DEFAULT_TOOLCHAINS[@]}")
fi

# West is started in another directory
case "$SDK_BASE" in
    "" | /*) ;;
    *) SDK_BASE="$PWD/$SDK_BASE" ;;
esac

################################################################################
# Main                                                                         #
################################################################################

if [ "$(id -u)" -eq 0 ] && [ -n "$SUDO_USER" ]; then
    die "Do not start this script with sudo. It asks for your password when" \
        "it is needed."
fi

# Everything that can be checked is checked before the first change
detect_distro
if [ "$INSTALL_PACKAGES" = "1" ] && [ "$DISTRO" = "unsupported" ]; then
    die "Only Debian, Ubuntu, Fedora and distros based on Fedora are" \
        "supported. Install the packages listed in README.md yourself and use" \
        "--skip-packages, or use the container."
fi

# Otherwise, it is installed with the system packages
if [ "$INSTALL_PACKAGES" = "0" ] || command -v python3 > /dev/null 2>&1; then
    check_python
fi

check_workspace

if [ -n "$ZEPHYR_SDK_INSTALL_DIR" ] && [ ! -d "$ZEPHYR_SDK_INSTALL_DIR" ]; then
    log_warn "ZEPHYR_SDK_INSTALL_DIR is set to $ZEPHYR_SDK_INSTALL_DIR, which" \
        "does not exist. Builds will fail until you unset it."
    unset ZEPHYR_SDK_INSTALL_DIR
fi

confirm

cd "$THISDIR"

if [ "$INSTALL_PACKAGES" = "1" ]; then
    install_packages
fi

if [ "$DRY_RUN" = "0" ]; then
    check_python
else
    PYTHON="${PYTHON:-python3}"
fi

setup_venv
setup_workspace

if [ "$INSTALL_SDK" = "1" ]; then
    setup_sdk
fi

setup_lfs
print_next_steps
