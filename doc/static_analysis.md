# Static Analysis

Two scripts check the code. CI runs both on every pull request (see
`.github/workflows/lint.yml`). Install the tools once:

```shell
pip install -r scripts/requirements-lint.txt
```

## Quick Checks

`scripts/lint.sh` takes a few seconds and does not need a Zephyr workspace:

```shell
# Run all checks
scripts/lint.sh

# Run a single check
scripts/lint.sh cppcheck

# Format the lines you changed, and fix simple Python findings
scripts/lint.sh --fix format ruff
```

| Check | Purpose | Configuration |
|---|---|---|
| `format` | C code style with clang-format | `.clang-format` |
| `cppcheck` | Bugs in the C code, in all combinations of `#ifdef`s | `scripts/cppcheck/zephyr.cfg` |
| `shellcheck` | Bugs in the shell scripts | |
| `ruff` | Bugs in the Python code | `ruff.toml` |

`format` only checks lines that changed since `origin/main`, because the
existing code was not written with clang-format. Use `--base` to compare with
another branch or commit.

Cppcheck runs without the Zephyr headers. If it reports a `syntaxError` or
`unknownMacro`, it could not check the rest of that file. Add the Zephyr macro
to `scripts/cppcheck/zephyr.cfg`.

## Build Analysis

`scripts/analyze.sh` configures several boards and tests, and analyzes the code
with the Kconfig options and devicetree of each. It takes about two minutes, and
needs the workspace and toolchains from [Getting Started](getting_started.md):

```shell
# Analyze all builds
scripts/analyze.sh

# Analyze a single build
scripts/analyze.sh micrometer

# Create an HTML report in build-analyze/html
CodeChecker parse build-analyze/reports/* --export html --output build-analyze/html
```

[CodeChecker](https://codechecker.readthedocs.io/) runs the analyzers and
collects the results. It uses clang-tidy, configured in `.clang-tidy`. Clang
does not support the ESP32-S3, so those builds use the
[GCC static analyzer](https://gcc.gnu.org/onlinedocs/gcc/Static-Analyzer-Options.html)
instead. The options for CodeChecker are in `scripts/codechecker/`.

If you change these options, add a bug to the code and check that it is found. A
wrong option can disable an analyzer without an error.

Zephyr can also run CodeChecker with `-DZEPHYR_SCA_VARIANT=codechecker`. AURORA
does not use this, because it ignores it when an analyzer fails.

At the end, the script lists the files that are not part of any build. To
cover a new file, add a build that contains it to `BUILDS` in the script.

## False Positives

Suppress a false positive in the line above it, and explain why it is wrong:

```c
/* cppcheck-suppress uninitvar ; only payload_len bytes are read */
/* NOLINTNEXTLINE(clang-analyzer-security.ArrayBound) */
/* codechecker_false_positive [gcc-analyzer-null-dereference] checked by the caller */
```
