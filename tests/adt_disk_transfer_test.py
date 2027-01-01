# POM2 — SPDX-License-Identifier: GPL-3.0-or-later
"""`pom2_adt serve` over a pseudo-terminal: what the ADTPro client of a real
Apple II would send, through the whole tool — the port, the speed switch of
Speediboot, the engine, the folder. The protocol itself, byte for byte, is
pinned by adt_engine_test; this checks the plumbing around it."""

import binascii
import os
from pathlib import Path
import pty
import select
import signal
import subprocess
import sys
import tempfile
import time


def envelope(opcode, payload=b""):
    header = bytes([0xC1, len(payload) & 0xFF, len(payload) >> 8, opcode])
    check = 0
    for b in header:
        check ^= b
    out = header + bytes([check])
    if payload:
        check = 0
        for b in payload:
            check ^= b
        out += payload + bytes([check])
    return out


def request(opcode, name, extra=b""):
    return envelope(opcode, bytes(c | 0x80 for c in name.encode()) + b"\0" + extra)


def ack(kind, block):
    return envelope(0xCB, bytes([kind, block & 0xFF, block >> 8]))


def summary(errors=0):
    return envelope(0xD9, bytes([errors]))


def data_packet(data, block):
    """The client's RLE: a difference, or a zero then where the run ends."""
    out = bytearray([0xC1, len(data) & 0xFF, len(data) >> 8, 0xD3])
    out.append(out[0] ^ out[1] ^ out[2] ^ out[3])
    out += bytes([block & 0xFF, block >> 8])
    prev = 0
    for base in range(0, len(data), 256):
        pos = 0
        while pos < 256:
            v = data[base + pos]
            d = (v - prev) & 0xFF
            prev = v
            out.append(d)
            pos += 1
            if d == 0:
                while pos < 256 and data[base + pos] == v:
                    pos += 1
                out.append(pos & 0xFF)
    crc = binascii.crc_hqx(data, 0)
    out += bytes([crc & 0xFF, crc >> 8])
    return bytes(out)


def read(fd, count, timeout=30.0):
    data = b""
    deadline = time.monotonic() + timeout
    while len(data) < count:
        left = deadline - time.monotonic()
        assert left > 0 and select.select([fd], [], [], left)[0], \
            f"timeout reading {count} bytes, got {data!r}"
        data += os.read(fd, count - len(data))
    return data


def wait_log(process, line, timeout=30.0):
    """The tool's own log, up to and including this whole line."""
    data = b""
    deadline = time.monotonic() + timeout
    fd = process.stdout.fileno()
    while line not in data:
        left = deadline - time.monotonic()
        assert left > 0 and select.select([fd], [], [], left)[0], \
            f"timeout waiting for {line!r}, got {data!r}"
        more = os.read(fd, 4096)
        assert more, f"pom2_adt ended before {line!r}: {data!r}"
        data += more


def quiet(fd, seconds=0.3):
    assert not select.select([fd], [], [], seconds)[0], "unexpected bytes from the server"


def wait_for(path, timeout=30.0):
    deadline = time.monotonic() + timeout
    while not path.exists():
        assert time.monotonic() < deadline, f"{path} never appeared"
        time.sleep(0.02)


