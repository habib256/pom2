#!/usr/bin/env python3
"""libretro/batocera/boot-custom.sh, run against an excerpt of Batocera 44's files.

Batocera starts RetroArch with --set-shader, from the shader set its settings
name: without a POM2 set, the core's CRT shaders are never loaded.
[D] batocera_launch_libretro/emulator.py and batocera_launch/config/config.py
@ Batocera 44 (2026/11/16) — how the set and its preset are looked up.
"""
from pathlib import Path
import re
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
SCRIPT = ROOT / "libretro/batocera/boot-custom.sh"
PRESETS = ROOT / "libretro/shaders/shaders_slang/pom2"

SYSTEMS = """<systemList>
  <system>
    <name>apple2</name>
    <emulators>
      <emulator name="libretro">
        <cores>
          <core>mame</core>
        </cores>
      </emulator>
    </emulators>
  </system>
  <system>
    <name>apple2gs</name>
    <emulators>
      <emulator name="libretro">
        <cores>
          <core>mame</core>
        </cores>
      </emulator>
    </emulators>
  </system>
</systemList>
"""
FEATURES = '<features>\n  <emulator name="libretro" features="x">\n    <cores>\n    </cores>\n  </emulator>\n</features>\n'
GENERAL = "default:\n  emulator:\n  core:\n  options:\n    shaderset:          sharp-bilinear-simple\n"
AROUND = "apple2gs:\n  emulator: gsplus\n  core:     gsplus\n  options:\n    keep: 1\n"
PLAIN = "apple2:\n  emulator: gsplus\n  core:     gsplus\n"


def install(apple2):
    """Run the script twice, as a second boot over the same root; return what it wrote."""
    with tempfile.TemporaryDirectory() as name:
        root = Path(name)
        for folder in ("usr/lib/libretro", "usr/share/libretro/info", "usr/share/emulationstation",
                       "usr/share/batocera/shaders/configs", "usr/share/batocera/launch/defaults"):
            (root / folder).mkdir(parents=True)
        systems = root / "usr/share/emulationstation/es_systems.cfg"
        features = root / "usr/share/emulationstation/es_features.cfg"
        config = root / "usr/share/batocera/launch/defaults/config.yml"
        systems.write_text(SYSTEMS)
        features.write_text(FEATURES)
        config.write_text(GENERAL + apple2 + AROUND)
        for _ in range(2):
            subprocess.run(["bash", str(SCRIPT), "start"], check=True, env={"POM2_ROOT": name, "PATH": "/usr/bin:/bin"})
        sets = {p.parent.name: p.read_text()
                for p in (root / "usr/share/batocera/shaders/configs").glob("*/rendering-defaults.yml")}
        return systems.read_text(), features.read_text(), config.read_text(), sets


def main():
    systems, features, config, sets = install(PLAIN)
    assert systems.count("<core>pom2</core>") == 1, systems
    assert systems.index("<core>pom2</core>") < systems.index("<name>apple2gs</name>"), systems
    assert features.count('<core name="pom2"') == 1, features

    # The Apple II default changes; the general one and the next system's do not.
    assert config == GENERAL + PLAIN + "  options:\n    shaderset: pom2-crt\n" + AROUND, config
    _, _, config, _ = install(PLAIN + "  options:\n    other: 2\n")
    assert config == GENERAL + PLAIN + "  options:\n    shaderset: pom2-crt\n    other: 2\n" + AROUND, config

    # One set per shipped preset, each naming a file that exists.
    named = {}
    for name, text in sets.items():
        match = re.fullmatch(r"default:\n  shader:\napple2:\n  shader: pom2/(\S+)\n", text)
        assert match, (name, text)
        named[name] = match.group(1)
    assert sorted(named.values()) == sorted(p.stem for p in PRESETS.glob("*.slangp")), named
    assert named["pom2-crt"] == "pom2-composite", named
    print("PASS: core listed, four shader sets, pom2-crt the Apple II default, a second run changes nothing")


if __name__ == "__main__":
    sys.exit(main())
