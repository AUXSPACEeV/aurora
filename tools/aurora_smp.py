#!/usr/bin/env python3
# Copyright (c) 2026 Auxspace e.V.
# SPDX-License-Identifier: Apache-2.0
"""Minimal SMP (MCUmgr) client for the AURORA flight computer's shell UART.

SMP shares the shell console: requests and responses travel as base64
frames, each line starting with ``06 09`` (first line) or ``04 14``
(continuation), carrying ``len16 + packet + crc16``.  Other shell output on
the same port is ignored.

Only what the AURORA tools need: one request at a time, SMP version 2.
"""

import base64
import struct
import time

import cbor2
import serial

OP_READ = 0
OP_WRITE = 2

GROUP_OS = 0
GROUP_FS = 8
GROUP_AURORA = 64

#: ``mcumgr_err_t`` names for the codes a tool is likely to see.
MGMT_ERR = {
    1: "EUNKNOWN", 2: "ENOMEM", 3: "EINVAL", 4: "ETIMEOUT", 5: "ENOENT",
    6: "EBADSTATE", 7: "EMSGSIZE", 8: "ENOTSUP", 9: "ECORRUPT", 10: "EBUSY",
    11: "EACCESSDENIED",
}

#: Base64 characters per frame line; a line is at most 127 bytes.
_LINE_B64 = 120

#: Pause between the lines of one request: the shell transport only has
#: two receive line buffers (CONFIG_MCUMGR_TRANSPORT_SHELL_RX_BUF_COUNT).
_LINE_GAP_S = 0.005


class SmpError(Exception):
    """The device answered with an error code."""

    def __init__(self, rc, group_err=None):
        self.rc = rc
        self.group_err = group_err
        if group_err is not None:
            msg = f"group {group_err[0]} error {group_err[1]}"
        else:
            msg = f"rc {rc} ({MGMT_ERR.get(rc, '?')})"
        super().__init__(msg)


def crc16_xmodem(data):
    crc = 0
    for b in data:
        crc ^= b << 8
        for _ in range(8):
            crc = ((crc << 1) ^ 0x1021) if crc & 0x8000 else crc << 1
            crc &= 0xFFFF
    return crc


class Smp:
    """SMP over a serial port shared with the Zephyr shell."""

    def __init__(self, port, baudrate=115200):
        self.port = serial.Serial(port, baudrate, timeout=0.01)
        self._seq = 0
        self._rx = b""

    def close(self):
        self.port.close()

    def _send(self, pkt):
        body = struct.pack(">H", len(pkt) + 2) + pkt + struct.pack(">H", crc16_xmodem(pkt))
        b64 = base64.b64encode(body)
        first = True
        while b64:
            chunk, b64 = b64[:_LINE_B64], b64[_LINE_B64:]
            self.port.write((b"\x06\x09" if first else b"\x04\x14") + chunk + b"\n")
            first = False
            if b64:
                time.sleep(_LINE_GAP_S)

    def _recv_frame(self, deadline):
        data, expect = b"", None
        while time.monotonic() < deadline:
            self._rx += self.port.read(max(1, self.port.in_waiting))
            while b"\n" in self._rx:
                line, self._rx = self._rx.split(b"\n", 1)
                line = line.rstrip(b"\r")
                start, cont = line.find(b"\x06\x09"), line.find(b"\x04\x14")
                if start >= 0:
                    data = base64.b64decode(line[start + 2:])
                elif cont >= 0 and data:
                    data += base64.b64decode(line[cont + 2:])
                else:
                    continue
                if expect is None and len(data) >= 2:
                    expect = struct.unpack(">H", data[:2])[0]
                if expect is not None and len(data) - 2 >= expect:
                    pkt, crc = data[2:expect], data[expect:expect + 2]
                    if crc16_xmodem(pkt) != struct.unpack(">H", crc)[0]:
                        data, expect = b"", None
                        continue
                    return pkt
        return None

    def request(self, op, group, cmd, payload=None, timeout=3.0):
        """Send one request; return the decoded response map.

        Raises :class:`SmpError` if the response carries an error and
        :class:`TimeoutError` if none arrives.
        """
        body = cbor2.dumps(payload or {})
        seq = self._seq
        self._seq = (self._seq + 1) & 0xFF
        hdr = struct.pack(">BBHHBB", op | (1 << 3), 0, len(body), group, seq, cmd)
        self._send(hdr + body)

        deadline = time.monotonic() + timeout
        while True:
            pkt = self._recv_frame(deadline)
            if pkt is None:
                raise TimeoutError(f"no response to group {group} id {cmd}")
            if len(pkt) >= 8 and pkt[6] == seq:
                break

        rsp = cbor2.loads(pkt[8:]) if len(pkt) > 8 else {}
        if rsp.get("rc", 0) != 0:
            raise SmpError(rsp["rc"])
        if "err" in rsp:
            raise SmpError(None, (rsp["err"].get("group"), rsp["err"].get("rc")))
        return rsp
