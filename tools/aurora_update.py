#!/usr/bin/env python3
# Copyright (c) 2026 Auxspace e.V.
# SPDX-License-Identifier: Apache-2.0
"""Update the AURORA flight computer's firmware over SMP (MCUmgr).

    aurora_update.py -p PORT status
    aurora_update.py -p PORT upload build/sensor_board/zephyr/zephyr.signed.bin
    aurora_update.py -p PORT test            # boot the uploaded image once
    aurora_update.py -p PORT reset --wait    # swap and come back
    aurora_update.py -p PORT confirm         # keep the running image
    aurora_update.py -p PORT revert --reset  # end a trial boot, back to the old image
    aurora_update.py info FILE               # what an image file holds, offline

An update takes three steps the device never does on its own: test marks
the uploaded image for one trial boot, a reset swaps it in, and confirm
keeps it.  Reset without confirming and MCUboot swaps the old image back.
After a confirm there is nothing to go back to: upload the old image again.
Until the running image is confirmed and nothing is pending, the vehicle
refuses to arm.

The device only accepts uploads, test and erase while the vehicle is on
the ground (IDLE or landed); see doc/lib/mgmt.md.
"""

import argparse
import hashlib
import os
import struct
import sys
import time
import uuid

import serial

from aurora_smp import GROUP_AURORA, GROUP_OS, OP_READ, OP_WRITE, Smp, SmpError

GROUP_IMAGE = 1
IMG_ID_STATE = 0
IMG_ID_UPLOAD = 1
IMG_ID_ERASE = 5
IMG_ID_SLOT_INFO = 6
OS_ID_RESET = 5
AURORA_ID_STATE = 0

#: Image data per upload request.  The whole request has to fit
#: CONFIG_MCUMGR_TRANSPORT_NETBUF_SIZE (1536 B on the boards), but the
#: shell takes a request in 127 B lines through a 256 B receive ring: on
#: micrometer@2, requests of 256 B and more are dropped now and then while
#: the sensors run, 128 B never were (7 KiB/s).
DEFAULT_CHUNK = 128
MIN_CHUNK = 64

#: Board IDs, as lib/mgmt/image.c checks them (boards/auxspace/*/Kconfig.defconfig).
VENDOR = uuid.uuid5(uuid.NAMESPACE_DNS, "auxspace.de")
BOARDS = {uuid.uuid5(VENDOR, name): name
          for name in ("core65@1", "micrometer@1", "micrometer@2")}

#: img_mgmt group errors (enum img_mgmt_err_code_t) a user is likely to see.
IMG_ERR = {
    3: "no image in that slot", 8: "image hash not found on the device",
    9: "no free slot", 13: "erase failed", 14: "invalid slot",
    22: "invalid image header", 23: "not an MCUboot image",
    28: "an image is already pending: reset to boot it, or erase it",
    30: "image too large for the slot",
    32: "confirm refused: boot the image with test and reset first",
    33: "cannot test the running image; during a trial boot a reset goes back",
}

#: aurora group errors (enum aurora_mgmt_err) of the image guard.
AURORA_ERR = {
    5: "the image is for another board",
    6: "the image has no board ID (built before board IDs, or for another project)",
}

IMAGE_MAGIC = 0x96F3B83D
TLV_INFO_MAGIC = 0x6907
TLV_PROT_INFO_MAGIC = 0x6908
TLV_SHA256 = 0x10
TLV_UUID_VID = 0x74
TLV_UUID_CID = 0x75


# ---------------------------------------------------------------------------
# Image files
# ---------------------------------------------------------------------------

