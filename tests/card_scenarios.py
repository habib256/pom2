"""Guest-visible peripheral scenarios. All writes go to private media."""
import hashlib
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile
import time
import zlib

import peripheral_media

ROOT = Path(__file__).resolve().parents[1]


class Guest:
    # Set while a host process answers the guest: its time then runs no faster
    # than the Apple's, so the guest's own timeouts leave the host time to answer.
    paced = False
    due = 0.0   # when the paced slices run so far should have ended

    def __init__(self, tool, mode, disk, argument=0, *extra):
        self.proc = subprocess.Popen([tool, mode, disk, str(argument), *extra], stdin=subprocess.PIPE,
                                     stdout=subprocess.PIPE, text=True, cwd=ROOT,
                                     env=dict(os.environ, POM2_MEDIA_WRITE_DEFAULT="writable"))

        if self.proc.stdout.readline().strip() != "READY":
            code = self.proc.wait()
            self.proc.stdin.close()
            self.proc.stdout.close()
            if code == 77:
                sys.exit(77)
            raise RuntimeError(f"machine failed to start, exit {code}")

    def command(self, value):
        self.proc.stdin.write(value + "\n")
        self.proc.stdin.flush()
        result = self.proc.stdout.readline()
        if not result:
            raise RuntimeError(f"machine exited {self.proc.wait()} during {value}")
        return result.rstrip("\n")

    def run(self, cycles):
        if not self.paced:
            self.command(f"run {cycles}")
            return
        while cycles > 0:
            part = min(cycles, 20000)
            # A late sleep is made up by the next slices, up to 100 ms: a busy
            # host oversleeps every one, and the lateness must not add up.
            self.due = max(self.due, time.monotonic() - 0.1) + part / 1022727  # the machine's clock
            self.command(f"run {part}")
            ahead = self.due - time.monotonic()
            if ahead > 0:
                time.sleep(ahead)
            cycles -= part

    def type(self, keys, pace=50000):
        for key in keys:
            self.command(f"key {ord(key)}")
            self.run(pace)

    def ram(self, address, length):
        return bytes.fromhex(self.command(f"ram {address} {length}"))

    def screen(self, width=40):
        return self.command(f"screen {width}").replace("|", "\n")

    def wait_until(self, ready, what, width=40):
        """Run the guest until ready(), for at most 80 million cycles."""
        for _ in range(160):
            if ready():
                return
            self.run(500000)
        raise RuntimeError(f"timeout waiting for {what}: " + self.screen(width))

    def wait_for(self, marker, width=40):
        self.wait_until(lambda: marker in self.screen(width), marker, width)

    def wait_prompt(self):
        """Wait for BASIC's prompt, alone on the last line in use."""
        def ready():
            lines = self.screen().split()
            return bool(lines) and lines[-1].rstrip("`") == "]"
        self.wait_until(ready, "the BASIC prompt")

    def __enter__(self):
        return self

    def __exit__(self, kind, value, trace):
        self.proc.stdin.close()
        code = self.proc.wait()
        self.proc.stdout.close()
        if code and not kind:
            raise RuntimeError("machine failed on shutdown")


