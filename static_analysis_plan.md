# Static code analysis for AURORA: results so far and full-coverage plan

_Status: 2026-12-05. Phase 1 done._

## 1. Results so far

### What was run
| Build | Tool | aurora files analyzed | Result |
|---|---|---|---|
| `native_sim/native/64` (sensor_board + `boards/native_sim.conf`) | CodeChecker (clangsa + clang-tidy) | 19 | OK |
| `sensor_board_v2/rp2040` (sysbuild) | CodeChecker, strict profile + CTU | 17 | OK |
| `micrometer@2/esp32s3/procpu` (sysbuild) | CodeChecker | 0 of 28 | **Failed.** Clang cannot parse the Xtensa build (see 1.3) |

### 1.1 Is the analyzer working?
Yes. A scratch file with planted bugs was compiled with the exact flags of `lib/state/state.c` and analyzed with the same config. It found:
- null dereference
- `malloc` leak
- use-after-free
- division by zero
- uninitialized value
- `strcpy` overflow (strict profile only)

It did **not** find a leak through `k_malloc`. Clang does not know Zephyr's allocators (`k_malloc`, `k_mem_slab`, `net_buf`).

**So "no findings" is a real result for the files that were analyzed.**

### 1.2 Findings in aurora code
The Clang Static Analyzer (path-sensitive) found **no bugs** in either build.

clang-tidy, after removing noise:

| Warning | Where | Verdict |
|---|---|---|
| `clang-diagnostic-embedded-directive` (2) | `lib/state/state_shell.c:446-452` | **Fix.** An `#if` inside shell macro arguments is undefined behavior. Use `SHELL_COND_CMD(CONFIG_AURORA_STATE_MACHINE_AUDIT, ...)`. |
| `clang-diagnostic-double-promotion` (8) | `lib/sensor/imu.c:139-144`, `lib/sensor/baro.c:114-115` | Harmless, because this is sim/replay only. Keep the check: on ESP32 (single-precision FPU) a hidden `double` costs time. |
| `clang-diagnostic-unused-parameter` (5) | `sensor_board/src/main.c:490`, `lib/state/simple.c:180`, `lib/state/state_shell.c:76` | Style only. Disable the check, or mark the parameters with `ARG_UNUSED()`. |
| `cert-err33-c` (3) | `lib/state/state_audit.c:63,156,162` (`snprintf`) | False positive: the buffers are large enough. Disable the check, or use `(void)snprintf`. |
| `readability-suspicious-call-argument` (1) | `lib/data/fmt_bin_disk.c:660` | False positive: the argument order matches `disk_access_read`. Suppress at that line. |
| `bugprone-narrowing-conversions` (5) | `lib/state/state.c:288`, `lib/state/state_config.c:127-128` | Harmless. |

**Bug found by manual review, not by the tools.** In `lib/state/state_audit.c:67-71`, `wr = fs_write(...); wr += fs_write(...); if (wr < 0)` loses errors. For example, 52 + (-EIO) = 47, which is not negative. Each `fs_write` result must be checked on its own. `AUDOT_SEPARATOR_STR` is also a typo.

### 1.3 Noise that should be disabled
All of these come from Zephyr macros or generated files, not from aurora code:

| Check / path | Count | Source |
|---|---|---|
| `clang-diagnostic-reserved-identifier`, `-reserved-macro-identifier` | 344 | `LOG_MODULE_REGISTER`, `K_THREAD_DEFINE`, `ZBUS_CHAN_DEFINE`, `LOG_*_RATELIMIT`, `SYS_INIT`, `SHELL_CMD_REGISTER`, cbprintf (`__v`, `__measured_size`) |
| `bugprone-implicit-widening-of-multiplication-result` | 113 | `LOG_*` macro expansion |
| `bugprone-branch-clone` | 17 | `K_THREAD_DEFINE`, `SHELL_*`, `LOG_*` |
| `misc-misplaced-const` | 5 | `K_THREAD_DEFINE` (`k_tid_t const`) |
| `misc-header-include-cycle` | 26 | Zephyr headers |
| Reports in `*/build*/*`, `*/zephyr/*`, `*/modules/*` | about 375 | Generated or third-party code |