def parse_image(data):
    """Version, board ID and hash of an MCUboot image file."""
    if len(data) < 32:
        raise ValueError("file too short for an MCUboot image")
    magic, _, hdr_size, prot_size, img_size, _, major, minor, rev, build = \
        struct.unpack_from("<IIHHII BBHI", data, 0)
    if magic != IMAGE_MAGIC:
        raise ValueError("not an MCUboot image (no header magic); "
                         "upload zephyr.signed.bin, not zephyr.bin")

    tlvs = {}
    off = hdr_size + img_size
    for expect in ((TLV_PROT_INFO_MAGIC,) if prot_size else ()) + (TLV_INFO_MAGIC,):
        if off + 4 > len(data):
            raise ValueError("TLV area missing: file truncated?")
        info, total = struct.unpack_from("<HH", data, off)
        if info != expect:
            raise ValueError(f"bad TLV info magic {info:#06x} at {off}")
        end, off = off + total, off + 4
        while off + 4 <= end:
            kind, length = struct.unpack_from("<HH", data, off)
            tlvs.setdefault(kind, data[off + 4:off + 4 + length])
            off += 4 + length
        off = end

    vid, cid = tlvs.get(TLV_UUID_VID), tlvs.get(TLV_UUID_CID)
    return {
        "version": f"{major}.{minor}.{rev}" + (f"+{build}" if build else ""),
        "vid": uuid.UUID(bytes=vid) if vid and len(vid) == 16 else None,
        "cid": uuid.UUID(bytes=cid) if cid and len(cid) == 16 else None,
        "hash": tlvs.get(TLV_SHA256),
        "size": len(data),
    }


def board_name(info):
    if info["vid"] is None or info["cid"] is None:
        return "no board ID"
    if info["vid"] != VENDOR:
        return f"another vendor ({info['vid']})"
    return BOARDS.get(info["cid"], f"unknown board ({info['cid']})")


def print_file_info(path, info):
    print(f"{path}: {info['size']} B, version {info['version']}, "
          f"for {board_name(info)}")
    if info["hash"] is not None:
        print(f"  hash {info['hash'].hex()}")


# ---------------------------------------------------------------------------
# Device access
# ---------------------------------------------------------------------------

def image_list(smp):
    return smp.request(OP_READ, GROUP_IMAGE, IMG_ID_STATE).get("images", [])


def aurora_state(smp):
    return smp.request(OP_READ, GROUP_AURORA, AURORA_ID_STATE)


def flags(img):
    return " ".join(f for f in ("active", "confirmed", "pending", "permanent")
                    if img.get(f))


def print_images(images):
    for img in sorted(images, key=lambda i: i.get("slot", 0)):
        print(f"  slot {img.get('slot')}: {img.get('version', '?'):<12} "
              f"{flags(img):<28} {bytes(img.get('hash', b'')).hex()[:16]}")


def other_image(smp):
    """The image in the slot that is not running, or None."""
    for img in image_list(smp):
        if not img.get("active"):
            return img
    return None


def wait_for_device(port, timeout):
    """Reopen the port until the device answers again after a reset."""
    deadline = time.monotonic() + timeout
    time.sleep(1.0)
    while time.monotonic() < deadline:
        try:
            smp = Smp(port)
        except (serial.SerialException, OSError):
            time.sleep(0.5)
            continue
        try:
            aurora_state(smp)
            return smp
        except (TimeoutError, SmpError, serial.SerialException, OSError):
            smp.close()
            time.sleep(0.5)
    return None


# ---------------------------------------------------------------------------
# Commands
# ---------------------------------------------------------------------------

def cmd_info(_smp, args):
    with open(args.file, "rb") as f:
        print_file_info(args.file, parse_image(f.read()))
    return 0


def cmd_status(smp, _args):
    st = aurora_state(smp)
    print(f"state {st.get('state')}, image {st.get('image', 'n/a')}, "
          f"writable {st.get('writable')}")
    print_images(image_list(smp))
    try:
        info = smp.request(OP_READ, GROUP_IMAGE, IMG_ID_SLOT_INFO)
    except SmpError:
        return 0
    for image in info.get("images", []):
        sizes = ", ".join(f"slot {s['slot']} {s['size'] // 1024} KiB"
                          for s in image.get("slots", []))
        limit = image.get("max_image_size")
        print(f"  {sizes}" + (f", max image {limit // 1024} KiB" if limit else ""))
    if st.get("image") == "unconfirmed":
        print("the running image is not confirmed: confirm keeps it; after a "
              "trial swap, a reset without confirming goes back")
    elif st.get("image") == "pending":
        print("a swap happens at the next reset")
    return 0


