# SPDX-License-Identifier: GPL-3.0-or-later
"""Package the two calibration disks with their matching volunteer guides."""
from pathlib import Path
import sys
import zipfile


def package(out, model, disk, guides):
    source = Path(__file__).resolve().parent / "guide"
    members = {disk: (out / disk).read_bytes()}
    if len(members[disk]) != 143360:
        raise ValueError(f"Unexpected disk size for {disk}")
    for name in guides:
        members[name] = (source / name).read_bytes()
        (out / name).write_bytes(members[name])
    target = out / f"POM2-calibration-{model}.zip"
    tmp = target.with_suffix(".zip.tmp")
    with zipfile.ZipFile(tmp, "w") as archive:
        for name, data in members.items():
            entry = zipfile.ZipInfo(name)
            entry.create_system = 3
            entry.external_attr = 0o100644 << 16
            archive.writestr(entry, data, compress_type=zipfile.ZIP_DEFLATED)
    with zipfile.ZipFile(tmp) as archive:
        if archive.namelist() != list(members) or any(
                archive.read(k) != v for k, v in members.items()):
            raise ValueError(f"Invalid archive {target}")
    tmp.replace(target)


if __name__ == "__main__":
    output = Path(sys.argv[1])
    package(output, "IIe", "calib.dsk", ["LISEZMOI.txt", "GUIDE.png"])
    package(output, "IIc", "calib_iic.dsk", ["LISEZMOI_IIC.txt"])
