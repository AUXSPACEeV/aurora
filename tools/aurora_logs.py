#!/usr/bin/env python3
# Copyright (c) 2026 Auxspace e.V.
# SPDX-License-Identifier: Apache-2.0
"""List and download the AURORA flight computer's log files over SMP.

    aurora_logs.py -p /dev/ttyACM1 ls
    aurora_logs.py -p /dev/ttyACM1 ls /MMC:/DATA
    aurora_logs.py -p /dev/ttyACM1 info /MMC:/DATA/flight_3.bin
    aurora_logs.py -p /dev/ttyACM1 get /MMC:/DATA/flight_3.bin
    aurora_logs.py -p /dev/ttyACM1 get /MMC:/DATA/flight_3.bin --last 5m
    aurora_logs.py -p /dev/ttyACM1 get /MMC:/LOGS/LOG.0004 --tail 200k

Large flight logs need not be downloaded whole: --last / --from / --to
fetch only the frames of a time window, found by reading a few frame
headers.  An interrupted download resumes where it stopped.  Every
download is checked against a CRC32 the device computes over the same
byte range.

The device only answers while the vehicle is on the ground (IDLE or
landed); see doc/lib/mgmt.md.
"""

import argparse
import os
import re
import struct
import sys
import time
import zlib

from aurora_smp import GROUP_AURORA, GROUP_FS, OP_READ, Smp, SmpError

AURORA_ID_FILES = 4
FS_ID_FILE = 0
FS_ID_STAT = 1
FS_ID_HASH = 2

#: fs_mgmt group errors (enum fs_mgmt_err_code_t).
FS_ERR = {
    1: "unknown file system error", 2: "invalid file name", 3: "no such file",
    4: "is a directory", 5: "could not open the file", 6: "seek failed",
    7: "read failed", 11: "offset not valid", 12: "offset beyond the end of the file",
    14: "file system not mounted (SD card missing?)",
}

FRAME_MAGIC = b"AURF"
FRAME_HDR = struct.Struct("<4sHHIQQI")  # mirrors struct aurora_bin_frame_header
DEFAULT_FRAME_SIZE = 4096


# ---------------------------------------------------------------------------
# Device access
# ---------------------------------------------------------------------------

def list_dirs(smp):
    return smp.request(OP_READ, GROUP_AURORA, AURORA_ID_FILES)["dirs"]


def list_files(smp, directory):
    """All files of ``directory`` as ``[(name, size)]``, across pages."""
    files, start = [], 0
    while True:
        rsp = smp.request(OP_READ, GROUP_AURORA, AURORA_ID_FILES,
                          {"dir": directory, "start": start})
        files += [(f["name"], f["size"]) for f in rsp["files"]]
        if "next" not in rsp:
            return files
        start = rsp["next"]


def file_size(smp, path):
    return smp.request(OP_READ, GROUP_FS, FS_ID_STAT, {"name": path})["len"]


def read_chunk(smp, path, off):
    """One download chunk at ``off``; the device picks its length."""
    return smp.request(OP_READ, GROUP_FS, FS_ID_FILE, {"name": path, "off": off})["data"]


def read_range(smp, path, off, length):
    """Exactly ``length`` bytes from ``off`` (several chunks if needed)."""
    out = b""
    while len(out) < length:
        data = read_chunk(smp, path, off + len(out))
        if not data:
            raise IOError(f"{path}: file ends before offset {off + length}")
        out += data
    return out[:length]


def device_crc(smp, path, off, length):
    rsp = smp.request(OP_READ, GROUP_FS, FS_ID_HASH,
                      {"name": path, "type": "crc32", "off": off, "len": length},
                      timeout=60)
    return rsp["output"]


# ---------------------------------------------------------------------------
# Flight log frames
# ---------------------------------------------------------------------------

