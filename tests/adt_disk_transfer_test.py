# POM2 — SPDX-License-Identifier: GPL-3.0-or-later
"""Exercise the CLI over a pseudo-terminal using ADTPro wide serial packets."""

import binascii
import functools
import operator
import os
from pathlib import Path
import pty
import select
import struct
import subprocess
import sys
import tempfile


def envelope(opcode, payload=b""):
    header = struct.pack("<BHB", 0xC1, len(payload), opcode)
    checksum = functools.partial(functools.reduce, operator.xor)
    return header + bytes([checksum(header)]) + (
        payload + bytes([checksum(payload)]) if payload else b""
    )


def image_packet(block, data, corrupt=False):
    # Fixtures use one constant byte per page. This encoder exercises the
    # zero run terminator and previous-byte carry across a page boundary.
    compressed = bytearray()
    last = 0
    for start in range(0, len(data), 256):
        value = data[start]
        assert data[start : start + 256] == bytes([value]) * 256
        if value != last:
            compressed.append((value - last) & 255)
        compressed.extend((0, 0))
        last = value
    header = struct.pack("<BHB", 0xC1, len(data), 0xD3)
    crc = binascii.crc_hqx(data, 0) ^ corrupt
    return (
        header
        + bytes([functools.reduce(operator.xor, header)])
        + struct.pack("<H", block)
        + compressed
        + struct.pack("<H", crc)
    )


def read(fd, count):
    data = b""
    while len(data) < count:
        assert select.select([fd], [], [], 4)[0], f"timeout reading {count} bytes, got {data!r}"
        data += os.read(fd, count - len(data))
    return data


def run_case(args, remote, expected=0, bootstrap=False):
    master, slave = pty.openpty()
    try:
        args = [sys.argv[1], "bootstrap" if bootstrap else "transfer",
                "--port", os.ttyname(slave), *args]
        with subprocess.Popen(args, stdout=subprocess.PIPE, stderr=subprocess.PIPE) as process:
            try:
                if not bootstrap:
                    assert select.select([process.stdout], [], [], 4)[0], "host did not start"
                    assert process.stdout.readline().startswith(b"Waiting for")
                remote(master)
                out, err = process.communicate(timeout=5)
                assert process.returncode == expected, (out, err)
            finally:
                if process.poll() is None:
                    process.kill()
    finally:
        os.close(master)
        os.close(slave)


def upload(fd, *, batch=False, error=0):
    if not batch:
        os.write(fd, envelope(0xDA, b"DISK\0"))
        assert read(fd, 3) == b"\0\0\2"
    os.write(fd, envelope(0xC2 if batch else 0xD0, b"DISK\0\2\0"))
    assert read(fd, 1) == b"\0"
    os.write(fd, image_packet(0, BLOCK, corrupt=True))
    assert read(fd, 1) == b"\x15"
    os.write(fd, image_packet(0, BLOCK))
    assert read(fd, 1) == b"\6"
    os.write(fd, image_packet(0, BLOCK))
    assert read(fd, 1) == b"\6"
    os.write(fd, image_packet(1, EMPTY))
    assert read(fd, 1) == b"\6"
    os.write(fd, image_packet(1, EMPTY))
    assert read(fd, 1) == b"\6"
    os.write(fd, envelope(0xD9, bytes([error])))


def download(fd):
    os.write(fd, envelope(0xDA, b"DISK.PO\0"))
    assert read(fd, 3) == b"\2\0\0"
    os.write(fd, envelope(0xC7, b"DISK.PO\0\2"))
    assert read(fd, 1) == b"\0"
    os.write(fd, envelope(0xCB, b"\6\0\0"))
    packet = image_packet(0, BLOCK + EMPTY)
    assert read(fd, len(packet)) == packet
    os.write(fd, envelope(0xCB, b"\x15\0\0"))
    assert read(fd, len(packet)) == packet
    os.write(fd, envelope(0xCB, b"\6\2\0"))


def batch_upload(fd):
    upload(fd, batch=True)
    upload(fd, batch=True)
    os.write(fd, envelope(0xD8))


def batch_invalid_home(fd, home):
    upload(fd, batch=True)
    os.write(fd, home)


