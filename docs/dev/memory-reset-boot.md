# Reset and boot-slot internals

What each reset clears in `Memory` and the CPU, and which API boots a given
image.

Files: `src/Memory.{h,cpp}`, `src/M6502.cpp`, `src/EmulationController_Reset.cpp`, `src/ProfileSwitch.cpp`, `src/MediaBoot.{h,cpp}`, `src/SlotProvisioningCoordinator.{h,cpp}`

The reset verbs, triggers and keys:
[machine reference](../machine-reference.md#reset-architecture).

## What a reset clears

**`resetSoftSwitches(warm = false)`**, the //e-class list: display state, LC
flags, `iieMemMode`, `intC8Rom`, IOUDIS=true
([why](memory-soft-switches.md#ioudis)), AN0-AN2, the VBL IRQ. Forces
`MF_INTCXROM` on //c-class (`iicProfile_`).

| | `warm` | cold |
|---|---|---|
| TEXT, MIXED | survive | power-on state (TEXT on, MIXED off) |
| DHGR/AN3 | cleared ([why](#a-e-reset-clears-the-dhgr-an3-latch)) | cleared |
| //c ROMBANK | kept | bank 0 |
| RamWorks bank | kept | bank 0 |
| Keyboard | only an in-flight paste is cancelled | `keyboard_.powerOn()` |

Cold callers: `coldBoot()`, `bootFromSlot()`, `pom2::switchProfile`
(`ProfileSwitch.cpp`).

**`resetSoftSwitchesWarm()`**: Ctrl-Reset / F11 / F12; `hardReset()` uses it
too, then the CPU side zeroes A/X/Y and sets SP = $FF, P = $24 | I.

- `iieMode`: runs `resetSoftSwitches(true)` (MAME `apple2e.cpp:1404-1474` @
  mame0289).
- II/II+: only cancels an in-flight paste. **LC, display switches, keyboard
  strobe and key byte all survive** ([B] Sather, *Understanding the Apple II*
  p. 7-14, Fig. 7.7, the strobe; p. 7-6, Fig. 7.2, the soft switches; p. 5-30,
  the RAM card — page images; [D] MAME `apple2.cpp:693-703` `keyb_reset_w` @
  mame0289, which resets the bus and the CPU line only — its `machine_reset` at
  `:325-331` clears the strobe, the power-on case).

### A //e RESET clears the DHGR (AN3) latch

Ctrl-Reset out of a double-hi-res program drops to plain HGR. Sather,
*Understanding the Apple IIe* **p. 7-3**, note 1 to Figure 7.1 (read off a render
of the page: this book's OCR is noisy): *"All soft switches except KEYSTROBE,
TEXT, and MIXED are reset when the RESET' line drops low. All soft switches
appear to be cleared at power up."* AN3, one of the IOU's four annunciator
switches and what drives DHGR on a //e, is not among the three names. Also
p. 8-20, Table 8.6, and p. 8-22 (page images). MAME agrees: it clears
`m_an3` (`apple2e.cpp:1433-1446 @ mame0289`).

Sather's own hedge: Figure 7.1 is *"only a functional representation resulting
primarily from my investigations"*, not a die shot.

### Language card

`lcWriteEnable=true`, `lcReadRam=false`, `lcBank2Active=true`,
`lcPrewrite=false` ([B] Sather, *Understanding the Apple IIe* p. 5-23 item 4 and
p. 5-24, page images, quoted in `tests/language_card_smoke_test.cpp`; MAME
`apple2e.cpp:1239-1242 + :1450-1453 @ mame0289`). On every //e-class reset; on a
][/][+ at power-up only: the 16K card "does not respond to system resets"
(Sather p. 5-24). MAME's `ramcard16k.cpp:57-63 @ mame0289` powers the ][+
card up in bank 1: not followed.

### Known gap: a //e resets its MMU without a RESET pin

[B] Sather, *Understanding the Apple IIe* p. 5-29 (page image): the MMU "detects
system resets from three Page 1 accesses followed by $FFFC", and "will wrongly
detect a system reset" on a `JMP ($FFFC)` run from page 1, or an RTS/RTI to
`$FFFC`. POM2 resets the MMU on the reset line only; no program is known to do
this.

### CPU side

- `M6502::hardReset()` does not wipe the stack `$0100-$01FF` (MAME `reset_w`
  does not touch RAM).
- `M6502::softReset()` decrements SP by 3 (faked-BRK reset) and writes nothing.
  [A] A 6502 and a 65C02 read the stack there; a 65SC02 and a BBC 65C12 write PC
  and P, as [B] GTE's 1987 data book p. 1-11 says of its parts. [F] The //e's
  NCR part.

## Boot priority

Executed by the system ROM, not derived from the drive rack. These expectations
describe the supplied ROMs, not every replacement ROM; PAL uses the same
priorities as its NTSC counterpart.

| Machine | Scan |
|---|---|
| Original II | No autostart |
| II+, unenhanced IIe | Slots 7 down to 1, four-byte signature (including `$Cn07=$3C`, which the HDV card and the CFFA carry) |
| Enhanced IIe | Three-byte dispatch signature, so SmartPort cards too |
| //c (the supplied SmartPort-capable ROM) | S6D1, then S5; not S6D2 |
| //c+ | Sony mechanisms in physical order, external SmartPort, then the first 5.25-inch drive |

A synthetic HDV/SmartPort card with nothing to boot hands the scan on to the
next slot down: docs/dev/storage-hdv-card.md § HDV / SmartPort synthetic firmware: boot failure.

Pinned by `boot_configuration`: all nine profiles with real ROMs and distinct
boot sector markers. It also resolves one saved storage plan through
`SlotConfigurationCoordinator`, the production factory and settings restore on
all nine; the same disks boot differently according to the ROM.

## Booting a particular image

Use `pom2::bootMountedMedia(controller, slot, bay, error)` for commands that
promise to boot one image.

- The slot must come from the mount result (including Liron), the bay from the
  actual mounted location. Sony locations use slot -1 and their physical bay.
- Slot boot entries select drive/unit 1; requests for another bay are refused.
- The //c+ native SmartPort entry requires reset-time RAM setup, so slot 5 uses a
  normal reset scan; the helper refuses while Sony media would take priority.
- Refusals for bay or priority preserve RAM, PC and run mode.
- `bootFromSlot` is the lower-level slot-selection API: a failed signature check
  falls back to normal autostart and returns false.
- Neither API guarantees the image contains a valid boot loader.

Reset visibility: on every IIe profile, S3's motherboard ROM masks the card's
entry after reset. `SlotProvisioningCoordinator` rejects that target, as does
`bootMountedMedia` before changing RAM or PC. Slot Configuration's Boot buttons
use the latter and report failures. On slotless profiles, provisioning selects
the built-in S5 connector rather than an arbitrary host SmartPort card.

The general HD mount route keeps the same CFFA → HDV → SmartPort → Liron
preference as provisioning; a Liron-only configuration mounts and boots an HD
through its real firmware without adding another controller.