class FrameIndex:
    """Reads frame headers of a remote binary flight log on demand."""

    def __init__(self, smp, path, size, frame_size):
        self.smp, self.path, self.frame_size = smp, path, frame_size
        self.count = size // frame_size
        self._cache = {}
        if self.count == 0 or self.header(0)[0] != FRAME_MAGIC:
            raise ValueError(f"{path}: not a binary flight log "
                             f"(no {FRAME_MAGIC.decode()} frame at 0)")

    def header(self, i):
        """(magic, seq, flight_id, base_ts_ns) of frame ``i``."""
        if i not in self._cache:
            raw = read_range(self.smp, self.path, i * self.frame_size, FRAME_HDR.size)
            magic, _ver, _r0, seq, flight_id, base_ts, _r1 = FRAME_HDR.unpack(raw)
            self._cache[i] = (magic, seq, flight_id, base_ts)
        return self._cache[i]

    def ts(self, i):
        return self.header(i)[3] / 1e9

    def first_at_or_after(self, t, lo, hi):
        """First frame in ``[lo, hi)`` that starts at or after uptime ``t``.

        ``[lo, hi)`` must be one run, where the clock only runs forward.
        """
        while lo < hi:
            mid = (lo + hi) // 2
            if self.ts(mid) < t:
                lo = mid + 1
            else:
                hi = mid
        return lo

    def run_start(self, end):
        """First frame of the run that ends with frame ``end - 1``.

        A watchdog or fatal-error reset restarts the uptime clock in the
        middle of a file.  Walking back from ``end - 1`` in doubling steps
        finds a frame that starts later than the checkpoint after it, so a
        restart lies between the two; every frame before that restart
        starts later than the checkpoint and every frame after it does not,
        which a binary search can find.  A few requests for any file size.
        """
        later, step = end - 1, 1
        while later > 0:
            i = max(0, later - step)
            if self.ts(i) > self.ts(later):
                lo, hi = i + 1, later
                while lo < hi:
                    mid = (lo + hi) // 2
                    if self.ts(mid) > self.ts(later):
                        lo = mid + 1
                    else:
                        hi = mid
                return lo
            later, step = i, step * 2
        return 0

    def runs(self):
        """``(first, end)`` frame ranges of the clock's runs, last run first."""
        end = self.count
        while end > 0:
            start = self.run_start(end)
            yield start, end
            end = start


def parse_duration(text):
    m = re.fullmatch(r"(\d+(?:\.\d+)?)\s*(ms|s|m|h)?", text.strip())
    if not m:
        raise argparse.ArgumentTypeError(f"bad duration {text!r} (e.g. 90s, 5m, 1.5h)")
    scale = {"ms": 1e-3, "s": 1, "m": 60, "h": 3600, None: 1}[m.group(2)]
    return float(m.group(1)) * scale


def parse_size(text):
    m = re.fullmatch(r"(\d+)\s*([kKmM]?)", text.strip())
    if not m:
        raise argparse.ArgumentTypeError(f"bad size {text!r} (e.g. 4096, 200k, 2M)")
    return int(m.group(1)) * {"": 1, "k": 1024, "m": 1024 * 1024}[m.group(2).lower()]


def human(n):
    for unit in ("B", "KiB", "MiB", "GiB"):
        if n < 1024 or unit == "GiB":
            return f"{n:.0f} {unit}" if unit == "B" else f"{n:.1f} {unit}"
        n /= 1024
    return str(n)


# ---------------------------------------------------------------------------
# Commands
# ---------------------------------------------------------------------------

def cmd_ls(smp, args):
    if not args.dir:
        for d in list_dirs(smp):
            print(d)
        return 0
    for name, size in list_files(smp, args.dir):
        print(f"{size:>12}  {human(size):>10}  {name}")
    return 0


def cmd_info(smp, args):
    size = file_size(smp, args.path)
    print(f"{args.path}: {size} B ({human(size)})")
    idx = FrameIndex(smp, args.path, size, args.frame_size)
    print(f"  frames     {idx.count} x {args.frame_size} B")
    print(f"  flight_id  {idx.header(0)[2]}")
    runs = list(idx.runs())[::-1]
    if len(runs) > 1:
        print(f"  the uptime clock runs backwards {len(runs) - 1} time(s) (resets):")
    for first, end in runs:
        print(f"  frames {first:6}..{end - 1:<6} seq {idx.header(first)[1]}..{idx.header(end - 1)[1]}"
              f"  uptime {idx.ts(first):10.3f} s .. {idx.ts(end - 1):10.3f} s")
    return 0


def window(smp, args, size):
    """Byte range ``(off, end)`` to fetch for the requested window."""
    if args.tail is not None:
        return max(0, size - args.tail), size
    if args.last is None and args.start is None and args.end is None:
        return 0, size

    idx = FrameIndex(smp, args.path, size, args.frame_size)
    if args.last is not None:
        lo, hi = next(idx.runs())
        t0, t1 = idx.ts(hi - 1) - args.last, None
    else:
        t0, t1 = args.start, args.end
        # The latest run of the clock that overlaps the window.
        for lo, hi in idx.runs():
            if (t1 is None or idx.ts(lo) <= t1) and (t0 is None or idx.ts(hi - 1) >= t0):
                break
        else:
            raise SystemExit("no part of the log covers that window; see `info`")

    first = lo
    if t0 is not None:
        first = idx.first_at_or_after(t0, lo, hi)
        # A frame holds the samples from its start up to the next frame's,
        # so the one before may hold the start of the window.
        if first > lo and (first == hi or idx.ts(first) > t0):
            first -= 1
    last = hi if t1 is None else max(first + 1, idx.first_at_or_after(t1, first, hi))

    print(f"window: frames {first}..{last - 1} of {idx.count}, "
          f"uptime {idx.ts(first):.1f} s .. {idx.ts(last - 1):.1f} s",
          file=sys.stderr)
    args.window_times = (t0, t1)
    return first * args.frame_size, min(size, last * args.frame_size)


