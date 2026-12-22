#!/usr/bin/env bash
#
# Zephyr application build script
#
# Author: Maximilian Stephan @ Auxspace e.V.
# Copyright (c) 2024-2026 Auxspace e.V.
#

set -e

################################################################################
# Functions                                                                    #
################################################################################

function print_help() {
    cat << HELP
Usage:
  $0 [OPTIONS] COMMAND

Build AURORA in a docker or podman container.

Commands:
  build                  Build the application.
  clean                  Delete all build output. Does not need a container.
  menuconfig             Open the menuconfig.
  shell                  Open a shell in the container.
  exec CMD [ARGS...]     Run a command in the container. Everything after
                         'exec' belongs to the command.
  container CMD          Manage the container of this workspace:
                           build      Get the image, and adapt it to your user.
                           start|run  Start the container.
                           stop       Stop the container.
                           rm         Remove the container. The next command
                                      creates a new one.
                           rmi        Remove the container and its images.

Options:
  -a, --app APP          Application to build.
                         Default: ${ZEPHYR_APPLICATION}
  -b, --board BOARD      Board to build for.
                         Default: ${ZEPHYR_BOARD}
      --container-dir DIR
                         Use a custom container directory.
                         Default: ${CONTAINER_DIR}
      --container-tag TAG
                         Use a specific version of the image.
                         Default: ${CONTAINER_TAG:-"the one in the container directory"}
  -e, --engine ENGINE    Use docker or podman.
                         Default: ${CONTAINER_ENGINE:-"docker if installed, otherwise podman"}
  -h, --help             Print this help text.
  -l, --log-level LEVEL  -1: off, $LOG_LEVEL_ERR: errors, $LOG_LEVEL_WARN: warnings, $LOG_LEVEL_INFO: info, $LOG_LEVEL_DEBUG: debug
                         Default: ${LOG_LEVEL}
      --rebuild          Build the image instead of downloading it.
  -v, --verbose          Same as '--log-level $LOG_LEVEL_DEBUG', and print every command
                         of this script.

The container keeps running in the background. Stop it with
'$0 container stop'.

Defaults can be changed in the file 'aurora.env' next to this script, e.g. with
ZEPHYR_BOARD="micrometer@2/esp32s3/procpu".
HELP
}

function usage_error() {
    log_err "$@"
    log_err "See '$0 --help'."
    exit 1
}

# Usage: need_value "$@", with the option and everything after it
function need_value() {
    if [ $# -lt 2 ] || [ -z "$2" ]; then
        usage_error "Option $1 needs a value."
    fi
}

function set_command() {
    if [ -n "$COMMAND" ]; then
        usage_error "Only one command is allowed, but got" \
            "\"$COMMAND\" and \"$1\"."
    fi
    COMMAND="$1"
}

# Works without a container, so that it does not have to be downloaded first.
function clean() {
    local dir="${AURORA_APPLICATION_DIR:?}"

    log_info "Cleaning $dir ..."
    rm -rf "$dir/build" "$dir/build-analyze" "$dir/.cache" "$dir"/twister-out*
}

################################################################################
# Includes                                                                     #
################################################################################

THISDIR="$(dirname -- "$(readlink -f -- "$0")")"
declare -x -r THISDIR

# Environment from file, before the libraries set their defaults
if [ -f "$THISDIR/aurora.env" ]; then
    # shellcheck source=/dev/null
    source "$THISDIR/aurora.env"
fi

# shellcheck source=scripts/lib/log.sh
source "$THISDIR/scripts/lib/log.sh"
# shellcheck source=scripts/lib/container.sh
source "$THISDIR/scripts/lib/container.sh"

################################################################################
# Variables and constants                                                      #
################################################################################

# Zephyr config
AURORA_APPLICATION_DIR="${AURORA_APPLICATION_DIR:-"$THISDIR"}"
ZEPHYR_APPLICATION="${ZEPHYR_APPLICATION:-"sensor_board"}"
ZEPHYR_WORKSPACE="${ZEPHYR_WORKSPACE:-"$(dirname -- "$THISDIR")"}"
ZEPHYR_BOARD="${ZEPHYR_BOARD:-"core65/esp32s3/procpu"}"

COMMAND=""
COMMAND_ARGS=()

################################################################################
# Commandline arg parser                                                       #
################################################################################

while [ $# -gt 0 ]; do
    case "$1" in
        -a | --app)
            need_value "$@"
            ZEPHYR_APPLICATION="$2"
            shift 2
            ;;
        -b | --board)
            need_value "$@"
            ZEPHYR_BOARD="$2"
            shift 2
            ;;
        --container-dir)
            need_value "$@"
            CONTAINER_DIR="$2"
            shift 2
            ;;
        --container-tag)
            need_value "$@"
            CONTAINER_TAG="$2"
            shift 2
            ;;
        -e | --engine)
            need_value "$@"
            CONTAINER_ENGINE="$2"
            shift 2
            ;;
        -h | --help)
            print_help
            exit 0
            ;;
        -l | --log-level)
            need_value "$@"
            case "$2" in
                -1 | 0 | 1 | 2 | 3) LOG_LEVEL="$2" ;;
                *) usage_error "Invalid log level: $2" ;;
            esac
            shift 2
            ;;
        --rebuild)
            REBUILD_CONTAINER_IMAGE="1"
            shift
            ;;
        -v | --verbose)
            set -x
            LOG_LEVEL=$LOG_LEVEL_DEBUG
            shift
            ;;
        -*)
            usage_error "No such option: $1"
            ;;
        build | clean | menuconfig | shell)
            set_command "$1"
            shift
            ;;
        container)
            set_command "$1"
            case "$2" in
                build | rm | rmi | run | start | stop) ;;
                "") usage_error "No container command has been given." ;;
                *) usage_error "No such container command: $2" ;;
            esac
            COMMAND_ARGS=("$2")
            shift 2
            ;;
        exec)
            set_command "$1"
            shift
            if [ $# -eq 0 ]; then
                usage_error "No command to execute has been given."
            fi
            COMMAND_ARGS=("$@")
            break
            ;;
        *)
            usage_error "No such command: $1"
            ;;
    esac
done

if [ -z "$COMMAND" ]; then
    usage_error "No command specified."
fi

################################################################################
# Main                                                                         #
################################################################################

if [ "$COMMAND" = "clean" ]; then
    clean
    exit 0
fi

# run entrypoint directly if in container
if [ -x /sbin/entrypoint ]; then
    if [ "$COMMAND" = "container" ]; then
        usage_error "Containers cannot be managed from inside the container."
    fi
    export AURORA_APPLICATION_DIR ZEPHYR_APPLICATION ZEPHYR_BOARD
    export ZEPHYR_WORKSPACE
    exec /sbin/entrypoint "$COMMAND" "${COMMAND_ARGS[@]}"
fi

init_container_config

if [ "$COMMAND" = "container" ]; then
    do_container "${COMMAND_ARGS[@]}"
else
    exec_in_container "$COMMAND" "${COMMAND_ARGS[@]}"
fi
