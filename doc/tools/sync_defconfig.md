# sync_defconfig.py

**Source:** [`tools/sync_defconfig.py`](https://github.com/AUXSPACEeV/aurora/blob/main/tools/sync_defconfig.py)

Merge a minimal config saved by menuconfig into a board-specific `.conf`.

## What it does

A normal build does **not** create the `defconfig` file this tool needs. Press
`D` in menuconfig and keep the suggested file name to save it. It contains the
minimal Kconfig settings for the chosen board. `sync_defconfig.py` folds them
back into the tracked `boards/<board>.conf` without losing any manual
overrides and without re-stating anything that is already covered by the
project-wide `prj.conf`.

The merge walks `defconfig` line by line and produces a merged
`<project>/boards/<board>.conf` that:

- follows `defconfig`'s ordering and structure;
- drops any entry already covered by `<project>/prj.conf` (overhead
  cleanup);
- keeps the existing `board.conf` value for keys that are already set
  there (manual overrides win);
- fills in everything else from `defconfig`;
- appends any `board.conf`-only entries (not in `defconfig` and not in
  `prj.conf`) at the end.

Blank lines and comments from `defconfig` are preserved so the output
keeps the same visual grouping.

## Usage

```
python3 tools/sync_defconfig.py <board> <project>
```

Arguments:

- `board` — Zephyr board name **without a revision** (e.g.
  `core65/esp32s3/procpu`, not `core65@1/...`). Slashes are translated to
  underscores when resolving the `.conf` path.
- `project` — AURORA project directory (e.g. `sensor_board`).

Expected paths (relative to the `aurora/` root):

- `build/<project>/zephyr/kconfig/defconfig` with `--sysbuild`, or
  `build/zephyr/kconfig/defconfig` without it — saved with `D` in menuconfig.
  Exactly one of them must exist.
- `<project>/prj.conf` — must exist.
- `<project>/boards/<board>.conf` — written (created if missing).

Example:

```bash
# Run from the aurora/ directory
west build -p --sysbuild -b core65/esp32s3/procpu sensor_board

# Change the settings, press D and keep the suggested file name
west build -t menuconfig

python3 tools/sync_defconfig.py core65/esp32s3/procpu sensor_board
```

The script reports a summary on stdout:

```
Written aurora/sensor_board/boards/core65_esp32s3_procpu.conf
  42 kept, 7 added from defconfig, 3 removed (overhead in prj.conf)
```

## Requirements

- Python 3.10+
- A minimal config saved from menuconfig for the target board.
