#!/usr/bin/env bash
#
# Build an AURORA application with the GCC static analyzer enabled for
# aurora code only (see cmake/gcc_analyzer.cmake) and report the findings.
# Works for every board, including ESP32 (Xtensa), which clang cannot parse.
#
# Copyright (c) 2026 Auxspace e.V.
# SPDX-License-Identifier: Apache-2.0
#

set -eo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
AURORA_DIR="$(cd "${SCRIPT_DIR}/../.." && pwd)"
# shellcheck source=../lib/log.sh
source "${SCRIPT_DIR}/../lib/log.sh"

function print_help() {
    cat << HELP
Usage:
  $0 [OPTIONS] -b BOARD [-- EXTRA_CMAKE_ARGS...]

Build an application with -fanalyzer on aurora sources and write a SARIF
report of the findings in aurora code.

Options:
  -a, --app APP      Application directory, relative to the aurora checkout.
                     Default: sensor_board
  -b, --board BOARD  Board to build for, e.g. micrometer@2/esp32s3/procpu.
  -d, --build-dir DIR
                     Build directory. Default: build-sca-gcc/<app>/<board>
      --sysbuild     Build with sysbuild (needed for the ESP32 and tel65
                     boards, as in sample.yaml).
      --fail         Exit with status 2 if there are findings.
  -h, --help         Print this help text.

Everything after '--' is passed to CMake, for example
  -- -DEXTRA_CONF_FILE=debug.conf
HELP
}

APP="sensor_board"
BOARD=""
BUILD_DIR=""
SYSBUILD=()
REPORT_ARGS=()
CMAKE_ARGS=()

while [ $# -gt 0 ]; do
    case "$1" in
        -a|--app) APP="$2"; shift 2 ;;
        -b|--board) BOARD="$2"; shift 2 ;;
        -d|--build-dir) BUILD_DIR="$2"; shift 2 ;;
        --sysbuild) SYSBUILD=(--sysbuild); shift ;;
        --fail) REPORT_ARGS+=(--fail); shift ;;
        -h|--help) print_help; exit 0 ;;
        --) shift; CMAKE_ARGS=("$@"); break ;;
        *) log_err "Unknown argument: $1"; print_help >&2; exit 1 ;;
    esac
done

if [ -z "$BOARD" ]; then
    log_err "A board is required (-b)."
    exit 1
fi

BUILD_DIR="${BUILD_DIR:-${AURORA_DIR}/build-sca-gcc/${APP}/${BOARD//[\/@]/_}}"

log_info "Building ${APP} for ${BOARD} with the GCC analyzer into ${BUILD_DIR}"
# USE_CCACHE=0: ccache does not handle GCC's SARIF output files.
west build -p always "${SYSBUILD[@]}" -b "$BOARD" -d "$BUILD_DIR" \
    "${AURORA_DIR}/${APP}" -- \
    -DAURORA_GCC_ANALYZER=1 -DUSE_CCACHE=0 "${CMAKE_ARGS[@]}"

"${SCRIPT_DIR}/gcc_analyzer_report.py" "${REPORT_ARGS[@]}" "$BUILD_DIR"
