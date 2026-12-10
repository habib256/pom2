# adtcassette — applied (2026-12-10)

Report: docs/audits/sources-research-2026-12-10/adtcassette_report.md. I checked each source again myself: the ROM bytes in roms/apple2p.rom ($FCC9-$FD0B, $FEC4-$FF2C), the packaged adtproaud.raw (AUD_BUFFER = $22EA, RDBIT_NO_TIMEOUT at $22C5), the ADTPro client sources, and protocolwide/bootstrap/bootstrapaudio.apt fetched at `v_2_1_0` (= 31227fe4, confirmed with gh) and at 3580637b. I also read messagesOrig.properties:147 @ v_2_1_0, the SSC manual OCR (p. 48 pull-ups, Table 2-5, $CAF7-$CAFE), the IIc TRM OCR, the Ref. Manual 1979 OCR, the Gayler transcription, Windows-driver-samples modmflow.c and the QEMU docs.

## Behaviour change (1)

- **src/CassetteRecords.cpp:39** `kBitPairMaxUs` changed from 750 µs to `812.0 / 1.022727` (794 µs). This is the Monitor's own 0/1 boundary.
  - [C] Monitor ROM $FCFD-$FD04: RDBIT takes 13 cycles per sample, because its taken BPL crosses a page.
  - RDBYTE `LDY #$3A` / `CPY #$80`: a detected full cycle of 52 + 13·N cycles reads as 1 from N = 59. So 806 cycles reads 0 and 819 reads 1.
  - [B] Gayler (transcription): "every 12.8 microseconds".
  - Old effect: a full cycle of 0.75-0.79 ms read as 1 in the decoder and as 0 on the machine. The decoder's stated purpose is to read tapes "the way the Monitor's READ routine reads it", for the libretro core's command choice, so it now uses the ROM's boundary.
  - Pinned by the new `testRomBitBoundary` in tests/cassette_records_test.cpp. Cycles of 0.77 ms must read 0 and cycles of 0.83 ms must read 1.
  - Negative control: a copy built with 750 µs fails that check (verified, then deleted).
  - There are no real tapes in the test media: tools/test_media.sha256 has no .aci, .wav or cassette entry. The synthetic tapes in the tests are nominal (0.5 ms and 1.0 ms cycles) or jittered by up to ±15 % (a 1 bit at its shortest is 0.85 ms), so all of them still pass.
  - Nothing French Touch or DIX does is affected: the emulated machine runs the real ROM.

## Citation and comment changes (about 45)

- **CassetteRecords.cpp:12-18** [B]/[C]: verified. Added Gayler pp. 93-96 (transcription), the 1979 listing (OCR), and the cycle counts 652 / 195+250 / 253+250 / 503+500.
- **CassetteRecords.cpp:21-38**: [F] "11-cycle loop, 0.65-0.7 ms" was **wrong** → [C]+[B], 13 cycles and ~0.79-0.80 ms. `kShortMaxUs` is still documented as [F] POM2's own; the ROM's sync limit is ~487 µs.
- **CassetteDevice.cpp:161-171** (Schmitt band), [F] + context:
  - [B] Gayler: ~100 mV of hysteresis, minimum input ~1 V p-p.
  - [B] Ref. Manual (OCR): 12 kΩ, 1 V p-p.
  - [F] Applefritter node/32657 #6/#7/#11: recorded as a forum poster's readings, **attribution unverified**. It is not graded A.
- **AdtAudioCodec.h**:
  - The client's `aud_send`/`aud_receive` = ROM WRITE/HEADR: now [C] audproto.asm:688-705 and :760-779 @ v_2_1_0.
  - The listing quote was [B] "quoted from memory" → [B] read from the OCR, with the listing's own words.
  - Checksum prose vs the ROM, [C]: the manual's "partial sum" is loose; the ROM XORs.
  - Sync limits, [C], **numbers corrected**:
    - ROM: ~430 µs → ~487 µs (~497 cycles).
    - Client: ~320 µs → ~347 µs (~354 cycles; 20-cycle loop, no page crossing in the 2.1.0 binary).
  - `kPacketLeaderCycles`: was [D] "waits 2 units, ~0.33 s" → [D] + [C] full HEADR analysis:
    - X = $22, carry random.
    - Carry set: 546 long halves, 0.348 s NTSC / 0.351 s PAL.
    - Carry clear: 34 short + 256 long halves, 0.18 s.
    - Worst-case leader left: ~37 ms (~57 halves); ADTPro's own server leaves ~28 ms.
    - [F] Kept: whether that is enough on a real line.
  - `kBootstrapLeaderCycles`: 21 or 22 units, 3.5-3.7 s.
  - `kTailHalf`, [F] + [C]: the client's end-of-packet window is ~6.7 ms (TIMEY 255 × 27 cycles).
  - `kQuiet`, [F] + [C] context.
  - `kMinLeader`, [F] + [C]: the Apple's own leader is at least 256 long halves; its short-first form resets the count.
  - `kFloor`, [F] + [B]: the Apple's output is 32 mV p-p (Gayler) / 25 mV into 100 Ω (Ref. Manual).
