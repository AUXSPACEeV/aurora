#!/usr/bin/env bash
#
# Check the code style and run the static analysis that needs no Zephyr
# workspace. See scripts/analyze.sh for the analysis of the actual builds.
#
# Copyright (c) 2026 Auxspace e.V.
# SPDX-License-Identifier: Apache-2.0
#

set -e

THISDIR="$(dirname -- "$(readlink -f -- "$0")")"
declare -r THISDIR

# shellcheck source=scripts/lib/log.sh
source "$THISDIR/lib/log.sh"

cd -- "$THISDIR/.."

ALL_CHECKS=(format cppcheck shellcheck ruff)
BASE="${LINT_BASE:-"origin/main"}"
FIX=""

function print_help() {
    cat << HELP
Usage:
  $0 [OPTIONS] [CHECK...]

Checks (default: all):
  format      clang-format, only on lines that changed since BASE
  cppcheck    Static analysis of the C code
  shellcheck  Static analysis of the shell scripts
  ruff        Static analysis of the Python code

Options:
  -b, --base BASE  Commit or branch that 'format' compares with.
                   Default: ${BASE}
      --fix        Let 'format' and 'ruff' fix the files.
  -h, --help       Print this help text.

Install the tools with 'pip install -r scripts/requirements-lint.txt'.
HELP
}

# The existing code is not formatted with clang-format, so that only changed
# lines are checked.
function check_format() {
    local base
    base="$(git merge-base "$BASE" HEAD)" || return 1

    if [ -n "$FIX" ]; then
        # Exits with 1 if it changed something
        git clang-format --force --extensions c,h "$base" || [ $? -eq 1 ]
    else
        git clang-format --diff --extensions c,h "$base"
    fi
}

# --force checks all combinations of #ifdefs instead of only the first 12.
function check_cppcheck() {
    cppcheck --quiet --force -j "$(nproc)" --error-exitcode=1 \
        --std=c11 --enable=warning,performance,portability \
        --library=posix --library=scripts/cppcheck/zephyr.cfg \
        --inline-suppr -Iinclude \
        abby drivers lib sensor_board
}

function check_shellcheck() {
    shellcheck -x run.sh install.sh scripts/*.sh scripts/lib/*.sh \
        container/entrypoint
}

function check_ruff() {
    ruff check ${FIX:+--fix} .
}

CHECKS=()
while [ $# -gt 0 ]; do
    case "$1" in
        -b | --base)
            if [ -z "$2" ]; then
                log_err "Option $1 needs a value."
                exit 1
            fi
            BASE="$2"
            shift 2
            ;;
        --fix)
            FIX=1
            shift
            ;;
        -h | --help)
            print_help
            exit 0
            ;;
        format | cppcheck | shellcheck | ruff)
            CHECKS+=("$1")
            shift
            ;;
        *)
            log_err "No such option or check: $1. See '$0 --help'."
            exit 1
            ;;
    esac
done

if [ ${#CHECKS[@]} -eq 0 ]; then
    CHECKS=("${ALL_CHECKS[@]}")
fi

FAILED=()
for check in "${CHECKS[@]}"; do
    log_info "Running $check ..."
    "check_$check" || FAILED+=("$check")
done

if [ ${#FAILED[@]} -gt 0 ]; then
    log_err "Failed: ${FAILED[*]}"
    exit 1
fi
log_info "All checks passed."