### 1.4 Tooling problems found
1. **Zephyr's `ZEPHYR_SCA_VARIANT=codechecker` requires cppcheck.** It always passes `--analyzer-config cppcheck:...`, so it fails if cppcheck is not installed. Either install cppcheck or run CodeChecker yourself on `compile_commands.json` (that is what was done here).
2. **`CODECHECKER_ANALYZE_OPTS="--analyzers;a;b"` swallows the input file.** `--analyzers` takes a list, so it also consumes the input path. Put another option after it, or use a config file.
3. **ESP32 (Xtensa) cannot be analyzed with clang.**
   - Debian clang 19 lists Xtensa, but cannot compile for it ("unknown target triple").
   - Replacing the target with riscv32 also fails: Zephyr's Xtensa headers contain Xtensa-only inline assembly (`=a` constraints) and relative HAL includes.
   - **Clang-based analysis (CodeChecker) cannot cover ESP32 builds; use the GCC analyzer instead.**
   - ARM (RP2040, RP2350, STM32WL) and native_sim work fine.

### 1.5 Coverage gap: the main problem
There are 39 `.c` files in `lib/`, `drivers/` and `sensor_board/`, not counting `abby/`.

| Set | Files |
|---|---|
| Analyzed (native_sim ∪ rp2040) | 19 |
| **Compiled only on ESP32**, so not analyzed by clang | 15: `drivers/pyro/*` (basic_pyro, pyro_shell), `lib/notify/*` (notify, led, buzzer, disk_led), `lib/pad_link/pad_link.c`, `lib/telemetry/{telemetry,hc12/hc12,uart_link/uart_link}.c`, `lib/watchdog/watchdog.c`, `lib/pwm_melody/pwm_melody.c`, `lib/state/{state_rbf,state_retain}.c`, `lib/data/fmt_bin_fs.c` |
| **Compiled by none of the 3 builds** | 6: `lib/data/fmt_bin.c`, `lib/data/fmt_influx.c`, `lib/powerfail/powerfail.c`, `lib/telemetry/hc12/at.c`, `lib/telemetry/hc12/hc12_shell.c`, `lib/telemetry/uart_link/uart_link_backend.c` |

On top of that, about 160 `#if/#ifdef CONFIG_*` blocks mean that even a file that was analyzed was only analyzed for **one** side of each switch. One example: the `handle_pyro` body in `main.c` is empty on native_sim and rp2040.

The safety-critical code (pyro, state retain/RBF, watchdog, powerfail) is exactly the code that has **not** been analyzed yet.

---

## 2. Plan: analyze every board and every configuration

Priority: the firmware, meaning `sensor_board` on all boards and configs, plus `abby`. The test suites under `tests/` are low priority (Phase 6, optional).

### Principle
Static analysis in Zephyr is build-based: only code compiled in some configuration gets analyzed. "Check everything" therefore means:
1. **Build every real configuration** (board × conf/snippet) the firmware ships with.
2. Run **two analyzers** on each build:
   - the **GCC analyzer** (`-fanalyzer`), which works on all architectures including Xtensa;
   - **CodeChecker** (clangsa + clang-tidy) wherever clang can parse the build (ARM, native_sim).
3. **Measure coverage**: collect every compiled aurora file and `#if` branch across all builds, and fail if anything was never analyzed.
4. For code that no real configuration reaches, add **analysis-only configurations** that turn it on.

### Build matrix (firmware)
| App | Board | Arch | Configs | GCC `-fanalyzer` | CodeChecker |
|---|---|---|---|---|---|
| sensor_board | `micrometer@2/esp32s3/procpu` | Xtensa | default, `debug.conf`, `coredump.conf` | ✅ | ❌ (Xtensa) |
| sensor_board | `micrometer@1/esp32s3/procpu` | Xtensa | default, debug | ✅ | ❌ |
| sensor_board | `core65@1/esp32s3/procpu` | Xtensa | default, debug | ✅ | ❌ |
| sensor_board | `sensor_board_v2/rp2040` | ARM | default, debug, `SNIPPET="sim;nodisk"` | ✅ | ✅ |
| sensor_board | `sensor_board_v2/rp2040/w` | ARM | default | ✅ | ✅ |
| sensor_board | `sensor_board_v2/rp2350a/m33` (+ `/w`) | ARM | default | ✅ | ✅ |
| sensor_board | `sensor_board_v2/rp2350a/hazard3` | RISC-V | default | ✅ | ✅ (check) |
| sensor_board | `rpi_pico/rp2040/w`, `rpi_pico2/rp2350a/m33/w` | ARM | `SNIPPET="sim;nodisk"` | ✅ | ✅ |
| sensor_board | `native_sim/native/64` | host | native_sim.conf (+ replay) | ✅ | ✅ |
| abby | `tel65@1` | ARM (STM32WL) | default, debug, receive, receive+debug | ✅ | ✅ |
| sensor_board | `native_sim/native/64` | host | **`sca_max_*.conf`** (Phase 4) | ✅ | ✅ |