def cmd_upload(smp, args):
    with open(args.file, "rb") as f:
        data = f.read()
    info = parse_image(data)
    print_file_info(args.file, info)
    sha = hashlib.sha256(data).digest()

    off, t0, chunk = 0, time.monotonic(), args.chunk
    while off < len(data):
        req = {"image": 0, "off": off, "data": data[off:off + chunk]}
        if off == 0:
            req.update(len=len(data), sha=sha)
        # Erasing as it goes, a chunk can wait on a 64 KiB flash erase.
        try:
            rsp = smp.request(OP_WRITE, GROUP_IMAGE, IMG_ID_UPLOAD, req, timeout=10.0)
        except TimeoutError:
            # A request the shell could not take in whole is dropped.  The
            # device answers the next one with the offset it really has.
            if chunk <= MIN_CHUNK:
                raise
            chunk //= 2
            print(f"\nno answer; retrying with {chunk} B per request", file=sys.stderr)
            continue
        if "off" not in rsp:
            raise RuntimeError(f"upload: unexpected response {rsp}")
        # The device may resume an earlier upload of the same image.
        off = rsp["off"]
        rate = off / max(time.monotonic() - t0, 1e-6)
        print(f"\r{off // 1024} / {len(data) // 1024} KiB  {rate / 1024:.1f} KiB/s ",
              end="", file=sys.stderr, flush=True)
    elapsed = time.monotonic() - t0
    print(file=sys.stderr)
    print(f"uploaded {len(data)} B in {elapsed:.1f} s "
          f"({len(data) / 1024 / max(elapsed, 1e-6):.1f} KiB/s)")

    img = other_image(smp)
    if img is None or info["hash"] is None or bytes(img.get("hash", b"")) != info["hash"]:
        print("error: the device does not list the uploaded image", file=sys.stderr)
        return 1
    if args.test:
        return mark_test(smp, info["hash"], args)
    return 0


def mark_test(smp, image_hash, args):
    smp.request(OP_WRITE, GROUP_IMAGE, IMG_ID_STATE, {"hash": image_hash, "confirm": False})
    print("marked for test: the next reset boots it once")
    if args.reset:
        return cmd_reset(smp, args)
    return 0


def cmd_test(smp, args):
    if args.hash:
        image_hash = bytes.fromhex(args.hash)
    else:
        img = other_image(smp)
        if img is None:
            print("error: no image in the other slot; upload one first", file=sys.stderr)
            return 1
        image_hash = bytes(img["hash"])
    return mark_test(smp, image_hash, args)


def cmd_revert(smp, args):
    if aurora_state(smp).get("image") == "unconfirmed":
        # Trial boot: MCUboot swaps the old image back at the next reset.
        print("running a trial boot: a reset goes back to the previous image")
        return cmd_reset(smp, args) if args.reset else 0
    img = other_image(smp)
    if img is None:
        # Swap-using-offset leaves the old image one sector early in slot 1,
        # where neither img_mgmt nor MCUboot take it as an update.
        print("error: no image to go back to; after a confirm, upload the old "
              "image again and test it", file=sys.stderr)
        return 1
    print(f"going back to {img.get('version')} in slot {img.get('slot')}")
    return mark_test(smp, bytes(img["hash"]), args)


def cmd_confirm(smp, _args):
    st = aurora_state(smp)
    if st.get("image") == "confirmed":
        print("the running image is already confirmed")
        return 0
    if st.get("image") == "pending":
        print("error: a swap is pending; reset first, then confirm the image it boots",
              file=sys.stderr)
        return 1
    smp.request(OP_WRITE, GROUP_IMAGE, IMG_ID_STATE, {"confirm": True})
    st = aurora_state(smp)
    print(f"confirmed; image {st.get('image')}")
    return 0 if st.get("image") == "confirmed" else 1


