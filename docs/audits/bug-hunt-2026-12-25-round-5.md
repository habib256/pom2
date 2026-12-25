# Bug hunt of 2026-12-25, round 5: the documents against the machines

Ten read-only passes on commit `7e5f65fc`, then the corrections. The rules are
those of [conventions.md](../conventions.md) § Evidence.

| Pass | Slice | Result |
|---|---|---|
| 1 | ROM claims, motherboard and storage | Every address read on the bytes. No behaviour contradicted; eight citations corrected; Apple's own listing (IIc Technical Reference Manual, 1987) added beside six |
| 2 | ROM claims, cards | About 150 of 191 checked. One false: the VidHD's reset clears `$C021`'s flag. Eight addresses or counts |
| 3 | `DEV.md`, CPU, memory, display | The E-Z Color's NTSC frame (below); stale texts; ALTCHR's pages in Sather |
| 4 | `DEV.md`, audio, accelerators, slots | No defect in the code; eight texts |
| 5 | `DEV.md`, storage | Every saving promise that was run holds; one stale message; twelve texts |
| 6 | `DEV.md`, peripherals | No defect in the code; eight texts, the Grappler+ S1:1 switch among them |
| 7 | User documents, SDK, `--help`, release notes | Two promises of the 1.3.4 notes too wide (Echo+, third button); the order of the Drives window |
| 8 | Hardware claims with no grade | 2151 found by a word search, 1323 ungraded at most, about 45 checked; three raised to [A] on a bus capture of a Rockwell 65C02 |
| 9 | Weak notes: archives, ADTPro, disk formats | Five defects in the ShrinkIt reader, one in the Business BASIC preview |
| 10 | Refutation | Ten defects in "Restart when a disk is rebuilt", corrected before its release; none in round 4; 1 wrong citation in 40 |

## Corrected after the round

**E-Z Color on an NTSC machine.** [B] Sather, *Understanding the Apple IIe*,
Table 3.1 p. 3-5: a VDP frame is exactly 17030 CPU cycles. POM2's was 17067,
because its NTSC clock leaves out the long cycle (`CpuClock.h`). The card now
converts (`EzColorCard::setStandardClock`; test `ezcolor_card`).

## Left as it is

- **VidHD, `$C021` after Ctrl-Reset.** Its firmware clears the flag, POM2 keeps
  it. It belongs with the colours: a Ctrl-Reset on a real card settles both.
- **//c Plus, a read of `$CCC0`.** The ROM uses it to deselect the internal
  drive; POM2 gives it no effect. No visible consequence was found.
- **NuFX Addendum (2025).** Its author calls it unofficial and wrote NufxLib:
  cited as [D], not [B].
- **Restart on a rebuilt disk.** Two builds inside one tick of a coarse file
  clock (2 s on FAT) look the same. Neither Windows nor Linux was run by hand.

## Not read

About 1280 ungraded claims (286 of them name a source and lack only the letter);
the SoftCard II, the PAL encoder and most of the VidHD; part of ADTPro's engine;
the Phasor's wiring; FujiNet's peer citations; the ImageWriter manual's pages.