The overlays in `sensor_board/boards/` define this list. Any board overlay without a matching scenario in `sample.yaml` should get one (micrometer@1, the rp2350a variants and rpi_pico2 are currently missing).

### Phase 1: Make each analyzer run reliably ✅ done (2026-12-05)
What was built:

| File | Purpose |
|---|---|
| `.codechecker.yml` | CodeChecker config: clangsa + clang-tidy, `sensitive` profile, `ArrayBoundV2`, `cstring.OutOfBounds`, `insecureAPI.strcpy`, `--ctu`, and the noise checks from 1.3 disabled (including `unused-parameter` and `cert-err33-c`) |
| `scripts/sca/analyze.skip` | Analyze only `lib/`, `drivers/`, `sensor_board/`, `abby/` |
| `scripts/sca/report.skip` | Drop reports located in `build*`, `twister-out*`, `zephyr/`, `modules/` |
| `scripts/sca/run_codechecker.sh BUILD_DIR` | Runs CodeChecker on an existing build (finds the app image in sysbuild builds) and writes HTML, SARIF and text to `<app build>/sca/aurora-codechecker/`. Exit 3 for Xtensa builds, exit 1 if nothing could be analyzed, `--fail` gives exit 2 on findings. It strips GCC analyzer flags, so a single build can feed both analyzers. |
| `cmake/gcc_analyzer.cmake` (included from `CMakeLists.txt`) | `-DAURORA_GCC_ANALYZER=1 -DUSE_CCACHE=0` turns on `-fanalyzer` + SARIF output **only for aurora code**: the `lib/` and `drivers/` libraries, the `app` target of aurora apps, and aurora files that end up in the `zephyr` library (`drivers/pyro/pyro_shell.c`). Works with sysbuild without image prefixes. MCUboot is not affected. |
| `scripts/sca/run_gcc_analyzer.sh -b BOARD [-a APP] [--sysbuild] [--fail]` | Builds with the GCC analyzer and runs the report script. Build dir: `build-sca-gcc/<app>/<board>` |
| `scripts/sca/gcc_analyzer_report.py BUILD_DIR` | Merges GCC's per-file `*.c.sarif` into `<build>/sca/aurora-gcc-analyzer.sarif`, keeps only `-Wanalyzer-*` results in aurora files (`--all-warnings` also keeps ordinary warnings) |
| `container/Dockerfile_*`, `container/version` 0.7.0 | `clang`, `clang-tidy`, `cppcheck` (apt) and `codechecker` (pip) |

Changes from the original idea:
- **Zephyr's `ZEPHYR_SCA_VARIANT=gcc` is not used.** It turns on `-fanalyzer` for the whole build, and GCC 14.3 crashed with an internal compiler error on Zephyr's `drivers/can/can_sja1000.c` and `subsys/bluetooth/host/hci_core.c`. It also wastes time on third-party code. This replaces the old TODO in `sensor_board/CMakeLists.txt`.
- **Zephyr's `ZEPHYR_SCA_VARIANT=codechecker` is not used** (it needs cppcheck and has the `--analyzers` problem). The script calls CodeChecker directly.

Phase 1 results (all with zero analyzer findings in aurora code):

| Build | GCC `-fanalyzer` | CodeChecker |
|---|---|---|
| sensor_board `micrometer@2/esp32s3/procpu` | 28/28 files, 0 | n/a (Xtensa) |
| sensor_board `core65@1/esp32s3/procpu` | 25 files, 0 | n/a (Xtensa) |
| sensor_board `sensor_board_v2/rp2040` | 17 files, 0 | 17 files, 0 analyzer findings |
| sensor_board `native_sim/native/64` | not run | 19 files, 16 clang-tidy (see 1.2) |
| abby `tel65@1` | 4 files, 0 | 4 files, 1 harmless narrowing (`abby/src/link.c:118`) |

