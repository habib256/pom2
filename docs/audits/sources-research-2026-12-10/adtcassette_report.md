# ADTPro Server and cassette: raising the evidence grades

Domain: `src/adtpro/*`, `src/CassetteDevice.cpp`, `src/CassetteRecords.cpp`.
Input: `adtcassette.txt` (22 F/E claims, 63 D claims). Researched 2026-12-10.

## Sources and how they were read

- **ADTPro git** (github.com/ADTPro/adtpro), cloned. `3580637b` = HEAD (2026-05-28), the pin POM2 uses. **The 2.1.0 release tag is `v_2_1_0` = `31227fe4`**; `v2.1.0` does not resolve to a commit, so POM2 citations written "@ 2.1.0" should name `v_2_1_0`. Every client file cited below (`crc.asm`, `serproto.asm`, `sr.asm`, `prodosvars.asm`, `conio.asm`, `grub2main.asm`, `audproto.asm`) and `protocolwide.apt` are **byte-identical** at `v_2_1_0` and `3580637b`, so the line numbers hold for both. **Exception:** `bootstrapaudio.apt` (see C4).
- Grade conventions used here: the ADTPro **client** 6502 source = **C** (what the client expects, as the brief asks). David Schmidt's own `.apt` pages and the server UI's text = **B** (the author's documentation). The ADTPro **server** Java stays **D**.
- **Apple II Reference Manual, 1979** (A2L0001A). Read as archive.org OCR (`Apple_II_Reference_Manual_1979_Apple_djvu.txt`), **not** as page images. The OCR is noisy in places ("Du FD" for "D0 FD"). The bytes it shows match the ROM dump.
- **Monitor ROM**: bytes read from POM2's `roms/apple2p.rom`, `apple2.rom`, `apple2o.rom` and `apple2e_unenh.rom`. HEADR…RDBIT ($FCC9-$FD0B) and READ ($FEFD-$FF2C) are identical in all four. The enhanced //e ROM has different code at those addresses. I disassembled the bytes by hand.
- **W. Gayler, *The Apple II Circuit Description*** (Howard W. Sams, 1983, ISBN 0-672-21959-X), pp. 87 and 93-96. Read through a wiki **transcription** (wiki.kasettilamerit.fi, page "Apple_II", raw wikitext; the HTML view returns HTTP 500). I did not see a page image. Grade B (a book of circuit analysis); it states its times are "within 2 % of measured values".
- **Applefritter thread "DOWN THE APPLE CASSETTE INTERFACE RABBIT HOLE"** (node/32657, posts #6, #7 and #11, May 2022). Scope measurements on a PC48 Apple II clone and on a real Apple IIe (grade A), plus circuit analysis. Quotes checked against the fetched HTML.
  *Editor's note (2026-12-10): POM2 records these figures as [F] — which machine they were taken on is not yet confirmed — not as [A].*
- **Super Serial Card Installation and Operating Manual** (Apple, 1981). Scanned PDF from mirrors.apple2.org.za. I OCR'd it with tesseract, then **checked against the page images** for p. 15 (Table 2-5) and the firmware listing ($CAF7).
- **Apple IIc Technical Reference Manual**: archive.org OCR.
- **Microsoft**: the DCB documentation, and Windows-driver-samples `serial/serial/modmflow.c` @ `bc620750`.
- **QEMU** `docs/master/system/invocation.html` (fetched 2026-12-10).

---

## 1. CONTRADICTIONS

### C1. `src/CassetteRecords.cpp:18-21`: the Monitor's RDBIT loop is 13 cycles, not 11, and the ROM's 0/1 boundary sits ABOVE 0.75 ms

**What the code comment says.** "RDBIT counts an 11-cycle loop … the ROM's 0/1 boundary falls near 0.65-0.7 ms of a full cycle against 0.75 ms here."

**What the ROM does** ([C], dump bytes):
```
FCFD 88        RDBIT DEY            2
FCFE AD 60 C0        LDA $C060      4  (sample on its 4th cycle)
FD01 45 2F           EOR $2F        3
FD03 10 F8           BPL $FCFD      4  taken AND page-crossing: PC after = $FD05, target $FCFD
```
The loop is 2 + 4 + 3 + 4 = **13 cycles**. The branch costs 4, not 3, because the taken BPL crosses from page $FD back to page $FC. This is the MCS650x rule "add 1 if the branch is taken, add 2 if it crosses a page" [B].

**Independent confirmation** [B]. Gayler p. 96: "Routines in the monitor scan bit 7 at location $C060 every 12.8 microseconds looking for a transition." 13 cycles ≈ 12.7 µs. An 11-cycle loop would be 10.8 µs, a 12-cycle loop 11.7 µs.

**The 0/1 boundary that follows** ([C], my cycle count; overheads counted instruction by instruction):

| Position in the stream | Y reload | First sample after the previous detection |
|---|---|---|
| Between bits (RDBYTE $FCF4) | $3A | 53 cycles |
| Between the two halves of a bit | (no reload) | 25 cycles |
| First byte (READ `LDY #$3B`) | $3B | 50 cycles |
| Between bytes (READ `LDY #$35`) | $35 | 115 cycles |

- In steady state, the detected full cycle is T = 52 + 13·N, where N is the number of DEYs. The bit is 1 iff N ≥ 59, because CPY #$80 sets C when Y = $3A − N wraps below 0.
- So the boundary falls between T = 806 and T = 819 cycles; with the ±13-cycle sampling jitter, about **800-825 cycles, ≈ 0.79-0.81 ms**. At the NTSC average clock of 1.0205 MHz, 812 cycles = 0.796 ms.
- The $3B and $35 reloads land on the same boundary within about 13 cycles: 49 + 13·N with N ≥ 60, and 114 + 13·N with N ≥ 54. That is the listing's "COMPENSATE 0/1 INDEX".

**Consequence.**
- The comment's 0.65-0.7 ms is wrong. The ROM's boundary is not below POM2's 750 µs midpoint but about 50 µs above it.
- A full cycle between 0.75 and ~0.80 ms is a '1' for `decodeRecords` and a '0' for the real Monitor. This only affects `CassetteRecords`' own record decoder: the emulated machine runs the real ROM.
- The constant `kBitPairMaxUs = 750` may stay as a design choice, but the comment must not claim the ROM sits below it.

**Confidence: high.** The bytes come from four dumps, the 6502 branch timing is documented, and Gayler is an independent source.

**Suggested citation:**
```
// [C] Monitor ROM $FCFD-$FD04 (dump): RDBIT is DEY / LDA $C060 / EOR $2F /
//     BPL — 13 cycles, the BPL taken across $FD05->$FCFD costs 4.
// [B] W. Gayler, The Apple II Circuit Description (Sams 1983) p. 96, read
//     from a transcription: "scan bit 7 at location $C060 every 12.8
//     microseconds". The 0/1 test (RDBYTE LDY #$3A, CPY #$80) falls at
//     ~810 cycles of a full cycle (~0.79 ms), ABOVE this 750 us midpoint.
```

### C2. `src/adtpro/AdtAudioCodec.h:34-35`: the sync-detection limits are ~490 µs (ROM) and ~350 µs (client), not ~430 and ~320

**The ROM.** RD2 at $FF0A: `LDY #$24 / JSR RDBIT / BCS RD2`. A half-cycle is "short" iff N ≤ 36 samples. The first sample comes 36 cycles after the previous detection; each later sample is 13 cycles. So the limit is 36 + 13·35 = 491 against 504 cycles, i.e. **≈ 497 cycles ≈ 487 µs** [C].

**The client.** `audproto.asm:768` uses `ldy #$10`, with `RDBIT_NO_TIMEOUT` (`:817-828`).
- That loop is LDA $C000 / CMP / BEQ / DEY / LDA $C060 / EOR / BPL = **20 cycles**.
- The binary has no page crossing: POM2's packaged `adtproaud.raw` (2.1.0) puts the loop at $22C5-$22D3 and its BPL stays on the same page. The source warns about it at `:685` and `:757`: "this timing-sensitive routine can't cross a page boundary".
- The first sample comes 44 cycles after the previous detection, so the limit is 44 + 20·15 = 344 against 364 cycles: **≈ 354 cycles ≈ 347 µs** [C].

**Conclusion unchanged.** POM2's 200 µs sync half and ADTPro's 227 µs are short to both readers. Only the quoted numbers are off: they assumed an 11-cycle ROM loop.

**Confidence: high for the ROM, medium-high for the client.** The client figure depends on the assembled layout, which I checked in the 2.1.0 binary.

### C3. `src/adtpro/AdtAudioCodec.h:62-64` and `:137-138` (kPacketLeaderCycles, kMinLeader): the client's wait is NOT "2 header units, ~0.33 s"

**The mechanism** ([C] `audproto.asm:760-766` and the ROM HEADR at $FCC9-$FCD3). `aud_receive` does `jsr RD2BIT_NO_TIMEOUT / lda #$02 / jsr HEADR` and uses HEADR as a **delay**. The delay's length depends on two things:

- **X at entry.** X is the half-cycle count of the first unit, and the DEX/BNE loop runs it down. At every call site (`GETC`, `RECVWIDE`, `QUERYFNREPLY`) X is `>AUD_BUFFER`, set by `ldax #AUD_BUFFER`. In the 2.1.0 binary AUD_BUFFER = **$22EA**, so X = **$22 = 34**.
- **Carry at entry**, left by RDBIT's `CPY #$80` on a free-running Y, so effectively random.
  - **C = 1:** three long units, 34 + 512 = **546 half-cycles of 652 cycles ≈ 0.35 s**.
  - **C = 0:** the first unit's 34 halves are **short** (402 cycles: ZERDLY with no ONEDLY), then a single long unit of 256: **≈ 0.18 s**.
  - The same holds for the Monitor's own READ delay (LDA #$16) and WRITE leader (LDA #$40): A or A+1 long units.

**What follows.**
- ADTPro's packet leader is 300 periods of 770 Hz. At 44.1 kHz that is 28 samples per half, **≈ 0.38 s**; POM2's 650 µs halves make **0.39 s**.
- In the C = 1 case only about **30-40 ms of leader** is left when the client starts looking for the sync bit. That is about 24-30 cycles, against POM2's `kMinLeader = 32` half-cycles. This is no problem for POM2's decoder, because that limit applies to the Apple's output, not to its input.
- The comment's "~0.33 s" is close to the C = 1 case, but the margin is thinner than it suggests, and a shorter leader would fail half the time.
- The Apple's **own** packets (aud_send: `lda #$02 / JSR HEADR`) likewise carry either 512 long half-cycles (C = 1) or ~256 short (~394 µs, about 1.27 kHz) followed by 256 long (C = 0). POM2's decoder accepts only 0.75-1.25 × 650 µs as leader, so it resets on the short ones and then counts the 256 long ones; `kMinLeader = 32` is safe either way.

**Suggested citation:**
```
// [C] audproto.asm:764-765 @ v_2_1_0 (=3580637b): the client waits out
//     HEADR with A=2, X=>AUD_BUFFER ($22 in the 2.1.0 binary): 546 long
//     half-cycles (~0.35 s) with C set, 34 short + 256 long (~0.18 s) with
//     C clear ([C] ROM $FCC9-$FCD3, carry from RDBIT's CPY). 300 cycles
//     (0.39 s) leaves ~35 ms of tone before the sync bit.
```

**Confidence: medium-high.** The carry analysis comes from the disassembly; X comes from the binary.

### C4. Documentation vs documentation: 2000G or 2003G (`AdtAutoStart.h:27`, `AdtAutoStart.cpp:65`, `AdtAudioBootstrap.h:11`)

- **At the tag `v_2_1_0`**, `doc/src/site/apt/bootstrapaudio.apt:182` says "enter the command: `2000G`".
- **At `3580637b`**, the same line says `2003G`.
- **The server's dialog has said `2003G` since commit `8a57376c` (2016-11-12, "Update ProDOS invocation message to use address 2003 instead of 2000")**, which is inside 2.1.0: `src/org/adtpro/resources/messagesOrig.properties:147`.
- **PD.raw** (`packaging/adtpro/PD.raw`) starts `4C 8E 20 / 4C 8B 20 / 4C 88 20`: three different entry points. So 2000G and 2003G are not equivalent.

POM2 types 2003G and cites `bootstrapaudio.apt @ 3580637b`. That is correct at that pin. But `AdtAutoStart.h:27` cites "bootstrap pages @ 2.1.0", and at that tag the audio page says 2000G.

**Fix:** cite the pin `3580637b` for the audio page, or cite `messagesOrig.properties:147 @ v_2_1_0` (B: the author's own instruction text).

### C5. ADTPro's own protocol page (B) is wrong against its client (C) in one more place, beyond the $CD/$CC row POM2 already caught

`protocolwide.apt:613` gives the Home packet's check byte as **($18)**.
- The client sends **$19**: `serproto.asm:47` (`lda #$19 ; Pre-calculted check byte`).
- $C1 ^ $00 ^ $00 ^ $D8 = $19, because the client's letters carry the high bit: `applechr.i:22` `.define _(char) char | $80`, so CHR_A = $C1.

POM2 sends $19 (`AdtEngine.cpp:1214-1218`), so POM2 is right. The page is wrong.

Two smaller discrepancies:
- The same page still describes the Speediboot requests as **single bytes** ('2' = $B2, '6' = $B6, `protocolwide.apt:338-423`). Grub2 actually wraps them in an envelope: `$C1 $01 $00 $C6 $06` + payload + payload repeated (`grub2main.asm:240-243`, `:76-82`). POM2's parser already handles the envelope form.
- The 1979 Reference Manual's prose (B, p. 46-47, OCR) calls the checksum "the partial sum of all values in the range". The ROM (C) computes **$FF XOR every byte** (`$FF05 STA CHKSUM` with A = $FF from HEADR; `$FF1B EOR CHKSUM`). POM2 follows the ROM, correctly. The prose is loose.

### C6. `src/adtpro/AdtServer.h:27-30`: the SSC does NOT need DSR/DCD/CTS from an unconnected line; the problem is a cable that drives them low

**The hardware** [B]. Super Serial Card manual, 1981, p. 48 ("Data input and output"): "Three of the received handshake lines (Clear To Send, Data Carrier Detect, and Data Set Ready) have 15K ohm pullup resistors so the SSC will work with devices that do not assert those signals."

**The firmware** [C], printed in the same manual and checked on the page image at $CAF7-$CAFE (listing lines 60-62): `LDA STREG,Y / AND #$70 / CMP #$10 ;EQU IF TDR EMPTY, DCD, DSR, & CTS`. The firmware does wait for DCD and DSR.

**Reading.** POM2's claim "without which a Super Serial Card neither sends nor receives" holds only when the null-modem cable carries the host's DTR/RTS to those pins **and** the host drives them low (RS-232 negative, which overrides the 15 kΩ pullups). A cable without those wires leaves them pulled up, i.e. asserted. POM2's action (raise DTR and RTS) is still the right one; the comment overstates the condition.

**Confidence: high** (the page images were checked).

---

## 2. Table: claims improved

Column abbreviations: Cur = current grade, New = new grade. ADTPro paths are relative to the repository root, at `v_2_1_0` (`31227fe4`), identical at `3580637b` unless noted.

| POM2 file:line | Cur | New | Source | Quote / paraphrase | Verdict | Citation line to paste |
|---|---|---|---|---|---|---|
| `CassetteRecords.cpp:18` | F | C+B | ROM $FCFD-$FD04 (dump); Gayler p. 96 | 13-cycle loop, 12.8 µs sampling; boundary ~810 cycles | **CONTRADICTS** (see C1) | see C1 |
| `CassetteRecords.cpp:11-14` (header 649 µs, sync 200/250) | B/C | B (+C refined) | Gayler pp. 93-94 (transcription): "header… half cycles of 650 microseconds… 770 Hz. The sync bit contains one-half cycle of 200 microseconds followed by one-half cycle of 250 microseconds… within 2% of measured values"; Ref. Manual 1979 listing comments (OCR): HEADR "(650 USEC EACH)", WRBIT "250 USEC ('0') OR 500 USEC ('1')" | Exact cycle counts from the ROM: header half 652 cycles, sync 195 + 250, '0' 253 + 250, '1' 503 + 500 cycles. Woz counted 1 cycle = 1 µs; the real tone is 652 cycles/half ≈ 639 µs at 1.0205 MHz ≈ **782 Hz** (NTSC), ≈ 779 Hz on PAL | CONFIRMS (nominal), REFINES (cycles) | `// [B] Gayler, Apple II Circuit Description p. 94 (transcription): 650/200+250/250/500 us, "within 2% of measured". [C] ROM $FCC9-$FCEB: 652, 195+250, 253+250, 503+500 CYCLES (Woz's 1 cycle = 1 us).` |
| `AdtAudioCodec.h:21-26` ([B] "quoted from memory … not against a page image") | B (unverified) | B (verified via OCR) | Apple II Reference Manual 1979, Monitor listing (archive.org OCR): FCC9 HEADR "WRITE A*256 'LONG 1' HALF CYCLES (650 USEC EACH)", FCD4 "LDY #$21 (400 USEC)", FCD6 WRBIT "WRITE TWO HALF CYCLES OF 250 USEC ('0') OR 500 USEC ('1')", READ "DELAY 3.5 SECONDS / INIT CHKSUM=$FF / LOOK FOR SYNC BIT (SHORT 0) / SKIP SECOND SYNC H-CYCLE / INDEX FOR 0/1 TEST / COMPENSATE 0/1 INDEX"; p. 22 "1 volt (peak-to-peak)"; p. 46 "ten-second leader", "about 1,350 bits per second" | Note: the listing's "(400 USEC)" for the sync is the full short cycle (195 + 250 ≈ 445 cycles), not a half | CONFIRMS | `// [B] Apple II Reference Manual (1979), Monitor listing $FCC9-$FD0B, $FEFD-$FF2C (read from archive.org OCR): ...` |
| `AdtAudioCodec.h:34-35` (~430 / ~320 µs) | D | C | ROM $FF0A-$FF0F; `audproto.asm:767-771, 817-828`; 2.1.0 binary layout | ~487 µs (ROM), ~347 µs (client) | **CONTRADICTS** the numbers (see C2) | `// [C] ROM RD2 $FF0A (LDY #$24, 13-cycle RDBIT): short under ~497 cycles (~487 us); audproto.asm:768 ldy #$10, 20-cycle loop: under ~354 cycles (~347 us).` |
| `AdtAudioCodec.h:62-64`, `:137-138` (client waits 2 units, 330 ms) | D | C | `audproto.asm:760-766`; ROM HEADR; AUD_BUFFER = $22EA in the 2.1.0 `adtproaud.raw` | 546 long half-cycles (~0.35 s) or 34 short + 256 long (~0.18 s) | **REFINES / partly contradicts** (see C3) | see C3 |
| `AdtAudioCodec.h:13-17` (client = ROM WRITE with A=2) | (stated) | C | `audproto.asm:688-705` (`lda #$02 ; Only train for a little while - not 10 seconds!`, then `LDY #$27 / … LDY #$1D … LDY #$22`: byte-identical to ROM WRITE $FECD-$FEEC) | | CONFIRMS | `// [C] audproto.asm:688-705: aud_send = ROM WRITE ($FECD) with A=2.` |
| `AdtAudioCodec.h:71` kTailHalf | F | F (bounded by C) | `audproto.asm:781-798, 800-813, 830-836` | The client reads until RDBIT's TIMEY (255 × 27-cycle loop ≈ **6.75 ms** with no edge across a bit's two halves) runs out; it stores an extra $00 byte then. A 2.5 ms tail edge is read as half a stray bit, harmless because RECVWIDE parses by the envelope length. Neither the client nor the Monitor's READ (which stops at the checksum) needs the tail. Settled only by AC-coupling behaviour on real hardware | REFINES | `// [C] audproto.asm:783-784, 801-802: the client ends a packet after ~255x27 cycles (~6.75 ms) with no edge; a tail shorter than that is read as a stray half-bit past the checksum.` |
| `AdtAudioCodec.h:134` kQuiet 3 ms | F | F (+C context) | same | The client's own end-of-packet window is ~6.75 ms; 3 ms is POM2's own policy on the server side. The Apple starts its HEADR-delay toggling only after hearing the server's first two edges, so nothing from the Apple follows its checksum before the turnaround | REFINES | — |
| `AdtAudioLink.h:125` kTurnaroundSeconds | F | F (+C) | `audproto.asm:763` `RD2BIT_NO_TIMEOUT` | The client waits **with no time limit** for the reply's first edge (Escape aborts). The Apple imposes no maximum, and it listens within a few dozen cycles after its own aud_send returns, so it imposes no minimum either. 0.15 s is purely a host-side margin | REFINES | `// [C] audproto.asm:763, 815-828: the client waits for the reply's first edge with no timeout (Esc aborts).` |
| `AdtAudioCodec.h:173-178` kHysteresis / kFloor; `AdtAudioCodec.cpp:195` 30 Hz HP; `CassetteDevice.cpp:161` band | F | F (+B on the Apple's own input) | Applefritter node/32657 #6/#7/#11 (2022): 741 comparator, 1 MΩ / 12 kΩ positive feedback, trip points −33.4 / +53.8 mV at the op-amp, **87.2 mV** total, "input signal referred hysteresis … 2 x 87.2mV = 174.4mV" (the input is halved by a 12k/12k divider); high-pass **66.3 Hz** (100 nF, 12k + 12k); //e uses an MC1458; "measurement is spot on" on a real IIe. Gayler p. 95: AC-coupled by C10, attenuated 50 % by R17/R30, "R15 provides about 100 mV of hysteresis at the input of the comparator… minimum cassette input… about 1 volt peak-peak". Ref. Manual 1979 p. 103: input 1 V p-p nominal, 12 kΩ | The Apple's band is ABSOLUTE: ±~87 mV at the jack, asymmetric (about −67 / +108 mV). At the nominal 1 V p-p that is ≈17 % of the peak. This settles `CassetteDevice`'s "the Apple's own comparator" half of its F; real tape rips remain open. The slicer reads the HOST's capture of the Apple's OUTPUT, so these values bear on what POM2 PLAYS (level), not on the slicer | REFINES | `// [A] Applefritter node/32657 #6, #11 (2022; real //e): TAPE IN is a 741/MC1458 comparator with ~174 mV p-p hysteresis referred to the jack (1M/12k feedback, input halved), high-pass 66 Hz. [B] Gayler p. 95: ~100 mV at the comparator, min input ~1 V p-p.` |
| `AdtAudioLink.h:79-81` volume 0.8 | D/F | B/F | `bootstrapaudio.apt:99,176,275,362`: "Make sure your sound volume is set at 50% of maximum"; Ref. Manual 1979 p. 103: input 1 V p-p nominal; the Applefritter thread: 174 mV hysteresis (machine unconfirmed) | The 50 % is the author's advice (B). The Apple needs ≥ ~1 V p-p at the jack (B). 0.8 of full scale is still unmeasured | REFINES | `// [B] bootstrapaudio.apt:99 @ v_2_1_0 "volume … 50% of maximum"; [B] Apple II Ref. Manual (1979) p. 103: cassette in 1 V p-p nominal, 12 kOhm.` |
| `AdtProServer_ImGui.h:246` sscBaudCode [E] | E | **B** | SSC Installation and Operating Manual (Apple 1981) p. 15, Table 2-5 (page image checked) | 0 = switches, 1 = 50, 2 = 75, 3 = 109.92 (110), 4 = 134.58 (135), 5 = 150, 6 = 300, 7 = 600, 8 = 1200, 9 = 1800, 10 = 2400, 11 = 3600, 12 = 4800, 13 = 7200, **14 = 9600, 15 = 19200**. The same table is Table 3-5 in Communications mode. IIc TRM: the port-2 screen hole $047C = $16 = ACIA control register "300 baud" | CONFIRMS | `// [B] Super Serial Card Installation and Operating Manual (Apple, 1981) p. 15 Table 2-5: <n>B, 6=300 ... 14=9600, 15=19200 (0 = the switches).` |
| `AdtProServer_Apple.cpp:124`, `:388` (//c port 1 = Ctrl-I, port 2 = Ctrl-A) [E] | E | **B** | Apple IIc Technical Reference Manual (archive.org OCR): ch. 7 p. ~157 "The serial port 1 command character is set as Control-I when the Apple IIc is turned on"; ch. 8 p. 169 "Each command must be preceded by Control-A (the command character)"; "command character is set to Control-A" at port-2 power-up | | CONFIRMS | `// [B] Apple IIc Technical Reference Manual ch. 7-8 (archive.org OCR): port 1's command character is Control-I, port 2's Control-A.` |
| `AdtAutoStart.cpp:47`, `AdtAutoStart.h:27`, `AdtServer.h:99`, `AdtProServer_ImGui.h:243` (IN#2, Ctrl-A 14B, Return on SSC only, 9600 default) | D | **B** | `bootstrap.apt:69-81 @ v_2_1_0` (author's doc): "IN#2 … an IIc's serial port is always "virtual" slot #2"; "<ctrl-A>14B"; "The Super Serial card will require you to hit the Return key, but the IIgs or IIc will not"; `:232` "150ms pacing and 9600 baud". SSC manual p. 12: commands are "followed by <RETURN>"; IIc TRM ch. 8: "You do not have to press Return … after commands" | | CONFIRMS | `// [B] ADTPro bootstrap.apt:69-81 @ v_2_1_0 (D. Schmidt): IN#2, <ctrl-A>14B, Return on an SSC only. [B] IIc TRM ch. 8: no Return after a command.` |
| `AdtProServer_Apple.cpp:263`, `:375`, `AdtAutoStart.cpp:65` (audio bare metal) | D | **B** | `bootstrapaudio.apt:129-215 @ 3580637b` (CALL -151, 2000.xxxxR, 2003G at :182, 800.xxxxR, 800G); `messagesOrig.properties:147 @ v_2_1_0` (2003G) | At `v_2_1_0` the page says 2000G (C4) | CONFIRMS at the pin | `// [B] ADTPro bootstrapaudio.apt:129-215 @ 3580637b; 2003G also messagesOrig.properties:147 @ v_2_1_0 (the 2.1.0 page still says 2000G).` |
| `AdtEngine.h:185-190` loader pacing | D | D (+B context) | `bootstrap.apt:232`: "You should be able to run with 150ms pacing and 9600 baud on an unaccelerated Apple" | The author says 150 ms per line is enough; POM2's 250/500 ms are conservative | REFINES | — |
| `AdtEngine.cpp:72` CRC | D | **C** | `src/client/crc.asm:24-72` (UPDCRC / MAKETBL: "FLIP BITS 0, 5, AND 12" = poly $1021, MSB first); `serproto.asm:544-545` (`sty <CRC` init 0) | CRC-16/XMODEM | CONFIRMS | `// [C] ADTPro client crc.asm:24-72 + serproto.asm:544-545 @ v_2_1_0: poly $1021, MSB first, init 0 (CRC-16/XMODEM).` |
| `AdtEngine.cpp:84`, `:730` (RLE) | D | **C+B** | `serproto.asm` SENDWIDE `:542-` (difference from previous; a zero is followed by the run's end index) and RECVWIDE RW1/RW2 `:494-512`; `protocolwide.apt:558-572` "Page-based data, RLE encoded … CRC of all page-based data" | | CONFIRMS | `// [C] serproto.asm SENDWIDE :542, RECVWIDE RW1/RW2 :494-512 @ v_2_1_0; [B] protocolwide.apt:558-572.` |
| `AdtEngine.cpp:687` envelope check | D | **B+C** | `protocolwide.apt:453-461` "One byte: EOR of prior four bytes"; `serproto.asm:188-232` FNREQUEST | | CONFIRMS | `// [B] protocolwide.apt:457; [C] serproto.asm:188-232 (FNREQUEST).` |
| `AdtEngine.cpp:714` payload check | D | **B+C** | `protocolwide.apt:460-461` "EOR of the payload"; SENDFN (serproto) | | CONFIRMS | same form |
| `AdtEngine.cpp:205` query rc 0/2/4 | D | **B+C** | `protocolwide.apt:112-118` ($00 exists, $02 missing, $04 not a disk image); `serproto.asm:166-177` (QUERYFNREPLY: size LSB, MSB, then rc) | | CONFIRMS | `// [B] protocolwide.apt:112-118; [C] serproto.asm:166-177 (size lo, hi, rc).` |
| `AdtEngine.cpp:837` CD rc | D | **B** | `protocolwide.apt:100-104` ($00 ok, $06 unable) | | CONFIRMS | `// [B] protocolwide.apt:100-104.` |
| `AdtEngine.cpp:874` DIR payload | D | **C** | `serproto.asm:57-88` DIRREQUEST: FNREQUEST(CHR_D) (name + 0, length +1), then NIBPCNT, then check | | CONFIRMS | `// [C] serproto.asm:57-88 @ v_2_1_0.` |
| `AdtEngine.cpp:774` the $01 page/line form | D | **C** | `src/client/prodos/conio.asm:318-330` SCRAPE: `$01`, NIBPCNT+1 ("so it's never zero"), CV ("will always be +3"), `$00` | The 18 per page stays the server's (D, `CommsThread.java:519`) | CONFIRMS | `// [C] conio.asm:318-330 (SCRAPE): $01, page+1, screen row (+3), 0.` |
| `AdtEngine.cpp:955`, `:1007`, `:1168`, `:1231`, `:1292` (Get/Put flow, ACK/NAK + block, duplicates ACKed, nibble ACK/NAK/CAN/ENQ) | D | **B** (+C for the formats) | `protocolwide.apt:106-152, 154-197, 276-285`; PUTACKBLK `serproto.asm:265-291`; PUTREQUEST `:243-257` | The protocol page says of a duplicate packet "acknowledge so the client sends the next one". The retry count (3) and the 0.9 accuracy threshold stay D (server only) | CONFIRMS | `// [B] protocolwide.apt:139-148 (ACK/NAK + block); [C] serproto.asm:265-291 (PUTACKBLK).` |
| `AdtEngine.cpp:811` Home 'X' | D | **B+C** | `protocolwide.apt:605-614`; client RECVWIDE (`'X'` → ABORT); HOMEREQUEST `serproto.asm:38-50` | | CONFIRMS | `// [C] serproto.asm:38-50 (sends check $19; protocolwide.apt:613's "$18" is wrong).` |
| `AdtEngine.cpp:1214` the stray-ACK reply's $19 | D | **C** | `serproto.asm:47` | Client sends $19 | CONFIRMS POM2; contradicts the B page (C5) | as above |
| `AdtEngine.cpp:1117` Speediboot file by digit | D | **C** | `grub2main.asm:69-122` (requests $B2; expects 'P' = $50, size LSB, MSB ≠ 0, stream to $2000, then `jmp $2000`), `:124-160` (requests $B6; 'A' = $41, stream to $0800), `:240-243` (envelope `$C1 $01 $00 $C6 $06`, payload, payload repeated); `protocolwide.apt:338-397` (B, older single-byte form) | | CONFIRMS (+ C5) | `// [C] grub2main.asm:69-160, 240-243 @ v_2_1_0: $B2/$B6 in a $C6 envelope; reply 'P'/'A', size lo, hi (hi non-zero), bytes.` |
| `AdtEngine.h:182` 40-block client buffer | D | **C** | `src/client/sr.asm:171-178` (SMMORE/SMFULL `cmp #$28 / ldy #$28`), `:407` "Send or receive from zero to 40 ($28) blocks", `:441` clears $50 pages; `prodosvars.asm:45` BIGBUF = $6600 | | CONFIRMS | `// [C] sr.asm:171-178, 407 @ v_2_1_0: 40 ($28) blocks per buffer from BIGBUF=$6600 (prodosvars.asm:45).` |
| `AdtEngine.cpp:538` NAK policy | F | F (+C) | `serproto.asm:423-444` SENDBLKS: resends on any non-ACK reply with **no limit** (`cmp #CHR_ACK / bne :-`); it gives up only on a GETC timeout | The client never stops retrying on its own, so the server's cap is the only one | REFINES | `// [C] serproto.asm:431-439: the client resends on any non-ACK, without limit.` |
| `AdtServer.cpp:128` DTR/RTS after SetCommState | F | F (+C for the in-box driver) | Windows-driver-samples `serial/serial/modmflow.c:244-247` (DTR), `:359-361` (RTS) @ `bc620750` | `SerialSetupNewHandFlow` touches DTR only `if (!DeviceIsOpened \|\| (old & SERIAL_DTR_MASK) != (new & SERIAL_DTR_MASK))`, and the same for RTS. A SetCommState that writes back the same "disabled" mode leaves the line where EscapeCommFunction put it. The DCB documentation is ambiguous ("when the device is opened"). FTDI/Prolific VCP drivers are closed source and remain [F] | REFINES | `// [C] Windows-driver-samples serial/serial/modmflow.c:244-247, 359-361 @ bc620750: the reference serial driver changes DTR/RTS only when their MODE changes; vendor USB drivers unknown [F].` |
| `AdtServer.h:27-30` (SSC needs DSR/DCD/CTS) | D | **B+C** | SSC manual p. 48; firmware $CAF7-$CAFE | see C6 | REFINES / partly contradicts | `// [B] SSC manual (1981) p. 48: CTS, DCD, DSR have 15K pullups; [C] SSC firmware $CAF7-$CAFE: sends when TDRE and DCD and DSR asserted.` |
| `AdtGuestUdpBackend.h:37` (.2/.3/.15 used, .4 SMB) | F | F (choice) + B for the numbering | QEMU invocation docs (`-netdev user`): host "the 2nd IP … x.x.x.2", dhcpstart "the 15th to 31st IP … x.x.x.15 to x.x.x.31", dns the 3rd IP, `smb=` "By default the 4th IP in the guest network is used, i.e. x.x.x.4" | .65 lies outside the DHCP range .15-.31. **Correction:** the .4 SMB server is a **QEMU** feature (`-netdev user,smb=`), not a libslirp service | REFINES | `// [B] QEMU docs, -netdev user: host .2, dns .3, DHCP .15-.31, smb= server .4 (QEMU's, not libslirp's).` |

**Count:**
- E → B: 3 claims (`AdtProServer_ImGui.h:246`, `AdtProServer_Apple.cpp:124` and `:388`).
- D → B or C: about 30 locations (the AdtEngine protocol rules, the bootstrap pages, the 40-block buffer, Speediboot, the CRC, the SSC lines).
- The B claim in `AdtAudioCodec.h:21` that was "quoted from memory": now verified against the listing's OCR.
- F claims refined with C/B/A bounds: 9 (they stay F as policies).
- Contradictions: 2 high-confidence errors in POM2 comments (C1, C2), 1 medium-high (C3), 1 citation-pin slip (C4), 2 documentation errors where POM2 is right (C5), 1 overstatement (C6).

---

## 3. Searched but not improved (what would settle them)

- **`CassetteDevice.cpp:141`** "~17 k/s of hiss transitions, [F] a simulation". Settled by a real rip of tape hiss counted through the same comparator. the thread's "crap band" figures (67-100 mV of noise against 87 mV of hysteresis at the op-amp) show the real comparator itself runs close to its noise, but they say nothing about a WAV's hiss.
- **`AdtAutoStart.h:31`** margins (1 s; 8 s after 2003G). No source. Settled by timing ProDOS's relocation on a real //e: a scope on $C020, or the time until the `*` prompt returns.
- **`AdtEngine.cpp:538`, `AdtUdpLink.h:74`, `AdtServer.h:154`, `AdtEngine.h:169`.** These are policies. ADTPro's server values (15 s, 5 s, answer whoever spoke last) stay D. The client side gives only the context in the table.
- **`AdtNibble.h:28`** (which analysis gives the better .nib). Settled by known-protected disks copied both ways and compared against a flux capture (A2R).
- **`AdtAudioLink.h:81`** volume 0.8. Settled by measuring the p-p voltage at the Apple's TAPE IN jack for a given host setting against the ~1 V p-p nominal. the thread's 174 mV hysteresis is the floor.
- **`AdtAudioCodec.cpp:195`** 30 Hz high-pass. The Apple's own input is 66 Hz (A/B), but the slicer works on the host's capture of the Apple's cassette OUT: the Apple's output is attenuated to 0.8 % (Gayler) or "25 mV into 100 Ω" (Ref. Manual p. 103), through R18/R19. Settled by a recording of a real Apple's OUT.
- **`AdtAudioCodec.h:173-178`** kHysteresis 0.3 / kFloor 0.01. Settled by captures of a real Apple's OUT. Its level is ~25-32 mV, so the host's input gain decides the floor.
- **`AdtServer.cpp:128`** for USB adapters: needs a line monitor on an FTDI and a Prolific device, as the comment says.
- **The //c serial nB code table.** The IIc TRM table is garbled in the OCR ("Sets baud rate to value corresponding to nn"). Its page image would confirm that the //c accepts the same 1-15 codes. The $047C = $16 = "300 baud" entry shows the low nibble 6 = 300, consistent with the 6551 table.

## 4. Documents worth keeping

| Document | URL | Covers |
|---|---|---|
| ADTPro repository | https://github.com/ADTPro/adtpro (tag `v_2_1_0` = 31227fe4; HEAD 3580637b) | Client 6502 source (C): `src/client/crc.asm`, `prodos/serial/serproto.asm`, `prodos/audio/audproto.asm`, `prodos/ethernet/*`, `sr.asm`, `prodos/conio.asm`, `prodos/serial/grub2/grub2main.asm`, `prodos/prodosvars.asm`. Author docs (B): `doc/src/site/apt/protocolwide.apt` (wide protocol + VSDrive packet formats; two errors), `bootstrap.apt`, `bootstrapaudio.apt`, `vsdrive.apt`, `connectionsaudio.apt` |
| Apple II Reference Manual 1979 | https://archive.org/details/Apple_II_Reference_Manual_1979_Apple (`_djvu.txt` OCR; PDF for page images) | Cassette interface prose p. 22, Monitor W/R p. 46-47, jack levels p. 103 (1 V p-p, 12 kΩ in; 25 mV into 100 Ω out), Rev 1 input change, annotated Monitor listing |
| Apple II Reference Manual Jan 1978 ("Red Book") | https://archive.org/details/applerefjan78 | Earlier listing (not read) |
| W. Gayler, *The Apple II Circuit Description* (Sams 1983), pp. 87, 93-96 | transcription: https://wiki.kasettilamerit.fi/wiki/index.php?title=Apple_II&action=raw | Tape format with "within 2 % of measured" times, input circuit (C10, R15-R17, R30; ~100 mV hysteresis; ~1 V p-p minimum), output 32 mV p-p, 12.8 µs sampling. **Get a scan of the book to raise from transcription** |
| Applefritter, "DOWN THE APPLE CASSETTE INTERFACE RABBIT HOLE" | https://www.applefritter.com/node/32657 | Scope readings (machine unconfirmed; POM2 keeps them [F]) of TAPE IN hysteresis on a real //e (MC1458) and a PC48 clone (741), schematic values, 66.3 Hz corner |
| Super Serial Card Installation and Operating Manual (1981) | https://mirrors.apple2.org.za/Apple%20II%20Documentation%20Project/Interface%20Cards/Serial/Apple%20II%20Super%20Serial%20Card/Manuals/ | nB table (p. 15, Table 2-5 / Table 3-5), command characters, handshake pullups (p. 48), full firmware listing (Jan 1981). Image-only PDF: OCR with tesseract, check against the page images |
| Apple IIc Technical Reference Manual | https://archive.org/details/Apple_IIc_Technical_Reference_Manual | Serial ports 1/2 command characters, power-up settings, screen holes ($047C = $16, 300 baud) |
| Windows-driver-samples serial | https://github.com/microsoft/Windows-driver-samples/blob/bc620750290b6bd463a8168ade5e54255ab9cac7/serial/serial/modmflow.c | When the reference serial driver changes DTR/RTS |
| QEMU invocation docs | https://www.qemu.org/docs/master/system/invocation.html | slirp default numbering (.2/.3/.15-.31/.4 SMB) |

### Verified vs inferred

- **Verified:**
  - ROM bytes and loop structure, from four dumps.
  - The 13-cycle loop: from the bytes, plus Gayler's 12.8 µs.
  - The SSC table and firmware line: page images seen.
  - The ADTPro source lines, and the AUD_BUFFER address and loop layout in the packaged 2.1.0 binary.
  - The 2000G/2003G history, from git.
  - The thread's quotes, from the fetched HTML.
- **Inferred (cycle arithmetic, not run):**
  - The exact boundary cycle counts in C1/C2, and the client's 27-cycle/6.75 ms timeout.
  - The carry-dependent HEADR lengths in C3.
  - A quick check under POM2's own CPU (the adt_cassette harness: count $C060 reads between edges) would confirm them.
- **OCR-only:**
  - Ref. Manual 1979 listing comments and prose.
  - IIc TRM statements.
  - Gayler (transcription).
