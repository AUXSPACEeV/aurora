#!/usr/bin/env bash
#
# Analyze the firmware with the real Kconfig and devicetree of its builds, using
# CodeChecker. The builds are only configured, not compiled.
#
# Zephyr's own integration (ZEPHYR_SCA_VARIANT=codechecker) is not used, because
# it ignores it when an analyzer fails.
#
# Copyright (c) 2026 Auxspace e.V.
# SPDX-License-Identifier: Apache-2.0
#

set -e

SELF="$(readlink -f -- "$0")"
cd -- "$(dirname -- "$SELF")/.."
# shellcheck source=scripts/lib/log.sh
source scripts/lib/log.sh

OUT="$PWD/build-analyze"
SOURCE_DIRS=(abby drivers include lib sensor_board)

# Together, these contain nearly all C files. The tests are for code that the
# applications do not use. The application is always the last argument.
declare -A BUILDS=(
    [native_sim]="-b native_sim sensor_board"
    [core65]="--sysbuild -b core65/esp32s3/procpu sensor_board"
    [micrometer]="--sysbuild -b micrometer@2/esp32s3/procpu sensor_board"
    [rpi_pico]="-b rpi_pico/rp2040/w -S sim -S nodisk sensor_board"
    [tel65]="--sysbuild -b tel65/stm32wle5xx abby"
    [data-convert]="-b qemu_x86 -T tests/lib/data/aurora.lib.data.convert"
    [data-bin_fs]="-b qemu_x86 -T tests/lib/data/aurora.lib.data.bin_fs"
    [mgmt]="-b qemu_x86 tests/lib/mgmt"
    [pad_link]="-b native_sim/native/64 tests/lib/pad_link"
    [state-image]="-b native_sim/native/64 -T tests/lib/state_retain/aurora.lib.state_retain.image"
    [state-rbf]="-b native_sim/native/64 -T tests/lib/state_retain/aurora.lib.state_retain.rbf"
    [telemetry]="-b qemu_x86 tests/lib/telemetry"
)

# Build directory of the application, without the bootloader
function app_dir() {
    local args="${BUILDS[$1]}"
    [[ "$args" == --sysbuild* ]] && echo "$OUT/$1/${args##* }" || echo "$OUT/$1"
}

# Configure a build and generate its headers
function configure() {
    local log="$OUT/$1.log"
    # shellcheck disable=SC2086 # the arguments have to be split
    if ! { west build --cmake-only -p -d "$OUT/$1" ${BUILDS[$1]} &&
        ninja -j2 -C "$(app_dir "$1")" offsets_h syscall_list_h_target; } &> "$log"; then
        log_err "Could not configure $1:"
        cat "$log" >&2
        return 1
    fi
}

function analyze() {
    local dir compiler config=clang
    dir="$(app_dir "$1")"
    compiler="$(sed -n 's/^CMAKE_C_COMPILER:[A-Z]*=//p' "$dir/CMakeCache.txt")"
    if [[ "$compiler" == *xtensa* ]]; then
        config=gcc
        local -x CC_ANALYZER_BIN="gcc:$compiler"
    fi
    CodeChecker analyze "$dir/compile_commands.json" --clean \
        --output "$OUT/reports/$1" --config "scripts/codechecker/$config.yml" \
        --skip "$OUT/skip" --drop-reports-from-skipped-files \
        -j2 &> "$OUT/$1.log" || {
        log_err "Could not analyze $1:"
        cat "$OUT/$1.log" >&2
        return 1
    }
}

# Used below, to run the builds in parallel
if [ "$1" = "--single" ]; then
    configure "$2"
    analyze "$2"
    log_info "Analyzed $2"
    exit 0
fi

for name in "$@"; do
    if [ -z "${BUILDS[$name]}" ]; then
        log_err "No such build: $name. Available: ${!BUILDS[*]}"
        exit 1
    fi
done
[ $# -gt 0 ] || set -- "${!BUILDS[@]}"

rm -rf "$OUT/reports"
mkdir -p "$OUT/reports"
{ printf "+$PWD/%s/*\n" "${SOURCE_DIRS[@]}"; echo "-*"; } > "$OUT/skip"

log_info "Analyzing $# builds ..."
if ! printf "%s\n" "$@" | xargs -P $((($(nproc) + 1) / 2)) -I{} "$SELF" --single {}; then
    log_err "Not all builds could be analyzed."
    exit 1
fi

git ls-files "${SOURCE_DIRS[@]/%/\/*.c}" | while read -r file; do
    grep -qsF "$PWD/$file\"" "$OUT"/{*,*/*}/compile_commands.json ||
        log_warn "Not part of any build, so not analyzed: $file"
done

CodeChecker parse "$OUT"/reports/*
