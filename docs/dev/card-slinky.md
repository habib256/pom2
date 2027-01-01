# Memory Expansion Card, "Slinky" (`SlinkyCard`)

How Apple's 1 MB slot RAM card (670-0024) addresses its memory, what its ROM needs, and what survives a reset.

Files: `src/SlinkyCard.h/.cpp`. Port of MAME `src/devices/bus/a2bus/a2memexp.cpp` (`a2bus_memexpapple_device`).

## Registers

1 MB behind **one** 20-bit address register ([D] MAME :166-232 @ mame0289):

| Address | Behaviour |
|---|---|
| `$C0n0-$C0n2` | write the register's three bytes; `$C0n2` reads with its high nibble forced to `$F` |
| `$C0n3` | reads/writes RAM, then auto-increments |
| `$C0n4-$C0nF` | plain latches ([F] on Apple's card) |

- **There is no second, write-side latch**: a one-byte address write keeps the other two bytes of
  the live register. [B] IIc Memory Expansion Card Reference Manual ch. 2: "a 20-bit address
  register ... automatically increments", one register.
- **Not modelled**: on AE's card a write that drops bit 7 of a byte carries into the next one
  (RamFactor manual v1.5 p. 45 says to load all three bytes "Unless, of course, you are sure of the
  previous contents"). [F] on Apple's.
- `$C0n2` must publish `$F0` after a reset too: the ROM's self-test at `$2050` does
  `ORA #$F0 / CMP $C0n2`.
- Mask `$FFFFF` (:130 @ mame0289): MAME models only the 1 MB board, so there is no size setting.
  What the firmware expects of a partly populated card is in `SlinkyCard.h`.

Audit: [parite-a2memexp-2026-11-01](../archive/parite-a2memexp-2026-11-01.md).

## Firmware: the real ROM, no fallback

Apple 341-0344A (`roms/slinky_341-0344a.bin`, 4 KB, CRC32 `1e994e17`, MAME's ROM_LOAD). The `$Cn00`
page is `rom[n·$100 + low]` (seven per-slot copies, :238-247 @ mame0289); the card takes `$C800` and
serves `rom[$800 + off]` (:253-260 @ mame0289). It is a SmartPort/ProDOS block driver (`$Cn07` =
`$00`, `$CnFF` = entry) that formats and serves the RAM itself, so ProDOS mounts a RAM disk with no
driver install (AppleWorks' RAM-disk support rides on the same thing). ROM-gated in
`SlotCardFactory`; there is no synthetic ROM because it would have to invent the volume layout.

**RamFactor.** MAME's `a2bus_ramfactor_device` is the same register model (8 MB mask, 8 KB ROM
banked by `$C0nF` bit 0; MAME forces no nibble, but [B] manual v1.5 p. 45: up to 1 MB `$C0n2` reads
`$F0-$FF`), so Slinky software runs on both. Not modelled: no RamFactor ROM is shipped.

## State

| Event | Effect |
|---|---|
| Reset | clears the registers, not the RAM (:155-159 @ mame0289), and disables them until the next access to `$Cn00-$CnFF` (Tech Note Memory Expansion Card #1) |
| Power cycle (`onPowerCycle`) | refills the megabyte with `$FF`: [B] IIc manual ch. 1, "a loss of power will cause the contents of the card to be erased" |
| Snapshot / rewind | carried **sparsely**, only the 256-byte pages that differ from the `$FF` fill, so an idle card costs ~30 bytes a frame |

Volatile like the board (no battery): never written to a file, so not an irreversible write for
the rewind rule.

Pinned by `slinky_card` (registers; then the real ROM's STATUS / WRITE / READ through `$CnFF` on a
6502, with the block found in the card's RAM; skips without the ROM) and `card_snapshot_contract`.
