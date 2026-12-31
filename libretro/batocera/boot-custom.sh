#!/bin/bash
# POM2 for Batocera: copy to the BATOCERA partition as /boot/boot-custom.sh.
# Run by /etc/init.d/S00bootcustom at every boot, before EmulationStation.
# Adds the POM2 libretro core (Apple II) and its CRT shaders to Batocera. The
# root filesystem is rebuilt in RAM at each boot, so this never changes the
# Batocera image. Written for and checked on Batocera 44.
# The core, its .info and the ROMs live in /userdata/bios/pom2, the shaders in
# /userdata/shaders/pom2.
# To uninstall: delete this file, then those two folders.

pom2_install() {
    local root="${POM2_ROOT:-}"   # empty on Batocera; set only to test
    local core=/userdata/bios/pom2/core
    local es="$root/usr/share/emulationstation"
    local sets="$root/usr/share/batocera/shaders/configs"
    local defaults="$root/usr/share/batocera/launch/defaults/config.yml"
    local entry

    # /userdata is mounted later in the boot: symlinks, resolved at launch.
    ln -sfn "$core/pom2_libretro.so"   "$root/usr/lib/libretro/pom2_libretro.so"
    ln -sfn "$core/pom2_libretro.info" "$root/usr/share/libretro/info/pom2_libretro.info"

    # Apple II system: "pom2" beside "mame" under the libretro emulator.
    if ! grep -q '<core>pom2</core>' "$es/es_systems.cfg"; then
        sed -i '/<name>apple2<\/name>/,/<\/system>/{
            /<emulator name="libretro">/,/<\/emulator>/s|<cores>|<cores><core>pom2</core>|
        }' "$es/es_systems.cfg"
    fi

    # Its entries in the game options menu.
    if ! grep -q '<core name="pom2"' "$es/es_features.cfg"; then
        sed -i '/<emulator name="libretro"/,/<cores>/s|<cores>|<cores><core name="pom2" features="netplay, padtokeyboard"><sharedFeature value="rewind" /><sharedFeature value="autosave" /></core>|' "$es/es_features.cfg"
    fi

    # The CRT shaders. Batocera starts RetroArch with --set-shader, which wins
    # over the core preset RetroArch would load by itself, so POM2's presets
    # have to be Batocera shader sets (menu: SHADER SET). A set names its
    # preset without the extension, looked up in /userdata/shaders first.
    for entry in pom2-crt:pom2-composite pom2-crt-monochrome:pom2-monochrome \
                 pom2-crt-monochrome-white:pom2-monochrome-white pom2-crt-peritel:pom2-rgb-peritel; do
        mkdir -p "$sets/${entry%%:*}"
        printf 'default:\n  shader:\napple2:\n  shader: pom2/%s\n' "${entry#*:}" \
            > "$sets/${entry%%:*}/rendering-defaults.yml"
    done

    # The colour set is the Apple II default, in place of the general
    # "sharp-bilinear-simple". Any SHADER SET chosen in EmulationStation, for
    # everything, the system or one game, still comes first.
    if [ -f "$defaults" ] && ! grep -q 'shaderset: *pom2-crt' "$defaults"; then
        if sed -n '/^apple2:/,/^[^ ]/p' "$defaults" | grep -q '^  options:'; then
            sed -i '/^apple2:/,/^[^ ]/s|^  options:.*|&\n    shaderset: pom2-crt|' "$defaults"
        else
            sed -i '/^apple2:/,/^[^ ]/s|^  core:.*|&\n  options:\n    shaderset: pom2-crt|' "$defaults"
        fi
    fi
}

case "$1" in
    start) pom2_install ;;
esac