def destination_appears(fd, destination):
    os.write(fd, envelope(0xD0, b"DISK\0\1\0"))
    assert read(fd, 1) == b"\0"
    destination.write_bytes(b"new host file")
    os.write(fd, image_packet(0, BLOCK))
    assert read(fd, 1) == b"\6"
    os.write(fd, envelope(0xD9, b"\0"))


def capture(fd, *, batch=False):
    os.write(fd, envelope(0xCD if batch else 0xCE, b"DISK\0\0\0"))
    assert read(fd, 1) == b"\0"
    for track in range(35):
        data = bytes([0x80 + track]) * (26 * 512)
        os.write(fd, image_packet(0, data))
        assert read(fd, 2) == b"\6\6"
    os.write(fd, envelope(0xD9, b"\0"))


BLOCK = bytes([0x80]) * 256 + bytes([0x81]) * 256
EMPTY = bytes(512)
with tempfile.TemporaryDirectory() as work:
    root = Path(work)
    # Argument errors must return usage (2) before opening volumes or serial devices.
    missing_device = str(root / "absent-device")
    missing_disk = str(root / "absent.po")
    invalid = [
        ["ports", "--baud", "9600"],
        ["ports", missing_disk],
        ["serve", "--port", missing_device, "--baud", "9600bps", missing_disk],
        ["serve", "--port", missing_device, "--baud", "19.2", missing_disk],
        ["serve", "--port", missing_device, "--baud", "4294976896", missing_disk],
        ["serve", "--port", "--read-only", missing_disk],
        ["transfer", "--port", "--batch", "--send", missing_disk],
        ["bootstrap", "--port", "--run", "--load", "0800", missing_disk],
        ["serve", "--port", missing_device, ""],
        ["serve", "--port", missing_device, missing_disk, ""],
    ]
    failures = []
    for args in invalid:
        result = subprocess.run([sys.argv[1], *args], capture_output=True, timeout=5)
        if result.returncode != 2 or b"Usage:" not in result.stderr:
            failures.append((args, result.returncode))
    assert not failures, failures
    image = root / "disk.po"
    run_case(["--receive", image], upload)
    assert image.read_bytes() == BLOCK + EMPTY
    run_case(["--send", image], download)
    run_case(["--receive", root / "failed.po"], lambda fd: upload(fd, error=1), expected=1)
    assert not (root / "failed.po").exists()
    (root / "disk-1.po").write_bytes(b"untouched")
    run_case(["--batch", root], batch_upload)
    assert (root / "disk-1.po").read_bytes() == b"untouched"
    assert (root / "disk-2.po").read_bytes() == (root / "disk-3.po").read_bytes() == BLOCK + EMPTY
    bad_checksum = envelope(0xD8)[:-1] + b"\0"
    for i, home in enumerate((bad_checksum, envelope(0xD8, b"\1"))):
        batch_dir = root / f"invalid-home-{i}"
        batch_dir.mkdir()
        run_case(["--batch", batch_dir], lambda fd: batch_invalid_home(fd, home), expected=1)
        assert (batch_dir / "disk-1.po").read_bytes() == BLOCK + EMPTY
    occupied = root / "occupied.po"
    run_case(["--receive", occupied], lambda fd: destination_appears(fd, occupied), expected=1)
    assert occupied.read_bytes() == b"new host file"
    run_case(["--capture", root / "raw.adtnib"], capture)
    raw = (root / "raw.adtnib").read_bytes()
    assert len(raw) == 35 * 26 * 512
    assert raw[0] == 0x80 and raw[26 * 512] == 0x81 and raw[-1] == 0x80 + 34
    def capture_batch(fd):
        capture(fd, batch=True)
        os.write(fd, envelope(0xD8))

    run_case(["--capture-batch", root], capture_batch)
    assert (root / "disk-1.adtnib").read_bytes() == raw
    binary = root / "bootstrap.bin"
    binary.write_bytes(bytes.fromhex("A9 27 60"))
    command = b"0800: A9 27 60\r0800G\r"
    def monitor(fd):
        assert read(fd, len(command)) == command

    run_case(["--load", "0800", "--run", binary], monitor, bootstrap=True)