tool = sys.argv[1]
with tempfile.TemporaryDirectory() as work:
    root = Path(work)

    # Argument errors: usage (2) before any port or file is opened.
    missing = str(root / "absent-device")
    invalid = [
        ["ports", "--baud", "9600"],
        ["serve"],
        ["serve", "--port", missing, "--baud", "9600bps"],
        ["serve", "--port", missing, "--baud", "19.2"],
        ["serve", "--port", missing, "--boot-baud", "-1"],
        ["serve", "--port", "--read-only"],
        ["serve", "--port", missing, "--dir"],
        ["serve", "--port", missing, "--dir", "--speediboot"],
        ["serve", "--port", missing, "a.po", "b.po", "c.po"],
        ["transfer", "--port", missing, "--send", "x.po"],   # gone: the server does it
    ]
    invalid += [
        ["serve", "--udp", "192.168.1.5"],            # a space for the = : not a volume
        ["serve", "--udp=127.0.0.1:70000"],
        ["serve", "--audio", "--volume", "150"],
        ["serve", "--udp", "--speediboot"],
        ["serve", "--port", missing, "--udp"],        # one transport
        ["wav", "--boot", "prodos"],                  # no --out
        ["wav", "--boot", "nothing", "--out", str(root / "x.wav")],
        ["unwav"],
    ]
    failures = []
    for args in invalid:
        result = subprocess.run([tool, *args], capture_output=True, timeout=30)
        # ONE line that says what is wrong and where the help is — not the
        # whole usage, which hides the reason.
        lines = result.stderr.decode().strip().splitlines()
        if (result.returncode != 2 or len(lines) != 1 or not lines[0].startswith("pom2_adt: ")
                or "--help" not in lines[0] or b"Usage:" in result.stderr):
            failures.append((args, result.returncode, result.stderr))
    assert not failures, failures
    # --help is not an error: the usage on stdout, status 0.
    for flag in ("--help", "-h", "help"):
        result = subprocess.run([tool, flag], capture_output=True, timeout=30)
        assert result.returncode == 0 and b"Usage:" in result.stdout and not result.stderr, flag
    # What cannot be served is named before anything opens (status 1).
    result = subprocess.run([tool, "serve", "--udp=127.0.0.1:0", "--dir", str(root / "nowhere")],
                            capture_output=True, timeout=30)
    assert result.returncode == 1 and b"no such folder" in result.stderr, result.stderr
    dos = root / "game.dsk"
    dos.write_bytes(bytes(143360))
    result = subprocess.run([tool, "serve", "--udp=127.0.0.1:0", "--dir", str(root), str(dos)],
                            capture_output=True, timeout=30)
    assert result.returncode == 1 and b"DOS 3.3 sector order" in result.stderr, result.stderr
    # wav / unwav never write over their input, nor an existing file without --force.
    sound = root / "tape.wav"
    payload = root / "payload.bin"
    payload.write_bytes(bytes(range(256)))
    def run(*args):
        return subprocess.run([tool, *args], capture_output=True, timeout=30)
    assert run("wav", "--file", str(payload), "--out", str(payload)).returncode == 1
    assert payload.read_bytes() == bytes(range(256))
    assert run("wav", "--file", str(payload), "--out", str(sound), "--leader", "400").returncode == 0
    first = sound.read_bytes()
    result = run("wav", "--file", str(payload), "--out", str(sound), "--leader", "500")
    assert result.returncode == 1 and b"--force" in result.stderr and sound.read_bytes() == first
    assert run("wav", "--file", str(payload), "--out", str(sound), "--leader", "500", "--force").returncode == 0
    assert sound.read_bytes() != first
    result = run("wav", "--file", str(payload), "--out", str(root / "no" / "x.wav"))
    assert result.returncode == 1 and b"does not exist" in result.stderr, result.stderr
    result = run("unwav", str(sound), "--out", str(sound))
    assert result.returncode == 1 and b"input file itself" in result.stderr
    decoded = root / "decoded.bin"
    assert run("unwav", str(sound), "--out", str(decoded)).returncode == 0
    assert decoded.read_bytes() == bytes(range(256))
    # A damaged recording: status 1, and --out only with --force.
    damaged = bytearray(sound.read_bytes())
    middle = len(damaged) * 3 // 4
    for i in range(middle, middle + 400, 2):       # 200 samples of silence inside the data
        damaged[i] = damaged[i + 1] = 0
    bad = root / "damaged.wav"
    bad.write_bytes(bytes(damaged))
    kept = root / "kept.bin"
    result = run("unwav", str(bad), "--out", str(kept))
    assert result.returncode == 1 and not kept.exists(), (result.returncode, result.stdout, result.stderr)
    result = run("unwav", str(bad), "--out", str(kept), "--force")
    assert result.returncode == 1 and kept.exists(), (result.returncode, result.stdout, result.stderr)

    folder = root / "disks"
    folder.mkdir()
    boot = root / "adtpro"
    boot.mkdir()
    (boot / "grub2.dmp").write_bytes(b"CALL -151\r\n300G\r\n")
    (boot / "PDSpeed.raw").write_bytes(bytes([0x42]) * 300)
    (boot / "adtpro.raw").write_bytes(bytes([0x24]) * 200)

    master, slave = pty.openpty()
    try:
        args = [tool, "serve", "--port", os.ttyname(slave), "--dir", str(folder),
                "--bootstrap", str(boot), "--speediboot"]
        with subprocess.Popen(args, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                              bufsize=0) as process:
            try:
                # Speediboot: the loader as Monitor text, CR as $8D, LF dropped,
                # a pause after each line; what the Apple echoes meanwhile is
                # dropped, and once the last pause is over the server answers.
                assert read(master, 10) == b"CALL -151\x8d"
                os.write(master, b"\xc1\xc3\xc1\xcc")        # "ACAL" echoed: ignored
                assert read(master, 5) == b"300G\x8d"
                # The last line's pause: input is dropped until the tool is back
                # at the run speed, which it logs after the discard.
                wait_log(process, b"pom2_adt: 115200 baud\n")
                os.write(master, envelope(0xC6, b"\xb2"))    # '2': ProDOS
                reply = read(master, 3 + 300)
                assert reply[:3] == b"P\x2c\x01" and reply[3:] == bytes([0x42]) * 300, reply[:8]
                os.write(master, envelope(0xC6, b"\xb6"))    # '6': the client
                reply = read(master, 3 + 200)
                assert reply[:3] == b"A\xc8\x00", reply[:8]

                # Receive on the Apple's side = a disk sent to the host.
                disk = bytes(range(256)) * 2 + bytes([0x55]) * 512
                os.write(master, request(0xD0, "NEW", bytes([2, 0])))
                assert read(master, 1) == b"\0"
                os.write(master, data_packet(disk, 0))
                assert read(master, 1) == b"\x06"
                os.write(master, summary(0))
                wait_for(folder / "NEW.po")
                assert (folder / "NEW.po").read_bytes() == disk

                # And back: its size, then the get, packet by packet.
                os.write(master, request(0xDA, "NEW.PO"))
                assert read(master, 3) == b"\x02\x00\x00"
                os.write(master, request(0xC7, "NEW.PO", bytes([16])))
                assert read(master, 1) == b"\0"
                os.write(master, ack(0x06, 0))
                packet = data_packet(disk, 0)
                assert read(master, len(packet)) == packet
                os.write(master, ack(0x06, 2))
                quiet(master)
                os.write(master, summary(0))

                # A name outside the folder is refused.
                os.write(master, request(0xD0, "../EVIL", bytes([1, 0])))
                assert read(master, 1) == b"\x02"
                assert not (root / "EVIL.po").exists()

                process.send_signal(signal.SIGTERM)
                out, err = process.communicate(timeout=30)
                assert process.returncode == 0, (out, err)
                assert b"2 disk(s) moved" in out, out
            finally:
                if process.poll() is None:
                    process.kill()
    finally:
        os.close(master)
        os.close(slave)

print("adt_disk_transfer: pom2_adt serve passed")