**Canary check for GCC.** The planted-bug file was compiled with the exact micrometer flags of `lib/state/state.c`. GCC found the null dereference, the use-after-free and the `strcpy` overflow. It **missed** the `malloc` leak, the division by zero and the uninitialized value, all of which clang finds. **GCC is weaker than clang, so it is only the baseline for Xtensa.** Run CodeChecker on every build clang can parse.

**Not yet tested:** cppcheck (not installed on the dev machine), and the rebuilt container image.

### Phase 2: Run the whole matrix with one command (2 to 3 days)
1. Use **twister** as the driver, since it already knows every scenario:
   ```sh
   west twister -T sensor_board -T abby --build-only \
       -x=ZEPHYR_SCA_VARIANT=gcc -x=USE_CCACHE=0 \
       -x='GCC_SCA_OPTS=-fdiagnostics-format=sarif-file' \
       --outdir twister-out-sca-gcc
   ```
   Do **not** pass `--integration`, so that all of `platform_allow` is built.
2. Make sure every board overlay has a scenario. Add the missing ones to `sensor_board/sample.yaml`: micrometer@1, rp2350a m33/w/hazard3, rpi_pico2, and `coredump.conf`.
3. Add `scripts/sca/run_all.sh`. It runs twister once for GCC, then runs `run_codechecker.sh` on every non-Xtensa build directory found in the twister output, then merges everything into one HTML/SARIF report.
4. Add a `run.sh sca [gcc|codechecker|all]` command so it runs in the container exactly like CI.

### Phase 3: Measure coverage (1 day)
Add `scripts/sca/coverage.py`:
1. **File level.** Take the union of `compile_commands.json` across all SCA builds, and compare it with `git ls-files '*.c'` in `lib/`, `drivers/`, `sensor_board/` and `abby/`. Print every file that no analyzer saw. CI fails if a file is missing and not on a reviewed allowlist.
2. **Branch level** (`#if CONFIG_*`):
   - For each build, run the preprocessor with `-E` on aurora files (or use `clang -Xclang -detailed-preprocessing-record`, or `unifdef -s`) to record which `#if` blocks were active.
   - Take the union across all builds and print every `#if` block that was never active in any build.
   - This is the list of code that no real configuration ever compiles.
3. Record which analyzer covered which file. A file covered only on Xtensa has only GCC and cppcheck results.

### Phase 4: Close the gaps with analysis-only configs (2 to 4 days)
The 6 files no build compiles today (`fmt_bin.c`, `fmt_influx.c`, `powerfail.c`, `hc12/at.c`, `hc12/hc12_shell.c`, `uart_link_backend.c`), plus every `#if` branch Phase 3 reports, get an analysis-only configuration.
1. Add build-only scenarios `sca.max_a`, `sca.max_b`, ... to `sensor_board/sample.yaml`:
   - board: `native_sim/native/64` (host clang/GCC, so both analyzers work), or an ARM board when the code needs ARM-only drivers;
   - `sca_max_a.conf`: turn on every optional feature, for example `CONFIG_AURORA_POWERFAIL`, `CONFIG_DATA_LOGGER_CONVERT_INFLUX`, `CONFIG_DATA_LOGGER_BIN`, HC12 + shell, UART link backend, `CONFIG_PYRO` + `PYRO_SHELL`, notify (LED/buzzer), `CONFIG_AURORA_WATCHDOG`, `STATE_MACHINE_RBF`/`RETAIN`/`AUDIT`, `CONFIG_AURORA_PAD_LINK`;
   - `sca_max_b.conf`: the other side of every mutually exclusive `choice` (for example the data-logger backend disk ↔ fs, IMU axis, filter type).