def cmd_erase(smp, _args):
    smp.request(OP_WRITE, GROUP_IMAGE, IMG_ID_ERASE, {"slot": 1}, timeout=30.0)
    print("erased the other slot")
    return 0


def cmd_reset(smp, args):
    smp.request(OP_WRITE, GROUP_OS, OS_ID_RESET, {})
    print("resetting")
    if not getattr(args, "wait", False):
        return 0
    smp.close()
    t0 = time.monotonic()
    new = wait_for_device(args.port, args.timeout)
    if new is None:
        print(f"error: no answer {args.timeout:.0f} s after the reset", file=sys.stderr)
        return 1
    print(f"back after {time.monotonic() - t0:.1f} s")
    try:
        return cmd_status(new, args)
    finally:
        new.close()


def explain(e):
    if e.group_err is not None:
        group, rc = e.group_err
        text = {GROUP_IMAGE: IMG_ERR, GROUP_AURORA: AURORA_ERR}.get(group, {}).get(rc)
        if text:
            return text
    if e.rc == 6:
        return f"{e} - the vehicle is not on the ground"
    return str(e)


def main():
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("-p", "--port", help="shell serial port (/dev/serial/by-id/...)")
    parser.add_argument("--timeout", type=float, default=90.0,
                        help="seconds to wait for the device after a reset "
                             "(default %(default)s; a swap takes a while)")
    sub = parser.add_subparsers(dest="cmd", required=True)

    p = sub.add_parser("info", help="version and board of an image file (no device)")
    p.add_argument("file")

    sub.add_parser("status", help="flight state, image status and both slots")

    p = sub.add_parser("upload", help="upload an image into the other slot")
    p.add_argument("file", help="zephyr.signed.bin of a sysbuild build")
    p.add_argument("--chunk", type=int, default=DEFAULT_CHUNK,
                   help="bytes per request (default %(default)s)")
    p.add_argument("--test", action="store_true", help="mark it for test afterwards")
    p.add_argument("--reset", action="store_true", help="with --test: reset afterwards")
    p.add_argument("--wait", action="store_true", help="with --reset: wait for the device")

    p = sub.add_parser("test", help="boot the image in the other slot once at the next reset")
    p.add_argument("hash", nargs="?", help="image hash (default: the other slot's)")
    p.add_argument("--reset", action="store_true", help="reset afterwards")
    p.add_argument("--wait", action="store_true", help="with --reset: wait for the device")

    p = sub.add_parser("revert", help="end a trial boot (reset without confirming), "
                       "or test the image uploaded into the other slot")
    p.add_argument("--reset", action="store_true", help="reset afterwards")
    p.add_argument("--wait", action="store_true", help="with --reset: wait for the device")

    sub.add_parser("confirm", help="keep the running image")
    sub.add_parser("erase", help="erase the other slot (cancels a pending test)")

    p = sub.add_parser("reset", help="reboot; a pending image is swapped in")
    p.add_argument("--wait", action="store_true", help="wait for the device and show status")

    args = parser.parse_args()
    # Results on stdout, errors and progress on stderr: keep them in order.
    sys.stdout.reconfigure(line_buffering=True)
    if args.cmd == "info":
        try:
            return cmd_info(None, args)
        except (OSError, ValueError) as e:
            print(f"error: {e}", file=sys.stderr)
            return 1
    if not args.port:
        parser.error("-p/--port is required")
    if not os.path.exists(args.port):
        parser.error(f"{args.port}: no such port")

    smp = Smp(args.port)
    try:
        return {"status": cmd_status, "upload": cmd_upload, "test": cmd_test,
                "revert": cmd_revert, "confirm": cmd_confirm, "erase": cmd_erase,
                "reset": cmd_reset}[args.cmd](smp, args)
    except SmpError as e:
        print(f"error: {explain(e)}", file=sys.stderr)
        return 1
    except (TimeoutError, ValueError) as e:
        print(f"error: {e}", file=sys.stderr)
        return 1
    finally:
        smp.close()


if __name__ == "__main__":
    sys.exit(main())
