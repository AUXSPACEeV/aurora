#!/usr/bin/env bash
#
# Run CodeChecker (clang static analyzer + clang-tidy) on an existing Zephyr
# build of AURORA and export HTML and SARIF reports.
#
# This calls CodeChecker on compile_commands.json directly instead of using
# Zephyr's ZEPHYR_SCA_VARIANT=codechecker: that variant always passes a
# cppcheck option and fails when cppcheck is not installed.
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
  $0 [OPTIONS] BUILD_DIR

Analyze the aurora sources of a Zephyr build with CodeChecker.

BUILD_DIR is a 'west build' directory. For a sysbuild build, give the
top directory; the application image is found automatically.

Options:
  -o, --output DIR   Where to put the reports.
                     Default: BUILD_DIR/sca/aurora-codechecker
  -j, --jobs N       Parallel analysis jobs. Default: $(nproc)
      --fail         Exit with status 2 if there are findings.
  -h, --help         Print this help text.

Exit status: 0 on success (or no findings with --fail), 1 on errors,
2 if --fail is given and there are findings, 3 if the build cannot be
analyzed with clang (Xtensa/ESP32; use the GCC analyzer instead).
HELP
}

OUTPUT_DIR=""
JOBS="$(nproc)"
FAIL_ON_FINDINGS=0
BUILD_DIR=""

while [ $# -gt 0 ]; do
    case "$1" in
        -o|--output) OUTPUT_DIR="$2"; shift 2 ;;
        -j|--jobs) JOBS="$2"; shift 2 ;;
        --fail) FAIL_ON_FINDINGS=1; shift ;;
        -h|--help) print_help; exit 0 ;;
        -*) log_err "Unknown option: $1"; print_help >&2; exit 1 ;;
        *)
            if [ -n "$BUILD_DIR" ]; then
                log_err "Only one BUILD_DIR is allowed."
                exit 1
            fi
            BUILD_DIR="$1"; shift ;;
    esac
done

if [ -z "$BUILD_DIR" ]; then
    print_help >&2
    exit 1
fi
BUILD_DIR="$(cd "$BUILD_DIR" && pwd)"

# Find the compile database. With sysbuild it is in the application's
# sub-directory, and there are others for the bootloader; only take the one
# that compiles aurora sources.
COMPILE_DB=""
if [ -f "${BUILD_DIR}/compile_commands.json" ] && \
   grep -q '/aurora/' "${BUILD_DIR}/compile_commands.json"; then
    COMPILE_DB="${BUILD_DIR}/compile_commands.json"
else
    for db in "${BUILD_DIR}"/*/compile_commands.json; do
        if [ -f "$db" ] && grep -qE '/aurora/(lib|drivers|sensor_board|abby)/' "$db"; then
            COMPILE_DB="$db"
            break
        fi
    done
fi
if [ -z "$COMPILE_DB" ]; then
    log_err "No compile_commands.json with aurora sources in ${BUILD_DIR}."
    exit 1
fi
log_info "Compile database: ${COMPILE_DB}"

if grep -q 'xtensa-' "$COMPILE_DB"; then
    log_warn "This is an Xtensa (ESP32) build. Clang cannot parse it;" \
             "use the GCC analyzer (scripts/sca/run_gcc_analyzer.sh) instead."
    exit 3
fi

if ! command -v CodeChecker > /dev/null; then
    log_err "CodeChecker not found. Install it with 'pip install codechecker'."
    exit 1
fi

OUTPUT_DIR="${OUTPUT_DIR:-$(dirname "$COMPILE_DB")/sca/aurora-codechecker}"
REPORTS_DIR="${OUTPUT_DIR}/reports"
# The parent of the aurora checkout, so paths in reports start with aurora/
TRIM_PREFIX="$(dirname "$AURORA_DIR")"

rm -rf "$REPORTS_DIR"
mkdir -p "$OUTPUT_DIR"

# A build made with -DAURORA_GCC_ANALYZER=1 contains GCC-only options that
# clang rejects. Analyze a copy of the database without them, so one build
# can feed both analyzers.
if grep -q -- '-fanalyzer' "$COMPILE_DB"; then
    log_info "Removing GCC analyzer options from the compile database copy"
    sed -e 's/ -fanalyzer\b//g' \
        -e 's/ -fdiagnostics-format=sarif-file\b//g' \
        -e 's/"-fanalyzer",\?//g' \
        -e 's/"-fdiagnostics-format=sarif-file",\?//g' \
        "$COMPILE_DB" > "${OUTPUT_DIR}/compile_commands.json"
    COMPILE_DB="${OUTPUT_DIR}/compile_commands.json"
fi

log_info "Analyzing (this takes a few minutes with --ctu) ..."
# Exit status 3 means some files failed to analyze; that is reported below.
CodeChecker analyze "$COMPILE_DB" \
    --config "${AURORA_DIR}/.codechecker.yml" \
    --skip "${SCRIPT_DIR}/analyze.skip" \
    --jobs "$JOBS" \
    --output "$REPORTS_DIR" \
    > "${OUTPUT_DIR}/analyze.log" 2>&1 || analyze_status=$?

summary="$(sed -n '/==== Summary ====/,/=================/p' "${OUTPUT_DIR}/analyze.log")"
echo "$summary"
# "Failed to analyze" lists the analyzers that failed for some files, e.g.
# "clangsa: 3". With nothing failed the heading has no entries.
failed="$(echo "$summary" | sed -n '/Failed to analyze/,/Total analyzed/p' \
          | grep -cE '(clangsa|clang-tidy): [0-9]+' || true)"
succeeded="$(echo "$summary" | sed -n '/Successfully analyzed/,/Failed to analyze\|Total analyzed/p' \
             | grep -cE '(clangsa|clang-tidy): [0-9]+' || true)"
if [ "$succeeded" -eq 0 ]; then
    log_err "No file was analyzed successfully; see ${OUTPUT_DIR}/analyze.log"
    exit 1
fi
if [ "$failed" -gt 0 ]; then
    log_warn "Some files could not be analyzed; see ${OUTPUT_DIR}/analyze.log"
fi
if [ ! -d "$REPORTS_DIR" ]; then
    log_err "Analysis produced no results; see ${OUTPUT_DIR}/analyze.log"
    exit 1
fi

parse_args=(
    "$REPORTS_DIR"
    --ignore "${SCRIPT_DIR}/report.skip"
    --trim-path-prefix "$TRIM_PREFIX"
)

for fmt in html sarif; do
    rm -rf "${OUTPUT_DIR:?}/codechecker.${fmt}"
    CodeChecker parse "${parse_args[@]}" --export "$fmt" \
        --output "${OUTPUT_DIR}/codechecker.${fmt}" > /dev/null 2>&1 || true
done

# Exit status 2 of 'CodeChecker parse' means there are findings.
parse_status=0
CodeChecker parse "${parse_args[@]}" > "${OUTPUT_DIR}/findings.txt" 2>&1 || parse_status=$?
sed -n '/==== Summary ====/,$p' "${OUTPUT_DIR}/findings.txt" | sed -n '1,12p'

log_info "HTML report:  ${OUTPUT_DIR}/codechecker.html/index.html"
log_info "SARIF report: ${OUTPUT_DIR}/codechecker.sarif"
log_info "Text report:  ${OUTPUT_DIR}/findings.txt"

if [ "$parse_status" -eq 2 ] && [ "$FAIL_ON_FINDINGS" -eq 1 ]; then
    log_err "CodeChecker found issues in aurora code."
    exit 2
fi
exit 0