def check_window(path, frame_size, t0, t1):
    """Warn if a downloaded window is not what was asked for.

    The search above samples only a few frame headers, so a reset whose
    restarted clock overlaps the old one can mislead it.  The download holds
    every header of the window, so this catches that afterwards.
    """
    with open(path, "rb") as f:
        raw = f.read()
    ts = [FRAME_HDR.unpack_from(raw, off)[5] / 1e9
          for off in range(0, len(raw) - FRAME_HDR.size + 1, frame_size)]
    problems = []
    if any(b < a for a, b in zip(ts, ts[1:])):
        problems.append("the uptime clock restarts inside it")
    if t0 is not None and ts and ts[0] > t0 and len(ts) > 1 and ts[1] - ts[0] < 60:
        problems.append(f"it starts at {ts[0]:.1f} s, after the requested {t0:.1f} s")
    if t1 is not None and ts and ts[-1] < t1 - 60:
        problems.append(f"it ends at {ts[-1]:.1f} s, before the requested {t1:.1f} s")
    for p in problems:
        print(f"warning: window: {p}; a reset in the log may have misled the "
              f"search - see `info`, or download the whole file", file=sys.stderr)


def cmd_get(smp, args):
    size = file_size(smp, args.path)
    off, end = window(smp, args, size)
    out = args.out or os.path.basename(args.path)
    whole = (off, end) == (0, size)

    # Resume only a whole-file download of the same file, and only if what
    # is already here matches the device byte for byte.
    have = 0
    if whole and not args.restart and os.path.exists(out):
        have = os.path.getsize(out)
        if have > size:
            have = 0
        elif have > 0:
            with open(out, "rb") as f:
                local = zlib.crc32(f.read())
            if device_crc(smp, args.path, 0, have) != local:
                print("local file differs from the device; starting over", file=sys.stderr)
                have = 0
            else:
                print(f"resuming at {have} B", file=sys.stderr)

    t0 = time.monotonic()
    pos = off + have
    with open(out, "ab" if have else "wb") as f:
        while pos < end:
            data = read_chunk(smp, args.path, pos)
            if not data:
                break
            data = data[:end - pos]
            f.write(data)
            pos += len(data)
            done = pos - off
            rate = (pos - off - have) / max(time.monotonic() - t0, 1e-6)
            print(f"\r{human(done)} / {human(end - off)}  {rate / 1024:.0f} KiB/s ",
                  end="", file=sys.stderr, flush=True)
    print(file=sys.stderr)

    with open(out, "rb") as f:
        local = zlib.crc32(f.read())
    remote = device_crc(smp, args.path, off, end - off)
    if local != remote:
        print(f"CRC MISMATCH: local {local:08x}, device {remote:08x}", file=sys.stderr)
        return 1
    print(f"{out}: {end - off} B, crc32 {local:08x} ok", file=sys.stderr)
    if getattr(args, "window_times", None) is not None:
        check_window(out, args.frame_size, *args.window_times)
    return 0


def main():
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("-p", "--port", required=True, help="shell serial port")
    parser.add_argument("--frame-size", type=int, default=DEFAULT_FRAME_SIZE,
                        help="CONFIG_DATA_LOGGER_BIN_FRAME_SIZE (default %(default)s)")
    sub = parser.add_subparsers(dest="cmd", required=True)

    p = sub.add_parser("ls", help="list the log directories, or the files of one")
    p.add_argument("dir", nargs="?")

    p = sub.add_parser("info", help="time span and frames of a binary flight log")
    p.add_argument("path")

    p = sub.add_parser("get", help="download a file, whole or a window of it")
    p.add_argument("path")
    p.add_argument("-o", "--out", help="local file (default: the remote name)")
    p.add_argument("--restart", action="store_true", help="do not resume")
    g = p.add_mutually_exclusive_group()
    g.add_argument("--tail", type=parse_size, help="only the last SIZE bytes (text logs)")
    g.add_argument("--last", type=parse_duration,
                   help="flight log: only the last DURATION (e.g. 5m)")
    p.add_argument("--from", dest="start", type=parse_duration,
                   help="flight log: from this uptime on (e.g. 1200s)")
    p.add_argument("--to", dest="end", type=parse_duration,
                   help="flight log: up to this uptime")

    args = parser.parse_args()
    if args.cmd == "get" and args.tail is not None and (args.start or args.end):
        parser.error("--tail cannot be combined with --from/--to")

    smp = Smp(args.port)
    try:
        return {"ls": cmd_ls, "info": cmd_info, "get": cmd_get}[args.cmd](smp, args)
    except SmpError as e:
        if e.group_err is not None and e.group_err[0] == GROUP_FS:
            print(f"error: {FS_ERR.get(e.group_err[1], e)}", file=sys.stderr)
            return 1
        hint = {6: " - the vehicle is not on the ground",
                11: " - not a file in an exposed log directory"}.get(e.rc, "")
        print(f"error: {e}{hint}", file=sys.stderr)
        return 1
    finally:
        smp.close()


if __name__ == "__main__":
    sys.exit(main())
