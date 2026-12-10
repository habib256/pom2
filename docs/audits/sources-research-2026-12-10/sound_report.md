# Sound domain — evidence research report (2026-12-10)

Scope: the F/E/D claims listed in `research/sound.txt` (Mockingboard/AY, 6522, SSI263,
TMS5220, SN76489/A.L.F., Passport MIDI, S.A.M., Porte Parole, AY Keyboard PT3).
All downloads are under `research/downloads/sound/<one dir per source>/`. Nothing
downloaded was executed; the Verilog die model was READ, not simulated.

Verified = I read the passage or the netlist myself. Inferred = my reading of a
netlist or a drawing, stated as such. "OCR" = read through tesseract or the PDF's
OCR text layer, where a misread is possible.

---------------------------------------------------------------------------------

## 0. The key new source: the AY-3-8910 die, reverse-engineered

deathsoft & lvd, *AY-3-8910 restoration and preservation project*,
github.com/lvd2/ay-3-8910_reverse_engineered @ cf8d14db0aec5ae86ed4f4e6e67bf14c40a42d77
(GPL-3.0, 2019). It has a transistor-level schematic (`sch/ay-3-8910.pdf`) redrawn
from a die photo (drsvanhay.de, "Blick auf den Chip: General Instruments AY-3-8910"),
and a gate-level Verilog model of that schematic (`rtl/ay_model.v`, 1 2xx lines).
The model's header says: "This verilog model of the AY chip was made from the
transistor-level schematics recreated by deathsoft. He used high-resolution photos of
the AY's decapped die." The grade is **[B]**, on the same terms POM2 already gives the
ttlworks/Frank Wolf MOS 6522 die trace (`Via6522.h`): a published reading of the
silicon, not a measurement. Caveats:
- It is an **AY-3-8910** die (revision/date code not stated). Every POM2 slot card
  carries **8913s**, and tomcw's and French Touch's grade-A measurements show that the
  8913 counts differently (see § 3). So this die settles the 8910 path. It does not
  settle the 8913.
- I read the netlist. I did not simulate it. The settling step is to simulate
  `rtl/ay_model.v` with iverilog or Verilator, e.g. driving R11/R12 = 0, then 1, then
  writing R13 mid-period. That is the owner's call: it runs third-party code.

---------------------------------------------------------------------------------

## 1. CONTRADICTIONS (detail)

### C1. AY-3-8910 envelope period EP = 0 — `src/AyPsgSynth.h:341` (POM2 = MAME [D])
- **What the code does.** The threshold is `EP * 2` base ticks with no clamp, so EP = 0
  steps the envelope on every clock/8 tick. That is twice the EP = 1 rate. The comment
  calls this deliberate ("`set_period` has no clamp").
- **What the die says.** `rtl/ay_model.v:687-697`: the envelope period counter is the
  same `ay_model_counter` as the tone counters. Its comparator is a magnitude
  comparator: `:1220` reads "carry_out=1 when counter>=period", the carry chain is at
  `:1221-1225`. When the counter carries, the conditioning flip-flop
  (`env_cntr_clk_conditioning`, `:664-670`) resets the counter and toggles `env_output`
  (`:674-682`). The state machine is clocked once per full cycle of `f_env`
  (`:702-760`; the module header at `:94-95` says the frequency driving it is
  "Fclk/(16*envelope_period)").
  - With period 0, `counter >= 0` is always true, so the counter carries on every base
    tick, exactly as it does with period 1.
  - So on the die, **EP = 0 behaves like EP = 1**: one step every 2 base ticks, not
    every tick. This is the same rule the die and MAME both apply to tone period 0
    (`max(1, period)`).
- **Second reading, [D].** ayumi (Peter Sovietov), github.com/true-grue/ayumi
  @ 07c08b48, `ayumi.c:187-189`: `ay->envelope_period = (period == 0) | period;`.
  EP = 0 is clamped to 1, which agrees with the die.
- **MAME's reading, [D].** `ay8910.cpp` @ dd06c01b (last change 2025-09-04),
  `:1119-1120`: `period = envelope->period * m_step; if ((++envelope->count) >= period)`.
  No clamp, the same code POM2 cites at mame0288.
- **What the data book says.** GI 1982 Data Catalog p. 5-20/5-21 (OCR text layer)
  describes the 16-bit EP without defining 0.
