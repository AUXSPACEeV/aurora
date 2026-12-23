# aurora_update.py

**Source:** [`tools/aurora_update.py`](https://github.com/AUXSPACEeV/aurora/blob/main/tools/aurora_update.py)

Updates the flight computer's firmware over the USB cable, through
MCUmgr's image group on the shell port. It does each step of an update as
its own command, so a ground station or a person can check the board in
between. What the board allows and why is described in
{ref}`the MCUmgr docs <mgmt-image>`.

Only boards with MCUboot support it: core65 and micrometer. The board only
accepts uploads, `test` and `erase` while the vehicle is on the ground
(`IDLE` or landed), and it does not arm while an update is unfinished.

## Usage

```sh
PORT=/dev/serial/by-id/usb-Espressif_USB_JTAG_serial_debug_unit_...-if00

# What a file holds: version and target board (no device needed)
python3 tools/aurora_update.py info build/sensor_board/zephyr/zephyr.signed.bin

# Flight state, image status, both slots
python3 tools/aurora_update.py -p $PORT status

# Upload into the other slot, mark it for one trial boot, reset into it
python3 tools/aurora_update.py -p $PORT upload build/sensor_board/zephyr/zephyr.signed.bin
python3 tools/aurora_update.py -p $PORT test
python3 tools/aurora_update.py -p $PORT reset --wait

# After your checks: keep it.  Or reset without confirming to go back.
python3 tools/aurora_update.py -p $PORT confirm

# Later: going back to an older version is a new update with its image file
python3 tools/aurora_update.py -p $PORT upload --test --reset --wait old/zephyr.signed.bin
python3 tools/aurora_update.py -p $PORT confirm
```

`upload --test --reset --wait` does the first three steps in one go.
Pick the port from `/dev/serial/by-id`: `/dev/ttyACM0` is not necessarily
the flight computer.

Do not flash over USB during a trial boot: MCUboot would swap the old
image back over the flashed one. Confirm or reset first.

Upload the `zephyr.signed.bin` of a sysbuild build (`west build --sysbuild`).
`zephyr.bin` has no MCUboot header and is refused before anything is sent.

## Commands

| Command | Does |
|---|---|
| `info FILE` | Version, target board and hash of an image file. The board is named from its protected `UUID_VID`/`UUID_CID` TLVs. |
| `status` | `state` and `image` from the aurora group, the image list and the slot sizes. |
| `upload FILE` | Uploads into slot 1 and checks that the device lists the image. Prints time and throughput. Uploading again over a pending image cancels it. `--chunk` sets the image bytes per request (128 by default); a request the device does not answer is resent at half the size. |
| `test [HASH]` | Marks the image in slot 1 (or `HASH`) for one trial boot. The board refuses images for another board or without a board ID. |
| `reset [--wait]` | `os reset`. A pending image is swapped in while MCUboot starts. `--wait` reconnects and shows `status` (`--timeout`, 90 s by default). |
| `confirm` | Keeps the running image after a trial boot. Refuses while a swap is pending. |
| `revert` | During a trial boot, resets without confirming, so MCUboot swaps the old image back. Otherwise it tests the image uploaded into slot 1, like `test`. After a confirm, the old image is no longer available: upload it again. |
| `erase` | Erases slot 1, which also cancels a pending test. |

## Errors

| Message | Cause |
|---|---|
| `the vehicle is not on the ground` | The flight lock refused the write (`rc 6`). |
| `the image is for another board` | `test` of an image whose board ID differs from the board's. |
| `the image has no board ID` | `test` of an image built before board IDs or for another project. Flash it over USB instead. |
| `an image is already pending` | `confirm` or `test` while a swap is pending: reset, or `erase`. |
| `no answer; retrying with N B per request` | The shell transport dropped a request it could not buffer. The upload continues with smaller requests. |

## How an update goes

```{image} /img/update_slot_timeline.drawio.svg
:alt: slots during an update
```

1. `upload` writes slot 1; the running firmware keeps flying the sensors.
2. `test` sets the pending flag. From now on the vehicle does not arm.
3. `reset`: the board closes its logs and reboots; MCUboot swaps the slots,
   which takes a while, then boots the new image once.
4. The new image runs unconfirmed and still does not arm. Check it, then
   `confirm`, and it arms again. Any reset before that brings the old image
   back.

The board never confirms an image by itself.

## Known limitations

- On micrometer@2, the USB console can stop receiving after a large SMP
  transfer (a Zephyr shell UART issue). Reset the board before an upload.
- Requests are paced line by line for the shell transport's two receive
  buffers, which limits the upload rate.

## Requirements

`pyserial` and `cbor2`, both in `tools/requirements.txt`. The SMP client is
[`aurora_smp.py`](https://github.com/AUXSPACEeV/aurora/blob/main/tools/aurora_smp.py).