- **AdtAudioCodec.cpp:176**, [F] + [C]: 750 µs is POM2's midpoint. The ROM's boundary is ~812 cycles and the client's ~752 cycles (audproto.asm:790 `ldy #$19`, 27-cycle RDBIT).
- **AdtAudioLink.h**:
  - Volume: [D]/[F] → [B] bootstrapaudio.apt:99 @ v_2_1_0 ("50% of maximum") + [B] Ref. Manual 1 V p-p; 0.8 stays [F].
  - `kTurnaroundSeconds`, [F] + [C]: the client waits with no time limit (audproto.asm:763, 815-828).
- **AdtAudioBootstrap.h:11**, new protective [B]:
  - 2003G = messagesOrig.properties:147 @ v_2_1_0 (since 8a57376c) and bootstrapaudio.apt:182 @ 3580637b.
  - The 2.1.0 tag's page says 2000G, which is stale: PD.raw has three entry points, `4C 8E 20 / 4C 8B 20 / 4C 88 20`.
- **AdtAutoStart.h:27**: [D] "bootstrap pages @ 2.1.0" → [B] with exact pins (bootstrap.apt:69-81 @ v_2_1_0; bootstrapaudio.apt:129-215 @ 3580637b). This fixes C4.
- **AdtAutoStart.cpp:47**: [D] → [B] bootstrap.apt:69-81 @ v_2_1_0 + [B] IIc TRM ch. 8 (OCR).
- **AdtAutoStart.cpp:65**: [D] → [B].
- **AdtProServer_Apple.cpp**:
  - :263 and :375: [D] → [B].
  - The two "//c port 1 = Ctrl-I" comments: [E] → [B] IIc TRM ch. 7-8 (OCR).
- **AdtProServer_ImGui.h:243-246** `sscBaudCode`: [E] → [B] SSC manual p. 15 Table 2-5 (OCR; the page image was checked by the research). [F] kept for the //c's own table, which is garbled in the OCR.
- **AdtServer.h:27-30** (DSR/DCD/CTS): [D] overstatement **corrected** → [B] SSC manual p. 48, 15 kΩ pull-ups, + [C] firmware $CAF7-$CAFE. An unwired line reads as asserted; only a cable carrying the host's lowered DTR/RTS stops the card. The action (raise DTR/RTS) is unchanged.
- **AdtServer.h:99**: [D] → [B] bootstrap.apt:73, :232.
- **AdtServer.cpp:128**, [F] + [C]: Windows-driver-samples modmflow.c:244-247 and :359-361 @ bc620750. Vendor USB drivers stay [F].
- **AdtEngine.cpp**, each now [D] + [B]/[C] with v_2_1_0 line pins:
  - CRC (crc.asm:24-72, serproto.asm:544-545).
  - RLE (SENDWIDE :542-600, RW1/RW2 :494-512, protocolwide.apt:558-572).
  - Query rc (protocolwide.apt:112-118, QUERYFNREPLY :166-177).
  - NAK policy: [F] + [C] SENDBLKS :423-444, no client cap.
  - Envelope check (protocolwide.apt:457, FNREQUEST :188-232).
  - Payload check (:460-461).
  - $01 page/line form (conio.asm:318-330).
  - Home (protocolwide.apt:605-614, HOMEREQUEST :38-50).
  - CD rc (:100-104).
  - DIR (DIRREQUEST :57-88).
  - Speediboot: grub2main.asm:69-160, 240-243, + a **protective note**: protocolwide.apt:338-423's single-byte form is stale.
  - Stray-ACK Home: **protective note**: the client sends $19 (serproto.asm:47); protocolwide.apt:613's "$18" is wrong.
  - Put flow (protocolwide.apt:154-197, :190-191; PUTACKBLK :265-291).
  - Send flow (protocolwide.apt:136-148).
- **AdtEngine.h**:
  - 40-block buffer: [D] + [C] sr.asm:171-178, :407, prodosvars.asm:45.
  - Loader pacing: [D] + [B] bootstrap.apt:232 ("150ms pacing"), so POM2's 250/500 ms is conservative.