- **Confidence:** medium-high. The comparator is unambiguous. The exact step phase
  after a reset would need a simulation.

### C2. AY-3-8910: an R13 (shape) write RESETS the envelope period counter — `src/AyPsgSynth.h:269`
- **What the code does.** `envCounter` is "deliberately NOT touched" on an R13 store,
  following MAME's `set_shape`. The comment says that zeroing the counter made the
  first step "up to a period late vs hardware/MAME".
- **What the die says.** `rtl/ay_model.v:659`: `assign env_rst = reg_wr & sel_r15;`
  (registers are named in octal, so R15 octal is R13 decimal, the shape register).
  - `env_rst` SETS `env_cntr_clk_conditioning` (`:667`, `.set(env_rst | (cnt_clk & env_carry_out))`).
  - That flip-flop's output is the counter's asynchronous reset (`:685`
    `assign ep_rst = ~env_phase_dn;`, feeding `.rst(ep_rst)` at `:691`).
  - `env_rst` also resets `env_output` (`:679`) and the four step flip-flops (`:726`
    and after).
  - So on the die, an R13 write is a forced period expiry: the counter, the f_env
    toggle and the step counter all restart together. The first step therefore comes
    at a FIXED delay after the write, not at a delay that depends on where the counter
    happened to be.
  - Any write does this, the same value included. That part CONFIRMS POM2's
    re-arm on a same-value store (`envRetrigger`).
- **No hardware citation.** The comment's "vs hardware" names no hardware evidence. It
  is MAME's behaviour, grade D.
- **Practical weight.** This is French Touch's buzz-bass technique (mid-period R13
  retriggers). The timbre depends on it. The die reading favours the reset POM2
  removed, at least on an 8910. Whether the 8913 does the same is unknown (see § 3).
- **Confidence:** medium. The reset path is plain in the netlist. Whether the first
  step comes after EP or after 2·EP ticks needs the simulation.

### C3. AY /RESET clears ALL sixteen registers — `src/Ay3_8910.h:142` (POM2 clears R0-R13 only, after MAME)
- **[B] GI 1982 Microelectronics Data Catalog**, AY-3-8910/8912/8913, pin description,
  p. 5-19 (OCR text layer): "applying logic "0" (ground) to the Reset pin will reset
  all registers to "0"".
- **[B] die**, `rtl/ay_model.v`:
  - During reset, `reg_wr` is forced active (`:354`, `reg_wr = ~(int_pre_wr & (~rst_1))`).
  - The address decode is forced to select every register at once (`:383-384`,
    `d_latch_1`/`_d_latch_1` are both 0, so every `sel_rN` is true, R16/R17 included,
    `:409-410`, `:491-492`).
  - The internal bus reads 0 (`:420`).
  - So the die writes 0 to R14/R15 (the port registers) as well.
