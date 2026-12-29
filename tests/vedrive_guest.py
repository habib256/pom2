"""Install ADTPro's VEDRIVE, save a BASIC program to a host volume over UDP."""
import errno
import os
from pathlib import Path
import shutil
import socket
import subprocess
import sys
import tempfile

from card_scenarios import Guest, ROOT


def devices(guest):
    last = guest.ram(0xbf31, 1)[0]
    if last > 14:
        raise RuntimeError(f"invalid ProDOS device table index {last}")
    return sorted(unit & 0xf0 for unit in guest.ram(0xbf32, last + 1))


def main():
    machine, prodos, adt = sys.argv[1:]
    # VEDRIVE knows one port only.
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as probe:
        try:
            probe.bind(("127.0.0.1", 6502))
        except OSError as error:
            if error.errno != errno.EADDRINUSE:
                raise
            print("SKIP: another process holds UDP 127.0.0.1:6502")
            return 77
    with tempfile.TemporaryDirectory() as work:
        here = Path(work)
        boot = here / "boot.dsk"
        volume = here / "volume.po"
        shutil.copyfile(ROOT / "packaging/disks/VDRIVE-2.1.0.DSK", boot)
        shutil.copyfile(ROOT / "packaging/disks/ProDOS_2_4_3.po", volume)
        subprocess.run([prodos, volume, "rm", "COPYIIPLUS.8.4"], check=True)
        subprocess.run([prodos, boot, "rm", "STARTUP"], check=True)
        config = here / "config"
        config.write_bytes(b"0127.0.0.1\x00")
        subprocess.run([prodos, "--raw", "-t", "TXT", boot, "put", config, "VEDRIVE.CONFIG"], check=True)
        server = subprocess.Popen([adt, "serve", "--udp=127.0.0.1:6502", "--dir", here, volume],
                                  stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True,
                                  env=dict(os.environ, POM2_MEDIA_WRITE_DEFAULT="writable"))
        try:
            for line in server.stdout:
                if "serving on UDP 127.0.0.1:6502" in line:
                    break
            else:
                raise RuntimeError("could not start the private UDP server")
            with Guest(machine, "network", boot) as guest:
                guest.run(12000000)
                old_devices = devices(guest)
                old_vector = guest.ram(0xbf12, 2)
                guest.paced = True
                guest.type("BRUN VEDRIVE\r")
                guest.wait_for("Replace Disk II driver")
                guest.wait_prompt()
                new_devices = devices(guest)
                expected = list(old_devices)
                for unit in (0x60, 0xe0):
                    expected.remove(unit)
                expected.extend([0x10, 0x90])
                vector = guest.ram(0xbf12, 2)
                if new_devices != sorted(expected) or vector == old_vector or vector != guest.ram(0xbf22, 2):
                    raise RuntimeError(f"device list {new_devices}, driver {vector.hex()}")
                guest.type('10 PRINT "UTHERNET";7391\rSAVE /PRODOS.2.4.3/NETPROOF\r')
                guest.wait_prompt()
                guest.type("NEW\rHOME\rLOAD /PRODOS.2.4.3/NETPROOF\r")
                guest.wait_prompt()
                guest.type("RUN\r")
                guest.wait_for("UTHERNET7391")
        finally:
            server.terminate()
            output = server.communicate(timeout=10)[0]
            print(output[-1500:])
        listing = subprocess.check_output([prodos, volume, "list", "NETPROOF"], text=True)
        if listing.strip() != '10 PRINT "UTHERNET";7391':
            raise RuntimeError(listing)
    return 0


if __name__ == "__main__":
    sys.exit(main())
