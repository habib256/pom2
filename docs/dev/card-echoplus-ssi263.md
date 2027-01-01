# SSI263 speech card (`EchoPlusCard`, catalog `echoplus`)

What is the generic one-chip SSI 263 card, and why is it called Echo+?

Files: `src/EchoPlusCard.h/.cpp`, `src/MainWindow_EchoPlus.cpp`. The chip: [audio-ssi263.md](audio-ssi263.md); its sound: [audio-ssi263-voices.md](audio-ssi263-voices.md). The real Echo+: [card-echoplus-tms5220.md](card-echoplus-tms5220.md).

One SSI263 at $Cs00-$Cs04, A/!R wired directly to the slot IRQ line. No 6522. The rest of
the slot ROM page is the floating bus (`openBus()`; $FF only on a standalone bus).

**Naming trap.** No real product is known with this register map ([F]). The Street
Electronics ECHO+ carries 2× AY-3-8913 + TMS5220 ([A] markadev's AppleII-RevEng schematic),
and the Cricket was a serial box ([C] Street's `FIND.ECHO` looks for it behind a 6551 in
slot 2). The catalog key stays `"echoplus"` for saved-settings compatibility; the card's
catalog label is "SSI263 speech card", but the panel (`PanelCatalog.h`,
`MainWindow_Panels.cpp`) and the Audio Mixer still say "Echo+".

- `advanceCycles` ticks the chip and asserts the slot IRQ on the A/!R edge; writes to
  $00/$01/$02, or a $03 write that raises CTL, release it.
- Any slot; pairs with a Mockingboard A/C in another slot (slot 2 on the fresh-install map):
  one for music, one for speech.
- **Audio**: live, in the voice `ssi263_voice` selects. With the recorded one,
  `Ssi263::fillAudio` resamples the chip's 22050 Hz to the host rate and scales by AMP
  (R3[3:0]). Power-down (CTL=1) and the `FILTER_FREQ_SILENCE` sentinel ($FF in R4) squelch
  the output. The audio thread reads the register banks and playback cursor under the host
  card's mutex. Pinned by `ssi263_smoke` test 6 (RMS > 0.005 on a real phoneme; 0.0 in both
  squelch paths).
- **UI**: Devices ▸ Sound ▸ Echo+: mode, IRQ enable, A/!R, power-down state, current
  phoneme, duration countdown (cycles + ms), the 5 register banks.

Pinned by `echoplus_card_smoke`.