def make_flux(machine, source, target):
    cells = target.with_suffix(".cells")
    subprocess.run([machine, "cells", source, cells], check=True)
    woz = bytearray(1536)
    woz[:8] = b"WOZ2\xff\x0a\x0d\x0a"
    struct.pack_into("<4sI", woz, 12, b"INFO", 60)
    woz[20:22] = bytes([3, 1])
    woz[25:57] = b"POM2 DOS flux scenario".ljust(32)
    woz[57], woz[59] = 1, 32
    struct.pack_into("<4sI", woz, 80, b"TMAP", 160)
    woz[88:248] = bytes([255]) * 160
    flux_map = bytearray(woz[88:248])
    largest = 0
    for track, bits in enumerate(cells.read_bytes().splitlines()):
        # 125 ns ticks. Switch between 31 and 33 every 128 cells.
        stream = bytearray()
        delta = 0
        # Rotate to end at a transition so the revolution closes exactly.
        last = bits.rindex(b"1") + 1
        for i, bit in enumerate(bits[last:] + bits[:last]):
            delta += 31 if (i // 128) % 2 else 33
            if bit == 49:
                extra, tail = divmod(delta, 255)
                stream.extend(b"\xff" * extra)
                stream.append(tail)
                delta = 0
        blocks = (len(stream) + 511) // 512
        struct.pack_into("<HHI", woz, 256 + 8*track, len(woz)//512, blocks, len(stream))
        woz.extend(stream.ljust(blocks*512, b"\0"))
        largest = max(largest, blocks)
        for q in range(max(0, track*4-1), track*4+2):
            flux_map[q] = track
    struct.pack_into("<4sI", woz, 248, b"TRKS", len(woz)-256)
    struct.pack_into("<HHH", woz, 64, largest, len(woz)//512, largest)
    woz.extend(struct.pack("<4sI", b"FLUX", 160) + flux_map)
    struct.pack_into("<I", woz, 8, zlib.crc32(woz[12:]))
    target.write_bytes(woz)


def flux(tool, dos, tmp):
    master = tmp / "master.dsk"
    source = ROOT / "disks_5.4/dsk/dos33_master.dsk"
    if not source.exists():
        sys.exit(77)
    shutil.copyfile(source, master)
    payload = bytes((i * 73 + i//256) % 256 for i in range(777))
    host = tmp / "proof.bin"
    host.write_bytes(payload)
    subprocess.run([dos, "-t", "B", "-a", "2000", master, "put", host, "HOSTFILE"], check=True)
    disk = tmp / "guest.woz"
    make_flux(tool, master, disk)
    with Guest(tool, "disk", disk) as guest:
        guest.run(12000000)
        guest.type("NEW\r")
        guest.run(1000000)
        guest.type("10 PRINT 123*456\r")
        guest.run(1000000)
        guest.type("SAVE FLUXCHECK\r")
        guest.run(15000000)
        guest.type("BLOAD HOSTFILE,A8192\r")
        guest.run(10000000)
        if guest.ram(8192, len(payload)) != payload:
            raise RuntimeError(guest.screen())
        guest.type("BSAVE GUESTFILE,A8192,L777\r")
        guest.run(4000000)
        guest.command("eject")
    raw = disk.read_bytes()
    if raw[88:248] != bytes([255])*160 or zlib.crc32(raw[12:]) != int.from_bytes(raw[8:12], "little"):
        raise ValueError("flux write-back changed the map or invalidated the CRC")
    with Guest(tool, "disk", disk) as guest:
        guest.run(12000000)
        guest.type("BLOAD GUESTFILE,A12288\r")
        guest.run(10000000)
        if guest.ram(12288, len(payload)) != payload:
            raise RuntimeError(guest.screen())
        guest.type("RUN FLUXCHECK\r")
        guest.run(8000000)
        if "56088" not in [line.strip() for line in guest.screen().splitlines()]:
            raise RuntimeError(guest.screen())



def shared_disk(tool, dos, tmp):
    master = ROOT / "disks_5.4/dsk/dos33_master.dsk"
    if not master.exists():
        sys.exit(77)
    disk = tmp / "mounted.dsk"

    def build(seed, target):
        shutil.copyfile(master, target)
        # Executable at $2000: LDA #seed, STA $6000, RTS. Span four DOS sectors.
        code = bytes([0xa9, seed, 0x8d, 0, 0x60, 0x60]) + bytes(
            (seed + i * 19) % 256 for i in range(771))
        binary = tmp / "build.bin"
        binary.write_bytes(code)
        subprocess.run([dos, "-t", "B", "-a", "2000", target, "put", binary, "BUILD"], check=True)
        return code

    first = build(0x21, disk)
    replacement = tmp / "next.dsk"
    second = build(0x5c, replacement)

    def load(guest, address, expected):
        guest.type(f"BLOAD BUILD,A{address}\r")
        guest.run(12000000)
        if guest.ram(address, len(expected)) != expected:
            raise RuntimeError(f"BLOAD at {address} differs from expected build: " + guest.screen())

    with Guest(tool, "disk", disk) as guest:
        guest.run(12000000)
        load(guest, 8192, first)
        guest.type("POKE 25000,93\r")
        guest.type("CALL 8192\r")
        guest.run(100000)
        if guest.ram(24576, 1) != first[1:2]:
            raise RuntimeError("first build did not execute")
        os.replace(replacement, disk)
        load(guest, 12288, first)  # fresh RAM, same process and mounted tracks
        # Slot 6 motor-on/off switches. While spinning, the old tracks stay
        # attached even if the host requests the new build.
        guest.command("motor 1")
        if guest.command("reload") == "OK":
            raise RuntimeError("reload replaced the surface while the motor was running")
        guest.command("motor 0")
        guest.run(2000000)
        outcome = guest.command("reload")
        if outcome != "OK":
            raise RuntimeError(outcome)
        load(guest, 16384, second)
        guest.type("CALL 16384\r")
        guest.run(100000)
        if guest.ram(24576, 1) != second[1:2] or guest.ram(25000, 1) != b"]":
            raise RuntimeError("second build or uninterrupted guest RAM differs")
        guest.type("BSAVE GUESTCOPY,A16384,L777\r")
        guest.run(15000000)
        if guest.command("reload") == "OK":
            raise RuntimeError("reload discarded unsaved guest changes")
        guest.command("eject")
    extracted = tmp / "recovered"
    for name in ("BUILD", "GUESTCOPY"):
        subprocess.run([dos, disk, "get", name, extracted], check=True)
        if extracted.read_bytes() != second:
            raise RuntimeError(f"{name} differs from the external build after guest save")


def media(name, digest, tmp):
    source = peripheral_media.find(name)
    if source is None:
        sys.exit(77)
    if hashlib.sha256(source.read_bytes()).hexdigest() != digest:
        raise ValueError(f"{name}: unexpected disk revision")
    disk = tmp / source.name
    shutil.copyfile(source, disk)
    return disk


def printshop(tool, renderer, tmp):
    disk = media("POM2_PRINTSHOP_DISK", "32f33ff8ad2088d29bf63f46ff79a78f74178ea5ebbd8bf4d14ca0ba95ae6479", tmp)
    with Guest(tool, "printer", disk) as guest:
        guest.run(30000000)
        guest.type("\n"*6 + "\r", 150000)  # Main menu: Setup
        guest.run(8000000)
        # ImageWriter, four colours, Apple II Parallel, slot, drives, test.
        for keys in ("\r", "\r", "\n\r", "\r", "\r", "\r"):
            guest.type(keys, 150000)
            guest.run(2000000)
        capture = tmp / "welcome.bin"
        capture.write_bytes(bytes.fromhex(guest.command("spool")))
    subprocess.run([renderer], check=True, env=dict(os.environ, POM2_PRINTSHOP_CAPTURE=str(capture)))


def contiki(tool, prodos, tmp):
    import socket
    disk = media("POM2_CONTIKI_DISK", "001cb166b5f7d2e0cfa3f4004f06a15eb38640a486cfbf5a6bdb1dae800590db", tmp)
    # Start WEBSERV.SYSTEM directly and preconfigure the four IPv4 fields,
    # slot 3 and the Ethernet driver on the private guest volume.
    for name in ("MENU.SYSTEM", "ETHCONFI.SYSTEM", "IPCONFIG.SYSTEM"):
        subprocess.run([prodos, disk, "rm", name], check=True)
    config = tmp / "contiki.cfg"
    config.write_bytes(bytes([10,0,2,15, 255,255,255,0, 10,0,2,2, 10,0,2,3, 3,0]) + b"w5100.eth")
    subprocess.run([prodos, "--raw", "-t", "BIN", "-a", "0", disk, "put", config, "CONTIKI.CFG"], check=True)
    with socket.socket() as reserve:
        reserve.bind(("127.0.0.1", 0))
        port = reserve.getsockname()[1]
    with Guest(tool, "network", disk, port) as guest:
        guest.run(30000000)
        guest.paced = True
        with socket.create_connection(("127.0.0.1", port), timeout=30) as client:
            client.sendall(b"GET /index.htm HTTP/1.0\r\n\r\n")
            client.setblocking(False)
            response = bytearray()
            for _ in range(1200):
                guest.run(50000)
                try:
                    chunk = client.recv(65536)
                except BlockingIOError:
                    continue
                if not chunk:
                    break
                response.extend(chunk)
            else:
                raise RuntimeError("HTTP connection never closed: "+guest.screen())
    expected = tmp / "index.htm"
    subprocess.run([prodos, "--raw", disk, "get", "INDEX.HTM", expected], check=True)
    header, _, body = response.partition(b"\r\n\r\n")
    if not header.startswith(b"HTTP/1.0 200 OK") or body != expected.read_bytes():
        raise ValueError(f"HTTP response differs from INDEX.HTM: {response[:180]!r}")



def wget(tool, prodos, tmp):
    from http.server import BaseHTTPRequestHandler, HTTPServer
    from threading import Thread
    disk = media("POM2_IP65_DISK", "840da231622b3b371ee311d2dd4d03b22426f1e64eb19e614477ec0802b603fb", tmp)
    body = bytes((i*17 + i//251) % 256 for i in range(2201))
    requests = []

    class Handler(BaseHTTPRequestHandler):
        def do_GET(self):
            requests.append(self.path)
            self.send_response(200)
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)

    with HTTPServer(("127.0.0.1", 0), Handler) as server:
        thread = Thread(target=server.serve_forever)
        thread.start()
        try:
            with Guest(tool, "network", disk) as guest:
                guest.run(12000000)
                guest.type("-WGET65\r")
                guest.wait_for("URL?")
                guest.paced = True   # the host's server answers from here on
                guest.type(f"http://127.0.0.1:{server.server_port}/proof.bin\r")
                guest.wait_for("File?")
                guest.type("PROOF\r")
                guest.wait_for("Disconnecting - Ok")
                if requests != ["/proof.bin"]:
                    raise RuntimeError(guest.screen())
                guest.command("eject")
        finally:
            server.shutdown()
            thread.join()
    extracted = tmp / "received.bin"
    subprocess.run([prodos, "--raw", disk, "get", "PROOF", extracted], check=True)
    if extracted.read_bytes() != body:
        raise ValueError("WGET65 file differs from HTTP response")


def telnet(tool, unused, tmp):
    import select
    import socket
    disk = media("POM2_IP65_DISK", "840da231622b3b371ee311d2dd4d03b22426f1e64eb19e614477ec0802b603fb", tmp)
    with socket.socket() as listener:
        listener.bind(("127.0.0.1", 0))
        listener.listen()
        listener.settimeout(30)
        with Guest(tool, "network", disk) as guest:
            guest.run(12000000)
            guest.type("-TELNET65\r")
            guest.wait_for("Hostname", 80)
            guest.type("127.0.0.1\r")
            guest.wait_for("Port Num", 80)
            guest.paced = True   # the host's listener answers from here on
            guest.type(str(listener.getsockname()[1]) + "\r")
            guest.wait_until(lambda: select.select([listener], [], [], 0)[0], "the connection", 80)
            with listener.accept()[0] as peer:
                peer.sendall(b"\r\nPOM2 BBS\r\n")
                guest.wait_for("POM2 BBS", 80)
                guest.type("HELLO FROM APPLE\r", 1000000)
                peer.settimeout(30)
                received = bytearray()
                while b"\r" not in received and len(received) < 1024:
                    guest.wait_until(lambda: select.select([peer], [], [], 0)[0], "the typed line", 80)
                    part = peer.recv(256)
                    if not part:
                        break
                    received.extend(part)
                if received.split(b"\r")[0] != b"HELLO FROM APPLE":
                    raise RuntimeError(f"unexpected Telnet65 line: {received!r}")
                peer.sendall(b"\r\nREPLY 7391\r\n")
                guest.wait_for("REPLY 7391", 80)
            guest.wait_for("Disconnected", 80)


def joyport(tool, unused, tmp):
    disk = media("POM2_JOYPORT_READOUT", "fe63526b51de902f640b6ea904d950ef14c32635105820973e71b7c09e3d1055", tmp)
    with Guest(tool, "joyport", disk) as guest:
        guest.run(12000000)
        for left, right in ((17, 14), (14, 17)):
            guest.command(f"contacts {left} {right}")
            guest.run(1000000)
            rows = guest.screen().splitlines()
            for row, mask in enumerate((1, 2, 4, 8, 16), 4):
                for column, state in ((9, left), (21, right)):
                    if rows[row][column:column+6].strip() != ("CLOSED" if mask & state else "OPEN"):
                        raise RuntimeError(guest.screen())
    program = media("POM2_JOYPORT_DIAGNOSTIC", "cf064598d4acdc14349d1d1767f766e647097bf029a4b1c9964cc713625cb7c5", tmp)
    with Guest(tool, "joyport", program) as guest:
        guest.wait_for("CHOOSE A TEST")
        guest.command("contacts 0 0")
        guest.type("1")
        guest.wait_for("PRESS SPACE")
        guest.type(" ")
        guest.wait_for("SPACE: TRY THIS STEP AGAIN")
        guest.run(300000)
        guest.type(" ", 20000)
        guest.run(100000)
        screen = guest.screen()
        if "RIGHT JOYSTICK: PUSH IT RIGHT" not in screen or "NOTHING HAPPENED" in screen:
            raise RuntimeError(screen)
        guest.command("contacts 8 0")
        guest.wait_for("RIGHT JOYSTICK: PUSH IT LEFT")


def kermit(tool, unused, tmp):
    disk = media("POM2_KERMIT_DISK", "75a5f7c8bdb212291873ed1ac3ff6ffbb3b21b75a622318a352984387e7d9535", tmp)
    with Guest(tool, "serial", disk) as guest:
        guest.run(30000000)
        steps = [
            ("-KERMIT.INSTALL\r", "WHICH DRIVER?"), ("1", "PRESS RETURN TO ACCEPT"),
            ("\r", "RUN KERMIT.SETUP NOW?"), ("Y", "CHANGE ESCAPE CHARACTER TO ESC?"),
            ("N", "XON/XOFF FLOW CONTROL?"), ("N", "WHICH TERMINAL?"),
            ("3", "WHICH TYPE? (1 - 4)"), ("4", "WHICH TYPE? (1 - 5)"),
            ("1", "WHICH PROTOCOL?"), ("1", "MODEM IN SLOT 2?"),
            ("Y", "PRINTER IN SLOT 1?"), ("Y", "WHICH SPEED?"),
            ("6", "80 COLUMN DISPLAY?"), ("Y", "IN SLOT 3?"),
            ("Y", "CHANGE SOMETHING?"), ("N", "BREAK IN 920"), ("CLOSE\r", "]CLOSE"),
        ]
        for keys, prompt in steps:
            guest.type(keys)
            guest.wait_for(prompt)
            guest.run(500000)
        guest.type("-KERMIT\r")
        guest.wait_for("UNLOCK", 80)
        guest.wait_for("KERMIT-65>", 80)
        guest.type("PWD\r")
        guest.wait_for("PREFIX IS", 80)


if __name__ == "__main__":
    scenario, machine, utility = sys.argv[1:]
    with tempfile.TemporaryDirectory() as temporary:
        {"telnet": telnet, "joyport": joyport, "shared_disk": shared_disk, "flux": flux, "printshop": printshop, "contiki": contiki, "wget": wget, "kermit": kermit}[scenario](
            machine, utility, Path(temporary))
