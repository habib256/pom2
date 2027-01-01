# Mockingboard Sound II (speech variant, `mockingboard_c`)

How does the Mockingboard's speech variant decode its SSI 263 and raise its interrupt?

Files: `src/Mockingboard.h/.cpp` (`MockingboardCard`, `Variant::SoundII`). The chip: [audio-ssi263.md](audio-ssi263.md). The rest of the card: [audio-mockingboard.md](audio-mockingboard.md).

`MockingboardCard` takes a `Variant` constructor parameter (default `AC`); `SoundII`
instantiates an `Ssi263`. Catalog key `mockingboard_c`; `mockingboard` keeps the vanilla
A/C decode (no SSI263, `ssi_` stays null).

## Decode

The speech chip select is **one address bit, A6**: AppleWin `Mockingboard.cpp`:
`bool CS_SSI263_A = (nAddr & 0x40); // SSI263 at $Cn4x-Cn7x, $CnCx-CnFx`, register =
`nAddr & 0x7`.

- A write ALSO lands in the VIA that address selects, on hardware and in both references
  (AppleWin: "NB. Mockingboard mode: writes to $Cn4x/SSI263 also get written to 1st 6522";
  MAME: "Cn40 will write to both the VIA and the first SSI-263 … Reads only select the
  VIA").
- So the card surfaces the A/C VIAs at $Cs00-$Cs0F + $Cs80-$Cs8F, speech on every A6-set
  address, and reads go to the VIA alone.
- The `$CsCx` window is part of that decode, and the natural one for this chip, since it
  acks into the VIA at $Cs80.

## Interrupt

The SSI263's A/R pin wires straight into the **SECOND** 6522's CA1 (it falls on a request;
D7 reads its inverse). On each phoneme-end edge `advanceCycles` calls
`via_[1]->setCa1NegativeEdge()`, which latches `IFR.CA1` if `PCR.0 == 0` (the default
config used by Sound II drivers, as in AppleWin). Once the program enables `IER.CA1`, the
slot IRQ asserts and its handler sends the next phoneme.

AppleWin states the wiring twice: "SSI263's IRQ (A/!R) is routed via the 2nd 6522's CA1
input (at $Cn80)", "2nd 6522 is used for 1st speech chip". MAME is no oracle here: its
Mockingboard carries a Votrax SC-01, wired to VIA1's **CB1**, a pin POM2's VIA does not
model; the Sound/Speech I raises and clears IFR.CB1 in the card.

Ctrl-Reset keeps the speech going: [Warm reset](audio-ssi263.md#warm-reset).

## Inspector

Selecting a Sound II slot in the Mockingboard inspector exposes a Speech tab with the
SSI263 request and VIA2 CA1 flags. The coordinator resolves the selected slot and captures
both AY banks and all VIA registers under the same controller lock. A removed card falls
back to the highest remaining Mockingboard slot. The 4c displays one mirrored VIA and keeps
separate bus write counts for its two address ranges.

Pinned by `mockingboard_smoke::testSoundIIVariantSSI263`: no SSI263 on the AC variant, the
A6 decode (including the $CsCx window and the VIA shadow it carries), A/!R → VIA2's IFR.CA1
(and NOT VIA1's), IER.CA1 → slot IRQ.
