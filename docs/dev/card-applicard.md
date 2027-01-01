# PCPI Applicard (Z80, CP/M)

Where POM2's Applicard follows PCPI's schematic rather than MAME.

Files: `src/ApplicardCard.h`, `src/ApplicardCard.cpp` · Z80 core: [cpu-z80.md](cpu-z80.md)

Catalog `applicard`: the [SoftCard II](card-softcard2.md)'s design with a 2 KB
boot ROM. ROM-gated on `roms/applicard_v9.bin` (RetroBIOS `a2aplcrd.zip`). [D]
MAME `a2applicard.cpp`, with the decode of [B] PCPI's own schematic (DWG 7039012
rev A, 2-28-83, page image); MAME differs on all of these:

- each Z80 port repeats over its 32-port range;
- `$C0n8-$C0nF` are the same as `$C0n0-$C0n7`;
- `$C0n1` is write only;
- bit 7 alone is driven on the two status ports;
- a read of `$Cnxx` returns the last byte from the Z80.

**Reset.** The Apple's RESET is not wired to the card: only `$C0n5` and a power
cycle reset the Z80, and PCPI's 6502 boot code strobes `$C0n5` itself.

**Wait states.** While the boot ROM is on, every Z80 memory cycle takes four (the
schematic's U22/U26; the link E8-E9 is inferred fitted, `ApplicardCard.h`).

Test: `applicard_card`, PCPI's CP/M 2.2 boots from it.