- **AdtGuestUdpBackend.h:37**: the comment was **wrong** ("libslirp's .4 is its SMB alias"). It now says the .4 SMB server is QEMU's `-netdev user,smb=` feature, not libslirp's. Added [B] QEMU docs (host .2, dns .3, DHCP .15-.31). .65 stays [F] POM2's choice.
- **DEV.md § Cassette**: the stale, unsourced "`RDBIT`'s 720-2244 window" (from the 11-cycle assumption) → [C] RD2's long-half window, ~497-2162 cycles. One line added on the decoder's new 0/1 boundary.
- **docs/adt_server_plan.md**:
  - § 2 Speediboot: [D] → [B] bootstrap.apt:69-81 @ v_2_1_0.
  - § Cassette bare metal: [D] → [B], + the 2000G/2003G note.
  - A new "packet leader's margin" bullet under the open items.

## Items NOT changed

### Needs the owner's decision
1. **Packet leader length (`kPacketLeaderCycles = 300`).** It is enough on paper: the worst case (carry set, PAL) leaves ~37 ms (~57 half-cycles), more than ADTPro's own server's ~28 ms. But the margin depends on the client binary's layout: X = the high byte of AUD_BUFFER.
   - With 300 cycles it holds only while that byte is ≤ ~$58. $22 in 2.1.0 is fine. X = $60 or above would fail.
   - **Applied on the owner's word (2026-12-10):** 400 cycles (0.52 s, +0.13 s per packet). That covers every possible X ((255 + 512) × 652 cycles = 0.50 s) and costs nothing else, because the client simply sits in its sync search.
   - Source: [C] ROM HEADR $FCC9-$FCD3 + audproto.asm:763-766 @ v_2_1_0 + AUD_BUFFER = $22EA in the 2.1.0 adtproaud.raw.
2. **The Applefritter measurement** (node/32657, posts #6/#7/#11, May 2022): kept **[F]**, the machine the readings were taken on not confirmed; not graded A.

### Needs a real-hardware measurement
- Whether a 37 ms leader margin holds on a real line (a real Apple II receiving packets with the carry set).
- The tail (2.5 ms) on an AC-coupled line.
- The volume (0.8): the p-p voltage at the Apple's TAPE IN.
- The slicer's hysteresis, floor and 30 Hz high-pass: captures of a real Apple's cassette OUT.
- Win32 USB adapters' DTR/RTS across SetCommState: a line monitor on FTDI and Prolific adapters.
- `CassetteDevice`'s ~17 k/s hiss figure.
- AdtAutoStart's 1 s and 8 s margins.

### Confidence too low or source not good enough
- Gayler page numbers: the transcription only gives "pp. 93-96" for the whole section. The report's p. 94/95/96 split cannot be checked from it, so I cited pp. 93-96 everywhere. A scan of the book would settle it.
- The //c's nB code table: the IIc TRM OCR is garbled, so it stays [F]. Settled by that page's image.
- `kShortMaxUs` (375 µs) differs from the ROM's sync limit (~487 µs). It is left as POM2's [F] split, because changing it would move the header/data segmentation of the decoder, which the report did not ask for.

### Outside my files (for the coordinator)
- **DEV.md:11221** (Super Serial Card section, not mine) gives the firmware's `status & $70 == $10` wait as "`$CAF5`". In the SSC manual listing, `LDA STREG,Y` sits at $CAF7, with `AND #$70` at $CAFA, `CMP #$10` at $CAFC and `RTS` at $CAFE (OCR p. 43 shows `CAFE:60 RTS`). $CAF5 may be the routine's entry. Whoever owns the SSC section should check the page image and write $CAF7-$CAFE if that is the instruction meant.

## Tests run
- Built (lock held; `--parallel 2`): test_cassette_records, test_adt_audio_codec, test_adt_engine, test_adt_server, test_cassette_hostile, test_cassette_wav_tail, test_cassette_stream_rate, test_adt_cassette, test_adt_audio, test_adt_speediboot.
- ctest: cassette_records, adt_audio_codec, adt_engine, adt_server, cassette_hostile, cassette_wav_tail, cassette_stream_rate, adt_cassette (16 s), adt_audio, adt_speediboot — **10/10 passed**.
- Negative control: cassette_records against the old 750 µs boundary fails at the new check (expected).
- Not run: pom2_libretro_* (it needs the whole libretro module rebuilt). Its Applesoft tape is nominal (0.5 ms and 1.0 ms cycles), so the boundary change cannot affect it.

## Guards
- `tools/check_file_sizes.sh`: none of my files is over budget. It FAILs on DiskImage.cpp, ImageWriter.cpp, ProDOSVolume.cpp and Scc8530Device.cpp (other agents' files; Scc8530Device.cpp showed 824 920 lines, probably mid-edit by another agent).
- `tools/check_includes.sh`: clean.
- `tools/check_doc_refs.sh`: passed (0 errors).
- Headers touched (comments only): AdtAudioCodec.h, AdtAudioLink.h, AdtAudioBootstrap.h, AdtAutoStart.h, AdtEngine.h, AdtServer.h, AdtProServer_ImGui.h, AdtGuestUdpBackend.h. None is widely included outside src/adtpro.
