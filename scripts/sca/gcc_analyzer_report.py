#!/usr/bin/env python3
#
# Copyright (c) 2026 Auxspace e.V.
# SPDX-License-Identifier: Apache-2.0
#
"""Collect the SARIF files of an AURORA_GCC_ANALYZER build into one report.

GCC writes one <file>.c.sarif per compiled file into the build directory.
This script merges them, keeps only results located in aurora sources, and
prints a summary. With --fail it exits with status 2 if anything was found.
"""

import argparse
import json
import sys
from collections import Counter
from pathlib import Path
from urllib.parse import unquote, urlparse

AURORA_DIR = Path(__file__).resolve().parents[2]
AURORA_SOURCE_DIRS = ("lib", "drivers", "sensor_board", "abby", "include")


def location_path(result, run, sarif_file):
    """Return the absolute path of a result's first location, or None."""
    try:
        loc = result["locations"][0]["physicalLocation"]["artifactLocation"]
    except (KeyError, IndexError):
        return None
    uri = loc.get("uri", "")
    base = loc.get("uriBaseId")
    if base:
        base_uri = run.get("originalUriBaseIds", {}).get(base, {}).get("uri", "")
        uri = base_uri + uri
    path = Path(unquote(urlparse(uri).path) if "://" in uri else unquote(uri))
    if not path.is_absolute():
        # GCC writes paths relative to the compiler's working directory,
        # which is the build directory of the image.
        path = sarif_file.parent / path
    return path.resolve()


def aurora_relpath(path):
    """Path relative to the aurora checkout if it is aurora source, else None."""
    try:
        rel = path.relative_to(AURORA_DIR)
    except ValueError:
        return None
    if rel.parts and rel.parts[0] in AURORA_SOURCE_DIRS:
        return rel
    return None


def main():
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("build_dir", type=Path,
                        help="west build directory (sysbuild top directory is fine)")
    parser.add_argument("-o", "--output", type=Path,
                        help="merged SARIF file (default: BUILD_DIR/sca/aurora-gcc-analyzer.sarif)")
    parser.add_argument("--all-warnings", action="store_true",
                        help="also report ordinary compiler warnings, not only -Wanalyzer-*")
    parser.add_argument("--fail", action="store_true",
                        help="exit with status 2 if there are findings")
    args = parser.parse_args()

    build_dir = args.build_dir.resolve()
    output = args.output or build_dir / "sca" / "aurora-gcc-analyzer.sarif"

    sarif_files = sorted(p for p in build_dir.rglob("*.sarif")
                         if "sca" not in p.relative_to(build_dir).parts)
    if not sarif_files:
        print(f"ERROR: no *.sarif files in {build_dir}. Was it built with "
              "-DAURORA_GCC_ANALYZER=1?", file=sys.stderr)
        return 1

    merged_results = []
    driver = None
    seen = set()
    analyzed = 0
    for sarif_file in sarif_files:
        try:
            data = json.loads(sarif_file.read_text())
        except (OSError, json.JSONDecodeError) as err:
            print(f"WARNING: cannot read {sarif_file}: {err}", file=sys.stderr)
            continue
        analyzed += 1
        for run in data.get("runs", []):
            driver = driver or run.get("tool", {}).get("driver")
            for result in run.get("results", []):
                rule = result.get("ruleId", "")
                if not args.all_warnings and not rule.startswith("-Wanalyzer"):
                    continue
                path = location_path(result, run, sarif_file)
                rel = aurora_relpath(path) if path else None
                if rel is None:
                    continue
                region = result["locations"][0]["physicalLocation"].get("region", {})
                line = region.get("startLine", 0)
                msg = result.get("message", {}).get("text", "")
                # Headers are analyzed once per including file: report once.
                key = (str(rel), line, rule, msg)
                if key in seen:
                    continue
                seen.add(key)
                loc = result["locations"][0]["physicalLocation"]["artifactLocation"]
                loc.pop("uriBaseId", None)
                loc["uri"] = rel.as_posix()
                merged_results.append(result)

    output.parent.mkdir(parents=True, exist_ok=True)
    driver = dict(driver or {"name": "GCC"})
    driver["rules"] = []
    merged = {
        "$schema": "https://json.schemastore.org/sarif-2.1.0.json",
        "version": "2.1.0",
        "runs": [{"tool": {"driver": driver}, "results": merged_results}],
    }
    output.write_text(json.dumps(merged, indent=1))

    print(f"Analyzed files with SARIF output: {analyzed}")
    print(f"Findings in aurora code: {len(merged_results)}")
    for rule, count in Counter(r.get("ruleId", "") for r in merged_results).most_common():
        print(f"  {count:4}  {rule}")
    for r in merged_results:
        loc = r["locations"][0]["physicalLocation"]
        line = loc.get("region", {}).get("startLine", 0)
        print(f"{loc['artifactLocation']['uri']}:{line}: {r.get('ruleId', '')}: "
              f"{r.get('message', {}).get('text', '')}")
    print(f"SARIF report: {output}")

    if args.fail and merged_results:
        return 2
    return 0


if __name__ == "__main__":
    sys.exit(main())