- **Weight.** Academic on the 8913, which has no ports (POM2's comment says as much).
  It matters only for `getAyRegister` peeks and for the //c's Mockingboard 4c, which
  carries an 8912 that does have port A.
- **Confidence:** high (two B sources agree).

### C4. Documentation slip: "pin-22 CLOCK" — `src/AyPsgSynth.h:34`
- **[B] GI 1982 Data Catalog p. 5-19 (OCR):** "CLOCK (Input) pin 22 (AY-3-8910) pin 20
  (AY-3-8913) pin 15 (AY-3-8912)". RESET is pin 23 on the 8910 and pin 21 on the 8913.
- POM2's sentence names the 8910's pin. On the 8913 that every POM2 slot card carries,
  CLOCK is **pin 20**.
- The Tom Arnold clone schematic (§ 4) shows the same: U1 "RESET 21 CLOCK 20".
- **Weight:** text only, no behaviour.

### C5. The A.L.F. Q3 *absolute* frequency — `src/AlfMusicCard.h:36` (refines the [E])
- **[B] Sather, *Understanding the Apple II* (Quality Software 1983)**, archive.org
  item `Understanding_the_Apple_II_1983_Quality_Software`, djvu OCR text:
  - p. 3-5: "For each normal machine cycle, there are one PHASE cycle, two RAS', AX,
    CAS', and Q3 cycles …".
  - p. 3-5: "Every 65th cycle … generation of the 1 MHz and 2 MHz timing signals is
    delayed for one half of a COLOR REFERENCE period."
  - p. 3-9: "RAS', AX, CAS', and Q3 are 2 MHz signals … distributed to pin 37".
  - p. 3-13: "The continuous four clock/three clock shift makes up a seven clock cycle
    for each of the 2 MHz signals."
- **So:**
  - Q3 does stretch in the long cycle, and there are exactly two Q3 cycles per 6502
    cycle, long cycle included. "Q3 = 2 × the bus clock" is therefore exact (grade B)
    when counted in cycles.
  - The real NTSC average is 2 × 14.31818 MHz × 65/912 = **2 040 968 Hz**, not
    2 045 454 Hz. The 2 045 454 figure (14.31818 MHz / 7) is the unstretched rate.
  - The 0.22 % gap comes from POM2's global NTSC timebase (1 022 727 Hz, CLAUDE.md),
    not from the A.L.F. card. Within POM2's universe "2 × bus" is right.
  - ALF's own "63920/D" formula also uses the unstretched rate (63920 × 32 = 2 045 440).
- **Classification:** REFINES. It raises E to B for the relation; the absolute Hz is a
  global POM2 choice to note.

---------------------------------------------------------------------------------

## 2. Table — claims improved

| file:line | now | new | source | quote / paraphrase | verdict | citation to paste |
|---|---|---|---|---|---|---|
| src/AyPsgSynth.h:45 | D | B | lvd2/deathsoft AY-3-8910 die model @ cf8d14db, `rtl/ay_model.v:205-279` (ckdiv2/4/8, `main_clk_phases`), channel counter `:970-1010` | input clock ÷2÷4÷8 gives the f1 phases that clock every counter; each carry toggles a tone flip-flop (`tone_output`), so half-period = TP ticks of clk/8 | CONFIRMS | `// [B] AY-3-8910 die netlist (deathsoft & lvd, github.com/lvd2/ay-3-8910_reverse_engineered @ cf8d14db, rtl/ay_model.v:205-279, 970-1010) — counters run at clk/8 and a carry toggles the output flip-flop: the /16 is 8 x 2.` |
| src/AyPsgSynth.h:125, :289 | D | B (8910 only) | same, `ay_model_counter` `:1163-1226` | "carry_out=1 when counter>=period" (`:1220`): magnitude, not equality; so period 0 acts as period 1 | CONFIRMS (8910 path) | `// [B] AY-3-8910 die netlist (lvd2 @ cf8d14db, rtl/ay_model.v:1220-1225) — the period comparator is counter >= period; period 0 = period 1. Not the 8913 (see Ay8913).` |
| src/AyPsgSynth.h:323 (noise period 0 → 1) | D | B | same, noise counter `:628-637` | same counter and comparator, 5 bits wide | CONFIRMS | `// [B] AY-3-8910 die netlist (lvd2 @ cf8d14db, rtl/ay_model.v:628-637) — noise counter, same >= comparator: NP 0 = NP 1.` |
| src/AyPsgSynth.h:329 | D | B | same, `:639-652` | `shift_in = (noise_reg[16] ^ noise_reg[13]) \| (~\|noise_reg)` — 17 bits, taps 17/14, plus a 1 injected when the register is all zeros; the shift clock is the noise carry ÷2 (`:609-615`) | CONFIRMS (POM2 shifts right; mirror image) | `// [B] AY-3-8910 die netlist (lvd2 @ cf8d14db, rtl/ay_model.v:639-652) — 17-bit LFSR, x^17 + x^14 + 1, shifted on every second noise carry.` |
| src/AyPsgSynth.h:341 (EP = 0) | D | B | same, `:658-697`, `:94-95` | EP counter uses the same >= comparator, so EP 0 = EP 1 | **CONTRADICTS** (C1) | `// [B] AY-3-8910 die netlist (lvd2 @ cf8d14db, rtl/ay_model.v:687-697, 1220) — EP = 0 counts as EP = 1. [D] ayumi @ 07c08b48 ayumi.c:189 clamps the same; [D] MAME @ dd06c01b ay8910.cpp:1119 does not.` |
| src/AyPsgSynth.h:269 (R13 store vs envCounter) | D | B | same, `:659`, `:664-697`, `:726` | `env_rst = reg_wr & sel_r15` sets the counter's reset flip-flop and resets f_env and the step counter | **CONTRADICTS** (C2); CONFIRMS the same-value retrigger | `// [B] AY-3-8910 die netlist (lvd2 @ cf8d14db, rtl/ay_model.v:659, 667, 685, 691) — any R13 write resets the envelope period counter, f_env and the step counter.` |
| src/Ay3_8910.h:220 [F] (PA changes under a held LATCH/WRITE) | F | B for the 8910; 8913 still F | same, `:313-354` bus decode, `ay_model_latch` (address, transparent while `da_latch_wr`), `ay_model_rw_latch` `:1134-1158` (`if (gate && write) q <= d;`) | address latch and register latches are level-sensitive (transparent while the strobe is held) | CONFIRMS POM2's level-sensitive reading (8910) | `// [B] AY-3-8910 die netlist (lvd2 @ cf8d14db, rtl/ay_model.v:363-380, 1134-1158) — the address and register latches are transparent while LATCH/WRITE is held: the register follows DA. [F] the 8913 itself.` |
| src/Ay3_8910.h:120 (high nibble ≠ 0 deselects; the address latch is kept) | D | B | same, `:313-339` (`psg_cs = ~(_a9 \| ~a8 \| \|da[7:4])`; address latch loads only on `da_latch_wr`, which needs `psg_cs`; `make_psg_sel` flip-flop) | a LATCH with DA7-4 ≠ 0 leaves the address latch alone and deselects the chip | CONFIRMS | `// [B] AY-3-8910 die netlist (lvd2 @ cf8d14db, rtl/ay_model.v:313-339) — DA7-4 != 0000 on a LATCH deselects; the address latch only loads when selected.` |
| src/Ay3_8910.h:143 (reset deselects) | D | B | same, `:332` (`.set(int_psgwren_ffset \| rst_1)`) | /RESET sets the deselect flip-flop | CONFIRMS | `// [B] AY-3-8910 die netlist (lvd2 @ cf8d14db, rtl/ay_model.v:332) — /RESET leaves the chip deselected until a LATCH.` |
| src/Ay3_8910.h:142 (reset clears R0-R13) | D | B | GI 1982 Data Catalog p. 5-19 (OCR); die `:354, 383-384, 409-410, 420` | "will reset all registers to "0"" | **CONTRADICTS** (C3), minor | `// [B] GI 1982 Microelectronics Data Catalog p. 5-19 (OCR) — /RESET "will reset all registers to "0""; [B] die netlist (lvd2 @ cf8d14db, rtl/ay_model.v:354, 383, 409) writes 0 to R0-R17 octal, ports included.` |
| src/AyPsgSynth.h:34 (pin 22) | E | B | GI 1982 p. 5-19 (OCR) | "CLOCK … pin 22 (AY-3-8910) pin 20 (AY-3-8913)" | **CONTRADICTS** (text, C4) | `// [B] GI 1982 Microelectronics Data Catalog p. 5-19 (OCR) — CLOCK is pin 20 on the AY-3-8913 (22 on the 8910).` |
| src/aykeys/Pt3Tables.cpp:42 [F] | F | C | S. V. Bulba, `pt3chk.dpr` (2002) in `pt3chk.7z`, bulba.untergrund.net/progr_e.htm ("An analyzer of ZX Spectrum Pro Tracker 3 tables"); file_id.diz: "Based on PT3 versions: 3.31, 3.32se, 3.4r, 3.4f, 3.42m, 3.43mb, 3.5, 3.51, 3.57". Second witness: Vortex Tracker II `trfuncs.pas` @ ivanpirog 5be961f6 (Bulba's, © 2000-2009) | script comparison: **all nine POM2 tables are identical, cell for cell**, to pt3chk's `PT3NoteTable_PT_33_34r`, `_PT_34_35`, `_ST`, `_ASM_34r`, `_ASM_34_35`, `_REAL_34r`, `_REAL_34_35`, `PT3VolumeTable_33_34`, `_35`. The 3.4/3.5 tables and the 3.5 volume table also match VT II exactly | CONFIRMS; REFINES naming (see note) | `// [C] S.V. Bulba, pt3chk.dpr (2002, bulba.untergrund.net pt3chk.7z) — tables taken from ProTracker 3.31-3.57; all nine identical to these. [D] Vortex Tracker II trfuncs.pas @ 5be961f6 agrees for 3.4-3.5.` |
| src/aykeys/Pt3Player.h:103 [F] (50 Hz) | F | B (clock) + E (frame length) | *Spectrum 128 Service Manual* (Amstrad; transcription by A. Dansby, spectrumcomputing.co.uk ZXSpectrum128K_TechnicalManual.pdf, sha256 1a562b5f…), PDF p. 33, "Clock pulses": "Crystal … 17.73447 MHz", "Z80 IC2 pin 6 3.54689 MHz"; World of Spectrum *128K ZX Spectrum Reference* FAQ: 228 T-states/line, 311 lines, "70908 T states per frame", "the '50 Hz' interrupt occurs at 50.01 Hz" | 3 546 890 / 70 908 = **50.0211 Hz** (the FAQ's "50.01" does not match its own figures). The FAQ gives no method | REFINES | `// [B] Spectrum 128 Service Manual (Amstrad), Clock pulses — Z80 3.54689 MHz; [E] WoS 128K reference FAQ — 70908 T-states/frame: 50.021 Hz, not 50.` |
| src/AlfMusicCard.h:36 [E] | E | B | Sather, *Understanding the Apple II*, pp. 3-5, 3-9, 3-13 (archive.org djvu OCR) | two Q3 cycles per 6502 cycle; the long cycle delays all 2 MHz signals by 1/2 colour reference | REFINES (C5) | `// [B] Sather, Understanding the Apple II (1983) pp. 3-5, 3-13 (OCR) — Q3 is two cycles per 6502 cycle, the long one included: average 2 x phase 0 (2 040 968 Hz on a real NTSC II).` |
| src/EchoPlusTMS5220Card.cpp:172 [F] (crystal or RC) | F | B for the chip; board still F | TI, *TMS5220 Voice Synthesis Processor Data Manual* (preliminary, June 1981), bitsavers components/ti/_dataBooks/ (sha256 fdcae73a…, read through tesseract OCR): "System clock" (PDF p. 4); recommended conditions (printed p. 10) "Operational frequency (External RC) 576 640 704 kHz"; Appendix A, printed p. 14, "RC option … 8 kHz R = 120-200 kΩ", trim ROMCLK to 160 kHz | the chip's clock is an internal RC oscillator completed by an external R (+10 pF), nominal 640 kHz = 8 kHz samples, ±10 % allowed; the manual shows no crystal option | REFINES: almost certainly RC on the card. A 2021 applefritter Echo II clone thread mentions a "pot" on the board, consistent with a trimmed R (grade E) | `// [B] TI TMS5220 VSP Data Manual (Jun 1981, OCR) App. A p. 14 — an RC oscillator (R 120-200k, 10 pF), 640 kHz nominal, 576-704 kHz allowed: the 8 kHz is trimmed, not crystal-exact.` |
| src/Ssi263Native.cpp:508 [F] (CTL mutes excitation, keeps filter charge) | F | B (first half) | SSI 263A data sheet (Silicon Systems; reactivemicro mirror, sha256 63e0983c…, no text layer, read through tesseract OCR), "Control Bit and Power Down Mode" | "The Power Down mode turns off the excitation sources and analog circuits to reduce power consumption, but maintains the present register settings" | CONFIRMS the excitation mute and the register retention; "keeps the filter charge" is NOT supported ("analog circuits" off) | `// [B] SSI 263A data sheet (OCR), Control Bit and Power Down Mode — CTL=1 "turns off the excitation sources and analog circuits … but maintains the present register settings". [F] the filter's held charge.` |
| src/Ssi263Native.cpp:394 / Ssi263Native.h:35 (cold state) | F | B (partial) | same data sheet: CTL "is also set high … upon power up"; "Following device power up; nominal values should be loaded into the attribute registers" | the power-up register contents are undefined (software must load them); CTL = 1 at power-up | REFINES (CTL at power-up is B; the rest stays F) | `// [B] SSI 263A data sheet (OCR) — CTL set at power-up; "nominal values should be loaded" after it: the other latches are undefined.` |
| src/Ssi263.h:225, src/Ssi263.cpp:154 (XCK = bus clock) | D | B (clone) | Tom Arnold, "MockingBoard Clone" schematic v1.0 (2010-05-17), wiki.reactivemicro.com File:Mockingboard_Schematic_Arnold.pdf | U3/U6 SSI-263: XCK (pin 22) = net O1-BUF (buffered Φ1), DIV2 (23) = GND; 6522 PHI2 = O1-BUF. The data sheet ("Time Base") asks for 800-1000 kHz with DIV2 low | CONFIRMS (clone drawing, not Sweet Micro's) | `// [B] T. Arnold MockingBoard clone schematic v1.0 (2010; ReactiveMicro wiki) — SSI263 XCK = buffered phase 1, DIV2 grounded. A clone drawing, not Sweet Micro's own.` |
| src/Mockingboard.cpp:1158 [F] (PD/RST wired to bus RESET?) | F | B (clone), not settled for the original | same Arnold schematic, crop of U3/U6 | **PD/RST (pin 18) is tied to TP1 (pin 3), not to the RST net**. The 6522s' RESB and the two diodes to the AY /RESET are on RST. The data sheet's pin table says TP1 "Do not use" | supports POM2's "not wired" assumption, for this clone | `// [B] T. Arnold MockingBoard clone schematic v1.0 (2010) — SSI263 PD/RST tied to TP1, not the bus RESET; [A, reported] AppleWin: an SSI263P keeps talking after Ctrl-Reset. Sweet Micro's own drawing not found.` |
| src/Sn76489.h:90 [F] (power-on latches) | F | E/A-reported | SMS Power, "SN76489" (Maxim), section "SN76489 registers" | "Discrete chips seem to start with random values (an SC-3000 is reported to start with a tone before the chip is written to …)"; Sega integrated versions start zeroed/silent | CONFIRMS the [F] stance (zeros are a stand-in) | `// [A, reported] SMS Power "SN76489" — discrete chips power up with random register values (an SC-3000 sounds a tone at once).` |

Note on Pt3Tables (REFINES). Bulba's notes in `pt3chk.dpr` say:
- "Pro Tracker note table is same in all PT3.3x and PT3.4r"
- "ASMorPSC and RealSound note tables are presented since PT 3.4x"
- "PT 3.4r has own (unique) ASMorPSC and RealSound note tables"
- "Volume tables are changed since PT 3.5x"

So POM2's `kAsm33`/`kReal33` are really PT **3.4r**'s tables: a true 3.3x had only
tables #0 and #1. PT 3.4r also used the *old* #0 table, while POM2/zxtune give every
version-'4' file the new tables. The header's version digit cannot tell 3.4r from a
later 3.4x, so this is an ambiguity to document. It is not a fixable bug.

---------------------------------------------------------------------------------

## 3. Claims searched, not improved (and what would settle them)

- **`AyPsgSynth.h:148`, `:295`, `:348` — the AY-3-8913 equality comparators [F].**
  - The only die in reach is an **8910**, and it uses `>=` comparators. If the 8913
    were the 8910 die in a 24-pin package (the usual claim; the GI data book treats
    them as one family), POM2's equality inference would be wrong. But the grade-A
    8913 observations (tomcw #1330, French Touch fenarinarsa.com/?p=3183) do not fit a
    `>=` counter. So the 8913 is most likely a later die revision.
  - Searched for an 8913 decap: none found (siliconpr0n lists 8910 and 8914 only).
  - **Settled by:** a decap of an AY-3-8913, or the scope test already named in the
    code.
- **`Via6522.h:809`, PB7 at T1 latch 0 [F] — lead, not verified.** MAME PR #16804
  (merged 2026-11-11, b850d81a) states:
  - the Ensoniq Mirage main-board schematic routes VIA PB7 (net SERCLK) as the ONLY
    clock of the 6850 ACIA;
  - the VIA is a 2 MHz 6522A;
  - the Mirage firmware runs T1 free-running at latch 0, "2MHz / 4 / 16 gives exactly
    31250 baud".

  If the Mirage schematic [B] and its firmware [C] check out, a working Mirage's MIDI
  is indirect proof that PB7 toggles every 2 cycles at latch 0. I could not reach the
  Mirage service-manual schematic (polynominal.com lists one). **Settled by:** that
  schematic page plus the Mirage OS's T1 setup, or the scope test in the code.
- **`Via6522.h:183`, `:199` (MEGA Audio continuous period; T2 IRQ late) [F]:** nothing
  public beyond mb-audit #9 / AppleWin #796. Needs a card.
- **`Mockingboard.h:266-279`, `Mockingboard.cpp:1472-1474` (Mockingboard 4c CPLD
  steering) [F]:** no equations or schematic published. Needs Ian Kim's CPLD source or
  a logic-analyser capture.
- **`EchoPlusCard.cpp:111` (does the Cricket/Echo wire SSI263 pin 18 to RESET) [F]:**
  no Echo/Cricket schematic found (applefritter thread 26457 says there are no tech
  details on the net). The TMS5220 Echo II clone thread (31659) has a board photo only.
- **`Sn76489.h:125` (divider 0 = 1024 on TI chips) [F]:**
  - SMS Power documents only Sega's behaviour (0/1 gives constant output).
  - Nouspikel's TMS9919 page (fetched through scrapling) is silent on 0, but it adds
    "attenuation accuracy is quite poor: ±1 dB", apparently from TI.
  - **Settled by:** the scope test in the code, or Lord Nightmare's test notes behind
    MAME's `:35` comment if he published them.
- **`Sn76489Synth.h:137` (noise reset on a same-value R6 write) [F]:** SMS Power says
  "When the noise register is written to, the shift register is reset" (any write).
  That is a description, not a measurement, so I did not raise it.
- **`AlfMusicCard.h:62` (shared-latch collision) and `:72` (absolute level) [F]:**
  - The TI data sheet's READY timing does not say whether the chip re-samples D0-D7
    while READY is low.
  - **Settled by:** a real MC1 (as stated), or the TI SN76489AN data sheet's
    write-timing figure read on the page image.
- **`Mc6840Ptm.cpp:142` / `Mc6840Ptm.h:46` (RS0 read leaves the bus undriven) [F]:**
  - The MC6840 data sheet (manualmachine OCR) says the data-bus drivers "remain in the
    high-impedance state except when the MPU performs a PTM operation". A read of RS0
    *is* a PTM operation, so this does not settle whether the bus is driven.
  - On an Apple II an undriven bus reads the floating bus, not 0.
  - **Settled by:** a read of $C0n0 on a real Passport card.
- **`Mc6840Ptm.h:50-52` and `PassportMidiCard.h:25` (O1-O3, gates, $C0nA-B "drum
  sync") [F]:** no Passport MIDI schematic or manual found online (museum record and
  a Reverb listing only). The listing mentions an "AMI S6840P".
- **`SamCard.h:47`, `:54`, `SamCard.cpp:49` (MEGA Audio DAC mirror; mono/right
  channel) [F]:** no new document.
- **`PorteParoleCard.h:59` (J2 beep path) [F]:** not searched further; the manual is
  already in POM2's hands.
- **`Ssi263Formant.*` constants [F] and `Ssi263.h:423` gain [F]:**
  - Nothing measurable published.
  - The SSI 263A data sheet (OCR) contradicts ITSELF on transitions:
    - "the rate of this transition is controlled by the articulation setting, bits
      TR2-TR0. This rate is relative in that articulation is not affected by speech
      rate bits R3-R0";
    - two paragraphs later: "All internal attribute transitioning is performed
      relative to the Speech Rate Register setting".
  - It says transitions are LINEAR. Casso's curve (`Ssi263Formant.cpp:208`) is an
    exponential glide; POM2's comment already admits it.
- **`Pt3Player.h:65`, `:97` (EA.PT3 single run; which chip clock a tune was written
  for) [F]:** per-tune, not settleable by a document.
- **`LhaArchive.h:65` [F], `SpeakerDevice.h:178` [F]:** out of reach / host-side tuning.
- **Mockingboard AYs reset by Apple RESET (uncited behaviour in
  `MockingboardCard::resetCard`) — lead.**
  - The ReactiveMicro wiki says early slot Mockingboards have a "Reset Bug": no
    /RESET to the AYs, so they keep sounding after Ctrl-Reset. It cites Michael J.
    Mahon, CALL-A.P.P.L.E. 12/1983.
  - The same wiki says the original Mockingboard C fixes it with 1N4148 diodes from
    each AY's pin 21 to the bus /RESET.
  - The Arnold clone has the diodes. Bill Garber's 2004 clone (AY /RESET from PB2
    only) does not.
  - POM2 resets the AYs on every variant. That would be wrong for an early Mockingboard
    / Sound I, if POM2 models one.
  - **Settled by:** Mahon's article, and Sweet Micro schematics per revision.

---------------------------------------------------------------------------------

## 4. Documents worth keeping

| document | where | covers |
|---|---|---|
| AY-3-8910 die netlist + transistor schematic (deathsoft & lvd, 2019, GPL-3.0) | github.com/lvd2/ay-3-8910_reverse_engineered @ cf8d14db (`rtl/ay_model.v`, `sch/ay-3-8910.pdf`); die photo drsvanhay.de/zoomify/AY-3-8910.html | counters/comparators, clock divider, noise LFSR, envelope SM, bus latches, reset — for the 8910 |
| GI 1982 Microelectronics Data Catalog (sha256 b609963d…) | bitsavers.org/components/gi/_dataBooks/1982_GI_Microelectronics_Data_Catalog.pdf, AY at pp. 5-18…5-24 (OCR text layer) | pinouts per package (8913 CLOCK = 20, RESET = 21), reset clears all registers, register descriptions |
| Bulba's pt3chk (2002) | bulba.untergrund.net/pt3chk.7z (`pt3chk.dpr`) | all PT3 note/volume tables, with the versions they came from |
| Bulba's PT3Docs, PTxTools, VT II 1.0 sources, Ay_Emul 2.9 sources | bulba.untergrund.net/progr_e.htm (archived 2024-12-15; current site ay.strangled.net) | PT3 format; PTxPlay Z80 player (grade C for the player, not downloaded: the PTxTools.7z fetch failed); the tracker's own tables |
| Vortex Tracker II source (Bulba, fork) | github.com/ivanpirog/vortextracker @ 5be961f6 `trfuncs.pas:523-597` | 3.4-3.5 note tables, 3.5 volume table |
| Spectrum 128 Service Manual (Amstrad, transcription) | spectrumcomputing.co.uk/pub/sinclair/technical-docs/ZXSpectrum128K_TechnicalManual.pdf, PDF p. 33 | crystal 17.73447 MHz, Z80 3.54689 MHz; § 5.6 PSG decode |
| WoS 128K reference FAQ | worldofspectrum.org/faq/reference/128kreference.htm | 228 × 311 = 70908 T-states/frame (no method stated) |
| Sather, *Understanding the Apple II* | archive.org/details/Understanding_the_Apple_II_1983_Quality_Software (djvu txt) | Q3 / long-cycle timing, ch. 3 |
| TI TMS5220 VSP Data Manual (prelim., Jun 1981, sha256 fdcae73a…) | bitsavers.org/components/ti/_dataBooks/TMS5220_Voice_Synthesis_Processor_Data_Manual_-_preliminary_Jun81.pdf | RC oscillator 640 kHz (576-704), timing chain, interface timing |
| SSI 263A data sheet (sha256 63e0983c…) | downloads.reactivemicro.com/Electronics/Speech/SSI-263A%20Data%20Sheet.pdf (image only, OCR needed) | pin table (TP1/TP2 "do not use"), power-down, time base 0.8-1 MHz, transition wording |
| Mockingboard clone schematics | wiki.reactivemicro.com/images/4/4a/Mockingboard_Schematic_Arnold.pdf (T. Arnold 2010, with SSI263s); …/images/8/85/Mockingboard_Schematic-Garber.gif (B. Garber 2004, no SSI263; AY /RESET = PB2 only; second 6522's IRQ to /NMI) | card wiring as two cloners read it; not Sweet Micro originals |
| ayumi | github.com/true-grue/ayumi @ 07c08b48 | another AY model ([D]); EP/TP/NP 0 → 1; its own AY/YM DAC tables (provenance unstated) |
| SMS Power SN76489 | smspower.org/Development/SN76489 | taps per system, power-on state, noise reset |
| MAME PR #16804 | github.com/mamedev/mame/pull/16804 | the Mirage PB7/latch-0 argument (lead) |

---------------------------------------------------------------------------------

## Counts

- Claims raised: **19 table rows**.
  - F → B or C: 6 (Pt3Tables, Ay3_8910.h:220 for the 8910, TMS5220 clock (chip),
    Ssi263Native CTL, SSI cold state, Mockingboard PD/RST on a clone).
  - E → B: 2 (Q3, pin number).
  - D → B: 9 (AY die items, SSI XCK on a clone).
  - Partial or reported: 2 (Pt3Player 50 Hz, SN76489 power-on).
- Contradictions: 2 substantive and both inferred from the 8910 die (EP = 0, R13
  resets the envelope counter), plus 3 minor (reset clears R14/R15, 8913 CLOCK pin
  number, the Q3 absolute Hz).
