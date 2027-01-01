# Saturn 128K

How the Saturn's switches differ from Apple's Language Card, and how the two share the INH line.

Files: `src/SaturnCard.h`, `src/SaturnCard.cpp`, `src/MemoryLanguageCard.cpp`

Catalog `saturn`, any slot. Decode per [D] MAME `ramcard128k.cpp`: $C0n0-3 / $C0n8-B language-card
switches, $C0n4-7 / $C0nC-F block 0-7.

- **Write enable takes two accesses, and a write counts as an access**, unlike Apple's card (Saturn
  Operations Manual pp. 70-72). Not followed: MAME master (ed5d66c1) enables on the first odd access, and
  mame0289 wanted the same offset twice. With Apple's reads-only rule `RAMTEST128K` answers `?NOT RAM` at
  once.
- **INH line** (`Memory::LcInhibitor`, MAME `a2bus_inh_w`): the card takes $D000-$FFFF reads while it reads
  RAM, and the writes while its write side is on. A write it does not take goes on to the machine's language
  card ([B] Apple's Language Card schematic 050-0019-01 and Sather UTAII p. 5-31: INH' on a write only when
  write-enabled; [D] GW4208 / GW4208B; [A] the original Saturn, traced on board photos, but for two joins
  hidden under chips [F], `MemoryLanguageCard.cpp`).
- On a ][ or ][+ the slot 0 Language Card has no INH input: both write-enabled cards take a store ([B] Sather
  UTAII p. 5-42, UTAIIe p. 5-24). MAME's drivers and AppleWin give the card both directions, by their own
  admitted simplification; not followed.
- **RESET does not reach the card**, only a power cycle does ([A] board photos: its line stops at an open
  jumper, `SaturnCard.h`).
- Hot path: the read side folds into `romFastRead_`; writes above $D000 were already slow.

Test: `saturn_card`, on the real bus with a negative control on the fold, and Saturn's own `RAMTEST128K` (the
1982 software disk, `disks_5.4/dsk/saturn128k_software.dsk`, from the Apple II Documentation Project): every
mode check, the static and the dynamic test of all sixteen 4K banks pass.
