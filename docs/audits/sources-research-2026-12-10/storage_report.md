# Storage domain: sources that raise POM2's F / E / D claims

Research date 2026-12-10. Input: `research/storage.txt` (47 F/E, 44 D claims).
Every downloaded file is under `research/downloads/storage/<name>/`.
"Verified" below means I read the passage myself in the source (OCR or a page
image, as stated). "Inferred" is marked as inferred.

---

## 0. Contradictions (read these first)

### C1. `src/LironCard.h:33` — "$FABA is the middle of an instruction" on the old Monitor. **Wrong.**
- **What the code says:** the Liron's "continue the boot scan" exit `JMP $FABA`
  ($CEA1) lands, on an original ][ (old Monitor), "in the middle of an
  instruction".
- **What the source says:** in the original Monitor, $FABA is an instruction
  boundary. It is the `JSR PCADJ2` at the start of the Monitor's **XJSR**
  routine (the STEP/TRACE simulation of JSR): `FAB9 18 XJSR CLC` /
  `FABA 20 54 F9 JSR PCADJ2` / `FABD AA TAX` / `FABE 98 TYA` / `FABF 48 PHA` /
  `FAC0 8A TXA` / `FAC1 48 PHA` / `FAC2 A0 02 LDY #$02`.
  - [C] Apple II Reference Manual (1978, "Red Book"), Monitor ROM listing.
    archive.org `Apple_II_Redbook`, djvu OCR text: the address column lists
    `FAB9:` and `FABA:` as separate instruction addresses, and the label
    column has `XJSR` and the comment "PCADJ2 UPDATE PC AND PUSH ONTO STACK FOR
    JSR SIMULATE". (Read through OCR.)
  - [C] Checked against the bytes of `roms/apple2o.rom` (SHA-256 68d9db6b…,
    the catalogue's entry). `$FAA2 4C 65 FF` (JMP MON) ends BREAK, so
    `$FAA5` begins XRTI. Tracing on from there gives `$FAB9 18`,
    `$FABA 20 54 F9`. Both readings agree.
- **Consequence:** on a ][ the exit lands in the Monitor's JSR emulation, which
  uses the trace-mode PC ($3A/$3B) and LENGTH ($2F). It does not continue a
  boot scan. The behaviour the [F] worries about is the same, but the
  sentence describing it is wrong.
- **Confidence:** high, from two concordant grade-C readings.
- Ready to paste:
  `// [C] Apple II Reference Manual (1978) Monitor listing, and roms/apple2o.rom — on the old Monitor $FABA is XJSR's JSR PCADJ2 ($FAB9 CLC / $FABA 20 54 F9), the STEP/TRACE JSR simulator: an instruction boundary, not a boot scan.`

### C2. `src/DiskImage.cpp:1116` — rejects INFO version > 3. **The WOZ spec says to accept it.**
- **What the code does:** it refuses `info_version` outside 1..3, citing [D]
  MAME as_dsk.cpp:337-339.
- **What the source says:** [B] WOZ 2.1 reference, applesaucefdc.com/woz/reference2/,
  § INFO Chunk (fetched 2026-12-10, quote verified in the raw HTML): "To be
  sure that your woz loading is future proof, use >= when checking the INFO
  Version field. The INFO chunk will always be upgraded in a safe way for older
  consumers." The same table says "Current version is 3."
- **What it means:** a WOZ with INFO version 4+ is meant to load in a v3
  reader, which uses only the fields it knows. POM2 (like MAME) refuses it.
  Version 0 is still out (the field starts at 1).
- **Confidence:** high on the text. No version-4 file exists yet.
- Ready to paste:
  `// [B] WOZ 2.1 reference § INFO Chunk — "use >= when checking the INFO Version field. The INFO chunk will always be upgraded in a safe way for older consumers": a version above 3 must load, reading only the v3 fields. [D] MAME as_dsk.cpp:337-339 @ mame0289 rejects it — do not follow.`

### C3. `src/Sony35Drive.cpp:1098` — /READY (sense $E) ignores the motor. **The drive spec ties READY to the motor.**
- **What the code does:** /READY reads 0 (ready) whenever a medium is loaded,
  motor on or off. The comment says this is a deliberate divergence from
  MAME, because the //c+ ROM "strobes MotorOff (register 6) and then waits on
  /READY", and gating on the motor deadlocked that wait.
- **What the source says:** [B] Apple drawing 699-0452-A, *800K Double-Sided
  Drive ERS* (Sep 1986; bitsavers `pdf/apple/disk/sony/MP-F51_specs/669-0452-A_800K_Double-Sided_ERS_Sep86.pdf`,
  read through the PDF's OCR text layer):
  - § 3.2.4.12, pdf p. 20: "/READY is a zero when the head position is settled
    on desired track, motor is at the desired speed, and a diskette is in the
    drive."
  - § 3.4.4 "/READY for Motor-On or Disk-In", pdf p. 28: READY follows
    MOTORON + CSTIN with T1 ≤ 600 ms. Then T3 = "1.08" (units unreadable in
    the OCR) and T4 = "50 msec max to be valid".
  - § 3.4.3.3, pdf p. 27: READY also goes high during every step: 36 ms max
    without a speed-group change, 152 ms max with one.
- **Reading:** on the drive this ERS specifies, a ROM that turns the motor off
  and then waits for /READY = 0 would hang too. Two explanations are possible.
  The //c+ wait may actually be for /READY = **1** (a polarity misread in
  POM2's trace), or the //c+ internal mechanism may behave differently from
  this Sony MP-F51W spec.
- **Confidence:** high on the document. Low to medium that POM2's behaviour is
  wrong: it was forced by the real ROM booting. **Recommended:** re-trace the
  //c+ ROM's wait loop (its polarity, and which register it waits on) against
  this spec before touching anything.
- Ready to paste:
  `// [B] Apple 699-0452-A 800K Double-Sided ERS (1986) § 3.2.4.12 — "/READY is a zero when the head position is settled on desired track, motor is at the desired speed, and a diskette is in the drive"; § 3.4.4: ≤ 600 ms after MOTORON. POM2 reports READY with the motor off (the //c+ ROM's wait, bug hunt #9) — a divergence from the drive spec, not only from MAME.`

### C4 (partial). `src/Dan2Card.cpp:193` — "several replies sit unread" cannot happen on the real card.
- **What the code does:** it queues a second reply when a new 6-byte command
  arrives while earlier reply bytes are still unread, and drops the backlog
  past `kMaxUnreadReply`.
- **What the source says:** [C] the ATmega firmware (profdc9/Apple2Card @ 33763723,
  `Apple2Arduino/Apple2Arduino.ino`). The same code is in ThorstenBr/Apple2Card
  @ 28e95956 (`:217-225`).
  - `write_dataport()` (:133-141) busy-waits `while (READ_IBFA() != 0);`
    before every reply byte.
  - Block replies (:408-417, :483-494) do the same per byte.
  - `loop()` (:741-744) reads the next command byte only after `do_command()`
    returns, that is, after the Apple has read every reply byte.
- **Reading (inferred):** the ATmega never holds more than one unread byte in
  the 8255. It does not read a new command until the old reply is fully
  drained. A command the Apple writes in the meantime goes into the 8255's
  single output latch; each further byte overwrites it (8255 mode-2 output
  latch, Intel 8255A data sheet — not re-read here). So the real card would
  stall, or lose all but the last command byte. It would not execute the new
  command.
- POM2's drop is a safe stand-in, but the comment's model ("several replies
  sit unread") is not what the hardware can do.
- **Confidence:** high on the firmware code. The 8255 overwrite detail is
  recalled, not re-read.
- Ready to paste:
  `// [C] Apple2Arduino.ino @ profdc9/Apple2Card 33763723 :133-151, :741-744 — the ATmega sends each reply byte only after IBF clears and reads the next command only after the whole reply is consumed: one unread byte at most, never two replies; a command written meanwhile sits in (and is overwritten in) the 8255's one output latch.`

---

## 1. Table of claims improved

| file:line | was | now | source (where) | what it says | verdict | ready-to-paste citation |
|---|---|---|---|---|---|---|
| src/SmartPortCard.cpp:187 | F | B | Apple IIc Technical Reference, 2nd ed. (1987), ch. 11, Tables 11-33 and 11-34, p. 378-379 (archive.org `AppleIIcTechnicalReference2ndEd`, OCR) | DB-19 pins: 1-4 GND, 5 −12V, 6 +5V, 7-8 +12V, 9 EXTINT* (//c+: ENBL*), 10 WRPROT/SENSE, 11-14 SEEKPH0-3 (CA0-2, LSTRB), 15 WRREQ*, 17 EN2*, 18 RDDATA, 19 WRDATA; //c+ pin 4 = 3.5*. **No RESET pin.** | CONFIRMS | `// [B] Apple IIc Technical Reference 2nd ed. (1987) Tables 11-33/11-34 p. 378-379 (OCR) — the external disk port carries GND, ±12 V, +5 V, EXTINT*/ENBL*, WRPROT, SEEKPH0-3, WRREQ*, EN2*, RDDATA, WRDATA: no RESET line reaches the drives.` |
| src/SmartPortCard.cpp:187, Liron side | F | B (third-party schematic) | steve-chamberlin/fpga-disk-controller @ 31488767, `eagle/Liron - original/liron.sch`, nets read from the Eagle XML | DB-19 J6: 1-4 GND, 5 −12V, 6 +5V, 7-8 +12V, 9 NC(EN2), 10 SENSE, 11-14 PH0-3, 15 /WRREQ, 16 NC(SEL), 17 /ENABLE1, 18 RDDATA, 19 WRDATA. Net `/RES` goes only to IC2 and the IWM's /RESET. | CONFIRMS | `// [B] liron.sch (steve-chamberlin/fpga-disk-controller @ 31488767, traced from a board) — the Liron's DB-19 J6 has no RESET pin; /RES (slot pin 31) reaches only IC2 and the IWM's /RESET.` |
| src/LironCard.cpp:326 | F | B + C | Same two connector sources; Liron ROM $C9E5 (BMOW `disasm.asm`); POM2's existing [C] reading of the UniDisk ROM ($E799) | Nothing on the cable carries the Apple's RESET. The drive renumbers only after a bus reset, which the firmware drives as a phase pattern. Liron $C9E5: `LDA $C081,X` (PH0 on), `LDA $C085,X` (PH2 on), wait $50 × ~1 ms, then phases off and ~10 ms. Inferred: a UniDisk keeps its number across Ctrl-Reset. | REFINES (F → inferred from B + C; an [A] Ctrl-Reset test on the iron would close it) | `// [B] IIc Tech Ref 2nd ed. Table 11-33 and liron.sch J6: no RESET on the disk port; [C] Liron ROM $C9E5 — the bus reset is PH0+PH2 held ~80 ms by the firmware, which it sends only from boot/INIT. So the drive keeps its number across the Apple's RESET.` |
| src/SmartPortCard.cpp:490 | F | B (refines) | IIc Tech Ref 2nd ed., SmartPort "Init ($05)", p. 230 (OCR) | "The Init call causes SmartPort to execute its initialization sequence, causing a hardware reset of all devices and assigning a unit number to each device … This call is executed automatically on system startup or forced cold reset." Unit numbers: p. 209-210. | REFINES (when the //c firmware numbers: power-on and Ctrl-OA-Reset, never a warm reset) | `// [B] IIc Tech Ref 2nd ed. p. 230 — Init "is executed automatically on system startup or forced cold reset" and resets every device then numbers them; a warm reset does not.` |
| src/DiskIICard.cpp:634 | F | B (chip), F (//c wiring) | IWM Specification rev 19 (Apple, 1982-09-24; brutaldeluxe.fr PDF; my tesseract OCR plus page images): p. 7 "All eight state bits are reset to 0 by /RESET low"; p. 8 "All eight mode bits are reset to 0 by /RESET low"; p. 5 /RESET "places all IWM outputs in [their in]active state". IIc Tech Ref 2nd ed. Table 11-14 p. 326, IWM pin 23: "places all IWM outputs in their inactive state and sets all state and mode register bits to 0". //c+: Table 11-15 p. 327-328, MIG pin "IWMRES*: Latched output bit to reset IWM". | RESET on the IWM = phases off, motor off, drive 1, Q6/Q7 low, mode 0, and the enables go inactive at once (no 1 s coast). On the //c+ the IWM's /RESET is a MIG latch output, not the bus RESET directly. | REFINES | `// [B] IWM spec rev 19 p. 7/p. 8 and IIc Tech Ref 2nd ed. Table 11-14 — /RESET clears all eight state bits and all mode bits and puts every output inactive: the //c's drive stops at once, drive 1, Q6=Q7=0. [B] Table 11-15: on the //c+ the IWM's /RESET is the MIG's latched IWMRES* output. [F] The plain //c's wiring of IWM pin 23 (schematic not read).` |
| src/DiskIICard.h:600 and :606 | D | B | Same IWM spec p. 8, IIc TRM Table 11-14 | Mode register = 0 after /RESET. | CONFIRMS | `/// [B] IWM spec rev 19 p. 8 — "All eight mode bits are reset to 0 by /RESET low" (also IIc Tech Ref 2nd ed. Table 11-14). [D] MAME iwm.cpp device_reset @ mame0289 agrees.` |
| src/DiskIICard.h:1161 (bit 5, bits 0-4) | D | B | IWM spec rev 19 p. 9 (OCR), status register | "bits 0-4 same as mode register; 5: 1 = either /ENBL1 or /ENBL2 is currently active (low); 6: MZ; 7: 1 = SENSE input high". | CONFIRMS (the [F] about the //c's empty-drive sense stays) | `/// [B] IWM spec rev 19 p. 9 — status bit 7 = SENSE, bit 5 = "/ENBL1 or /ENBL2 is currently active", bits 0-4 = the mode register.` |
| src/IWMDevice.h:53 | D | B | IWM spec rev 19 p. 5 (pin list) and p. 4; IIc TRM Table 11-14 pin 25 | Q3 is "2.0 MHz clock input used to qualify the timing of the serial data written out in synchronous mode"; "In asynchronous mode the Q3 input may be tied low". | REFINES (Q3 matters only for synchronous-mode writes, as POM2 says) | `// [B] IWM spec rev 19 p. 4-5 — Q3 (2 MHz) only times synchronous-mode write data; "in asynchronous mode the Q3 input may be tied low".` |
| src/ProDOSDiskFs.cpp:642 and src/BlockVolumeMap.cpp:222 | F | B | Apple II Technical Notes, ProDOS 8 #25 "Non-Standard Storage Types" (12/91), in `docs/Apple 2 Tech Notes 1993 03.pdf`, p. 674-675 | "As ProDOS stores files non-contiguously up from the bottom, **PPM creates pseudo-volumes contiguously down from the end** of the ProFile." key_pointer = TOTAL_BLOCKS − 2 when created; "The Pascal volume directory contains two separate contiguous data structures". | CONFIRMS contiguity. Also implies the run ends at TOTAL_BLOCKS − 1, a check POM2 could add. | `// [B] ProDOS 8 TN #25 — "PPM creates pseudo-volumes contiguously down from the end of the ProFile": the area is the contiguous run key .. key+blocks_used-1, ending at TOTAL_BLOCKS-1.` |
| src/ProDOSDiskFs.cpp:71 (subdirectory header) | F | C | ProDOS 8 v2.0.3 kernel, CREATE: A2osX/A2osX @ f3fe66f7, `ProDOS.203/ProDOS.S.XDOS.B.txt` (cmvheadr/cmvpass) and `ProDOS.S.XDOS.F.txt:629-632`. The same 10-byte template is in the bundled ProDOS 2.4.3 PRODOS file (`packaging/disks/ProDOS_2_4_3.po`, offset 0x4004). | CREATE copies the entry into the new header, then overwrites header +$10..+$17 from `pass` (`75 xdosver compat C3 27 0D 00 00`) and +$1C..+$23 from `xdosver` (`00 00 C3 27 0D 00 00 00`). So a subdirectory header's access is always **$C3**, entry_length $27, entries_per_block $0D, whatever access the CREATE caller passed for the entry. | CONFIRMS $C3 for subdirectories. The volume header stays [F]: the bundled images show both $C3 and $E3. | `// [C] ProDOS 8 2.0.3 CREATE (XDOS.B cmvpass; template "75 xdosver compat C3 27 0D 00 00", XDOS.F:629) and the same bytes in ProDOS 2.4.3 — a subdirectory header's access is always $C3 (entry_length $27, $0D per block). [F] Volume header: images seen with $C3 and $E3.` |
| src/ProDOSVolume.cpp:685 | F | C | My own da65 disassembly of the ProDOS boot blocks 0-1 of `packaging/disks/ProDOS_2_4_3.po`, loaded at $0800. The identical blocks (SHA-1 8cf53a1a2a54…) are on ADTPRO-2.1.0.PO, CHROMABREAK.po and A2FILECMD-PRODOS-XL. | $08E3-$08FC: the index block is read to $1E00/$1F00; each entry `LDA ($4A),Y / STA $46 / LDA ($4C),Y / STA $47 / ORA ($4A),Y / BNE $08E3`; `JMP $2000` on the first entry that is $0000. **A hole is not zero-filled: it ends the load**, and every chunk after it is never read. | CONFIRMS that PRODOS must be dense, and explains the observation ($6200-$63FF not zero) | `// [C] ProDOS boot blocks (2.4.3 and the same bytes on every image checked) $08E3-$08FC — the loader walks the index and JMPs $2000 at the first $0000 entry: a sparse hole ends the load instead of reading as zeros, so PRODOS is written dense.` |
| src/DiskBuilder.cpp:348 | F | C | My own disassembly of the DOS 3.3 file manager INIT on `packaging/disks/DOS33-System-Master-680-0210-A.dsk` (master DOS, relocated by $8000), T$01 S$0D +$A0: `AD F9 35 49 FF 8D C1 33` (volume → VTOC+6), `A9 11 8D EB 33` (+$30), `A9 01 8D EC 33` (+$31), `A2 38 A9 00 9D BB 33 E8 D0 FA` (zero +$38..+$FF) | INIT writes only bytes $06, $30, $31 and the bitmap. Bytes $00-$05, $07-$2F and $32-$37 are **inherited from the VTOC buffer ($B3BB)**, that is, the last VTOC DOS read, normally the boot disk's. The System Master's byte $00 is $04, which is why INITed disks "commonly" show $04. | REFINES (explains the $04) | `// [C] DOS 3.3 INIT (System Master 680-0210-A, file manager; VTOC buffer $B3BB) writes only +$06, +$30, +$31 and zeroes +$38..+$FF: byte $00 is whatever the last VTOC read held — $04 on Apple's System Master, hence the $04 seen on INITed disks.` |
| src/DiskImage.cpp:1292 | D | B | WOZ 2.1 reference § FLUX Chunk (verified in raw HTML) | "If a WOZ file hasn't been created properly and a single track has valid entries in both the 'TMAP' and 'FLUX' maps, the 'FLUX' one should be used." | CONFIRMS | `// [B] WOZ 2.1 reference § FLUX Chunk — "a single track has valid entries in both the 'TMAP' and 'FLUX' maps, the 'FLUX' one should be used". [D] MAME as_dsk.cpp:381-390 @ mame0289 agrees.` |
| src/DiskImage.cpp:973 (mount on CRC mismatch) | D | B (supporting) | WOZ 2.1 reference § file header (verified) | "This is only provided to allow you to ensure file integrity and is not necessary to process the file." | CONFIRMS POM2's read-only mount over MAME's refusal | `// [B] WOZ 2.1 reference § header — the CRC "is only provided to allow you to ensure file integrity and is not necessary to process the file".` |
| src/Sony35Gcr.h:47 | D | B | Apple 699-0452-A 800K ERS (1986) format table, pdf p. 39 (OCR text layer); also SWIM Chip User's Reference (Apple, Jan 1988), pdf p. 6 (bitsavers `pdf/apple/disk/sony/SWIM_Chip_Users_Ref_198801.pdf`) | Tracks 0-15: 12 sectors, 16-31: 11, 32-47: 10, 48-63: 9, 64-79: 8. | CONFIRMS | `/// [B] Apple 699-0452-A 800K Double-Sided ERS (1986) format table and SWIM Chip User's Reference (1988) — 12/11/10/9/8 sectors in five 16-track zones.` |
| src/Sony35Gcr.h:166 | D | B | 699-0452-A pdf p. 39 | "block 0 is sector 0 on track 0 and block 1599 is sector 7 on track 79 of side 1 … interleaved with side 0 blocks in a cylinder fashion (blocks 0-11 will be on side 0, track 0, blocks 12-23 will be on side 1 track 0, etc)". | CONFIRMS (track, then head, then sector) | `/// [B] Apple 699-0452-A 800K ERS (1986) p. 39 — blocks run by cylinder: "blocks 0-11 … side 0, track 0, blocks 12-23 … side 1 track 0".` |
| src/Sony35Drive.cpp:97 (kRpm; comment cites MAME flopimg.cpp) | D | B | 699-0452-A § 2.16, pdf p. 15 | "Track 00 to track 15 : 394 RPM / 16-31 : 429 / 32-47 : 472 / 48-63 : 525 / 64-79 : 590", tolerance ±2.5 %. | CONFIRMS | `// [B] Apple 699-0452-A 800K Double-Sided ERS (1986) § 2.16 — 394/429/472/525/590 rpm by 16-track zone, ±2.5 %.` |
| src/Sony35Drive.cpp:1082 (tach, cites MAME) | D | B | 699-0452-A § 3.2.4.11, pdf p. 20; Inside Macintosh Hardware chapter (preliminary, 1985-02-11) p. 27 (archive.org `bitsavers_applemacInre198502_22173505`, OCR) | "/TACH … Number of pulse per rotation: 60"; "The TACH line produces 60 pulses for each rotation of the drive motor." | CONFIRMS (60 cycles = 120 inversions) | `// [B] Apple 699-0452-A § 3.2.4.11 and Inside Macintosh (1985) Hardware p. 27 — /TACH gives 60 pulses per rotation.` |
| src/Sony35Drive.cpp:402 | F | B (bound) | 699-0452-A § 2.3.3 c (pdf p. 7): "Speed group to speed group motor Setting Time 152 msec Max"; § 3.4.3.3 (pdf p. 27): /READY high "36ms max to move one track without speed block change : 152ms max … with speed block change"; § 3.4.8.2 (pdf p. 34) settling: 50 ms / 200 ms max | A real drive takes up to 152 ms (spec maximum) to settle on a new zone's speed, with /READY high meanwhile. POM2 changes speed instantly. | REFINES (an [A] tach capture would still give the actual figure) | `// [B] Apple 699-0452-A 800K ERS (1986) § 2.3.3c / § 3.4.3.3 — a zone change settles in ≤ 152 ms (≤ 36 ms for a step inside a zone), /READY high meanwhile; POM2 switches at once. [F] The real figure, settled by a tach capture.` |
| src/DiskIICard.cpp:2000 | F | B (drive side) | Apple drawing 050-0007-H, *Circuit Schematic Disk II Analog Board* (1978, rev H), bitsavers `pdf/apple/disk/5_inch/050-0007-H_Disk_II_Analog.tif` (page image) | Cable pin 20 W PROT and pin 16 RD DATA each come out of a 74LS125 (B4) whose /OE is the cable's /ENBL (pin 14). +12 for the motor is switched by Q1 from the same line. **With the drive disabled (motor off after the 556 coast), WRPROT and RDDATA are not driven: the cable lines float.** | REFINES. What the card then reads depends on the controller's input (050-0005), which I did not read. AppleWin #1433's "the latch holds" fits an undriven line. | `// [B] Apple 050-0007-H Disk II analog board (page image) — W PROT (pin 20) and RD DATA (pin 16) leave through 74LS125 gates enabled by /ENBL: with the drive off they float. What the card reads then: [F], 050-0005's input side.` |
| src/SmartPortBusDevice.h:104 | F | C (partial, lead) | Liron ROM (BMOW `disasm.asm` @ 31488767): $CCCF `LDA #$28` when the unit > the counted chain ($07F8+slot); $CD5C `LDA #$06` when the command exchange (JSR $CA67 → $CA8A, 3000 retries of $C800) fails. IIc TRM p. 230 lists $06 BusErr and $28 NoDrive. | The firmware has two errors for "nobody answers": $28 for a unit beyond the count and $06 for a failed exchange. POM2 answers $11 BADUNIT. **Not fully traced:** $CA67's failure path also reaches $CDED (bus reset, `JMP $0801`), so which code a silent in-count unit returns needs a step-through. | REFINES / possible CONTRADICTION (low confidence) | `/// [C] Liron ROM $CCCF / $CD5C — a unit past the chain count returns $28 NODRIVE; a failed exchange $06 BUSERR (path via $CA8A not fully traced).` |

---

## 2. Claims searched but not improved

| file:line | searched | result | what would settle it |
|---|---|---|---|
| src/WozBitTiming.h:29 [E] "the disk was sold, so it booted on the iron" | WOZ spec; woz-a-day | Nothing about that title's real-drive behaviour. | [A] the original disk, or a fresh Applesauce capture of it, booted on a Disk II. |
| src/SlinkyCard.cpp:56 (counter clear on RESET), :73 (DRAM fill) | Apple II Tech Notes, Memory Expansion Card #1 (local PDF p. 518-519) | TN says only that "RESET turn[s] off the Memory Expansion Card registers until an access to the $Cn00 space" (already cited). Nothing on the address counter or the DRAM's power-up pattern. | Gate-array documentation, or [A] a real card. |
| src/DiskIICard.cpp:1188 (MAME zeroes the IWM data register on entering read mode) | IWM spec rev 19 pp. 3, 4 (page image), 9 | The spec is silent. It says only that the shift register clears after a nibble is latched, and that the latch-mode bit gives "reliability in clearing the data register after a read" in async mode. | Stays [F]; [A] on a //c. |
| src/DiskIICard.cpp:46 (inner stop) | SA400 OEM manual (54102-2, 1978) pp. 1-12, my OCR: 35 tracks, 48 TPI, settling 10 ms, track-to-track 40 ms, straddle-erase head | No mechanical inner-stop figure. The SA400 is the ancestor, not Apple's own drive. | [A] a seek count on a Disk II. |
| src/DiskImage.h:363 (half-track write width) | SA400 OEM manual § 2.5: "single element … head with straddle erase elements to provide erased areas between data tracks" | Track width was not in the OCRed pages. | The SA390/Alps track width, then [A] a flux capture after a half-track write. |
| src/DiskImageWozFlux.cpp:707 (Disk II speed drift) | WOZ 2.1: "track lengths are inconsistent on a disk due to fluctuations in drive speed" | Qualitative only. | [A] index-to-index captures on a Disk II. |
| src/A2rFlux.h:30 | A2R 3.x spec (applesaucefdc.com/a2r/) | The spec defines SLVD ("solved … a perfect loop … no extra flux transitions") but gives **no algorithm**. So the [F]'s "not documented" is itself confirmed by [B]. | Compare against SLVD, as the comment says. |
| src/LironCard.h:166 (C800 latch clear on RESET) | liron.sch | Same schematic POM2 already cites (/RES → IC2). No second source found; bitsavers `pdf/apple/disk/sony/Liron/` holds board photos only (liron_t.jpg, liron_b.jpg). | The photos could support a trace; [A] continuity check. |
| src/CffaCard.cpp:163, :169 | — | No CFFA .jed found. A '373 data sheet has no power-up state (so "undefined" holds). | Read the fuse in the .jed, or a run-6 card. |
| src/AtaBlockDevice.cpp:68, AtaBlockDevice.h:123, SmartPortCard.cpp:806, ProDOSHardDiskCard.cpp:273, DiskIICard_Cycles.cpp:87/:176, WozRecover.cpp:279, DiskIICard.cpp:1228, DiskBuilder.cpp:390, BlockVolumeMap.cpp:94, FloppySoundDevice.h:447 | — | Policies, POM2's own margins, or a card pulled mid-command: no document can settle these. | As stated in each comment. |
| src/ProDOSDiskFs.cpp:58 ("32 MiB = 65 536 blocks common") | Local images | Observation only: of four 32 MB images here, A2DeskTop-GIST.hdv is 65 536 blocks with total_blocks 65 535; both Total Replay images and the A2FILECMD 2mg are 65 535 blocks. Both sizes exist. | — |
| src/Sony35Gcr.h:116/:129/:149 (interleave choices) | bitsavers `Mac_v_IIgs_sectors.pdf` (Apple memo, 1988-05-02) | It is about IIgs-vs-Mac sector timing at 2:1 (IIgs FCLK 7.159 vs Mac/UniDisk 7.8336 MHz; the IIgs adds 30 self-sync nybbles), not about which interleave ProDOS disks use. Of interest for cell timing, not for these [F]s. | Captures, as stated. |
| src/DiskIICard.h:1161 [F] (the //c's empty-drive sense) | IWM spec (bit 7 = SENSE input level only) | Chip side only. | [A] on a //c. |
| src/SessionMedia.cpp:365/780/1115/1179/1266 | not searched | Host-OS automounter (macOS/Linux), outside the storage hardware domain. | Apple's open-source `automount`, or the test the comments name. |

---

## 3. Documents worth keeping

- **Apple IIc Technical Reference, 2nd ed. (1987)** — archive.org `AppleIIcTechnicalReference2ndEd` (djvu OCR text, 951 KB; PDF 28 MB). Covers: disk port pinouts (Tables 11-33/11-34 p. 378-379); IWM pins (Table 11-14 p. 325-326); MIG pins incl. IWMRES* (Table 11-15 p. 327-328); SmartPort calls, unit numbering (p. 209-210), Init (p. 230), error codes; reset chapter 3.
- **IWM Specification rev 19 (1982-09-24)** — https://www.brutaldeluxe.fr/documentation/iwm/apple2_IWM_Spec_Rev19_1982.pdf (scan with no text layer; my tesseract OCR is at `downloads/storage/iwmspec/ocr.txt`, page images `pg-NN.png`). Covers: state/mode/status/handshake registers, /RESET, timer, data separator windows, port mode.
- **Apple 699-0452-A 800K Double-Sided Drive ERS (Sep 1986)** and **699-0321 (Aug 1985)** — https://bitsavers.org/pdf/apple/disk/sony/MP-F51_specs/ (OCR text layer). Covers: RPM per zone, TACH, READY timing, step and zone-change times, motor start, power-save, chucking, sector/block layout, pinout. Also in that directory: the drive schematics (`MP-F51W*_Schematic.tif`).
- **SWIM Chip User's Reference (Jan 1988)** — bitsavers `pdf/apple/disk/sony/SWIM_Chip_Users_Ref_198801.pdf` (text layer). Covers: GCR zone table, IWM-compatible registers, MFM.
- **bitsavers `pdf/apple/disk/sony/`** — also `Apple_3.5_Drive_Schematic.pdf`, `IWM_undoco_features.pdf`, `Software_control_of_IWM.pdf`, `699-0285-A_400K_Disk_Dec84.pdf` (already cited by POM2), `Mac_v_IIgs_sectors.pdf`, `Liron/` (photos only). `Apple_drive_command_and_status_codes.pdf` is a 2021 third-party compilation from SWIM3 driver source, not Apple's (grade D/C at most).
- **Disk II analog board schematic 050-0007-H** — https://bitsavers.org/pdf/apple/disk/5_inch/050-0007-H_Disk_II_Analog.tif (6233×4032). Covers: the drive-side cable interface: enable-gated WPROT/RDDATA, MC3470, stepper drivers (ULN2003), motor switch. The same directory has DuoDisk and UniDisk 5.25 analog boards.
- **Inside Macintosh, Hardware chapter (preliminary, 1985-02-11)** — archive.org `bitsavers_applemacInre198502_22173505`. Covers: Sony drive registers (DIRTN, STEP ≈ 12 ms, TK0, TACH 60/rev, EJECT LSTRB ≥ 0.5 s).
- **Apple II Reference Manual 1978 ("Red Book")** — archive.org `Apple_II_Redbook` (djvu text). Covers: the original Monitor listing.
- **Apple II Technical Notes (Developer CD, March 1993)** — already in the repo, `docs/Apple 2 Tech Notes 1993 03.pdf` (text layer). Covers: ProDOS 8 TN #25 (p. 674-675), Memory Expansion Card TN #1 (p. 518-519), SmartPort and UniDisk TNs.
- **BMOW fpga-disk-controller @ 31488767** — github.com/steve-chamberlin/fpga-disk-controller: `disasm.asm` (Liron ROM), `eagle/Liron - original/liron.sch` (traced schematic, nets readable as XML), `disk-II-boot-process.txt`.
- **ProDOS 8 v2.0.3 kernel source (disassembly-derived)** — github.com/A2osX/A2osX @ f3fe66f7, `ProDOS.203/`. The Apple-2-SW/ProDOS8 mirror on git.applefritter.com did not answer.
- **DAN ][ firmware** — github.com/profdc9/Apple2Card @ 33763723 and github.com/ThorstenBr/Apple2Card @ 28e95956, `Apple2Arduino/Apple2Arduino.ino`.
- **Shugart SA400 OEM manual (54102-2, Sep 1978)** — bitsavers `pdf/shugart/SA400/` (scan; OCR pp. 1-12 at `downloads/storage/sa400/o.txt`).
- WOZ 2.1 / MOOF / A2R 3 references on applesaucefdc.com (already used by POM2).

## Notes on method

- OCR caveats:
  - The IWM spec, Red Book and IIc TRM readings went through OCR. The IWM
    page-4 passage was checked on the page image.
  - The IWM /RESET pin text on spec p. 5 is badly OCRed ("places all IWM
    [outputs in their in]active state, and … the modes to their defaults");
    the IIc TRM Table 11-14 gives the clean wording.
  - The 800K ERS figures come from the PDF's embedded OCR layer. Values were
    cross-checked within the document (the § 2.16 RPM list matches the format
    table, and § 2.3.3c's 152 ms matches § 3.4.3.3's T2).
- The disassemblies (ProDOS boot blocks, DOS 3.3 INIT, the old-Monitor bytes)
  are mine (da65 plus a hand trace), on files inside the repo or its ROM
  folder. Nothing downloaded was executed.