2. Add a `boards/native_sim_sca.overlay` that gives native_sim the DT nodes those drivers need. Use emulated devices: `zephyr,gpio-emul` for pyro and LEDs, `zephyr,pwm-emul` (or a fake PWM) for the buzzer, `zephyr,uart-emul` for HC12 and uart_link, and the `auxspaceev,basic-pyro` node.
3. Iterate until `coverage.py` reports 0 missing files and only allowlisted `#if` branches. Allowlist branches only when they really can't build: other architectures, or both sides of `#if CONFIG_ARCH_...`.
4. Refactor over time: replace `#ifdef CONFIG_X` with `if (IS_ENABLED(CONFIG_X))` where the code compiles both ways. Then both branches are always analyzed in **every** build. There are about 160 `#if` and 13 `IS_ENABLED` today.

### Phase 5: CI (1 to 2 days)
1. New workflow `.github/workflows/sca.yml`, using the same Zephyr setup as `build.yml`:
   - Job matrix by analyzer (gcc, codechecker, cppcheck), sharded with twister `--subset N/M`.
   - Upload the SARIF files to GitHub code scanning (`github/codeql-action/upload-sarif`, `permissions: security-events: write`), so findings show up inline on PRs.
   - Upload the HTML reports as an artifact.
   - Add a coverage job: `scripts/sca/coverage.py` over all build artifacts.
2. Start **report-only** (`continue-on-error: true`).
3. Add `-x=ZEPHYR_SCA_VARIANT=dtdoctor` to the normal firmware build in `build.yml`, so devicetree errors are explained.
4. Once the findings are fixed or suppressed, make it **blocking**:
   - CodeChecker: `parse` exit status 2 means findings, so fail on it.
   - GCC: `filter_gcc.py` exits non-zero if any finding is in an aurora path.
   - Coverage: any unallowlisted gap fails.
   - Mark the jobs as required checks.

### Phase 6 (low priority): tests
Add `-T tests` to the matrix: qemu_x86 (x86, clang works) and native_sim. This mostly adds coverage of test code. It catches only a few product bugs, but the test configs enable variants (for example `CONFIG_DATA_LOGGER_CONVERT_INFLUX`, `CONFIG_FILTER_KALMAN`) that the coverage report can count.

### Optional: beyond bug-finding analyzers
- **Zephyr-specific rules.** Clang does not model `k_malloc`/`k_free`, mutexes or ISR context.
  - Option 1: add `__attribute__((ownership_returns(malloc)))` style annotations in a local shim header, so `unix.Malloc` tracks `k_malloc`.
  - Option 2: write Coccinelle scripts (Zephyr ships them in `zephyr/scripts/coccinelle/`) and run them on aurora.
- **Formal checking** of the flight-critical logic: the state machine `lib/state/simple.c` and the pyro firing path. CBMC or Frama-C can prove properties such as "pyro never fires outside APOGEE/MAIN" for **all** inputs, which no bug-finding analyzer can.
- **Runtime checks already in place.** native_sim already builds with `CONFIG_ASAN=y` and `CONFIG_UBSAN=y`. Keep running the replay scenario in CI, because it complements static analysis.

## 3. Immediate fixes (independent of the plan)
1. `lib/state/state_audit.c:67-71`: check each `fs_write` return value separately. Fix the `AUDOT` typo.
2. `lib/state/state_shell.c:446-452`: replace `#if` inside the macro with `SHELL_COND_CMD`.
3. `lib/data/fmt_bin_disk.c:660`: add a `NOLINT(readability-suspicious-call-argument)` comment.

## 4. Reproduce the runs from this report
Run these in the pyenv `aurora` env. The configs are in `/tmp/claude-1000/s/548511815443/scratchpad/` (`codechecker_strict.yml`, `skipfile`, `parse_skip`) and should be moved into the repo in Phase 1.
```sh
west build -p -b native_sim/native/64 sensor_board -d build-sca-native -- \
  -DEXTRA_CONF_FILE=boards/native_sim.conf \
  -DEXTRA_DTC_OVERLAY_FILE=boards/native_sim.overlay \
  -DCONFIG_AURORA_FAKE_SENSORS_REPLAY=y
CodeChecker analyze build-sca-native/compile_commands.json \
  --config codechecker_strict.yml --skip skipfile -j"$(nproc)" -o reports
CodeChecker parse reports -i parse_skip --export html -o html
```
Reports from this session:
- `build-sca-native/codechecker/html/index.html`
- the rp2040 results in the scratchpad (`rp_out`)
