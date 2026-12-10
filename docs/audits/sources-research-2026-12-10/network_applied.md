# Network domain — what was applied (2026-12-10)

Report: docs/audits/sources-research-2026-12-10/network_report.md.
I re-read every source passage I cite from the downloaded text: the Liron
disasm.asm, the IIgs Firmware Reference OCR, CS8900A DS271F2, W5100 v1.2.8,
fujinet-firmware a42569f and 8fde0c2c, libslirp v4.9.6 and FujiNet's TNFSlib.

## Behaviour change (1)

**FujiNet relay: unit 0 is answered as the SmartPort controller firmware answers it** (report C1).
- `src/FujiNetCard.cpp` (dispatch, new block just before the "unit the peer does not hold"
  check, ~:497-530). Unit 0 is now always answered locally, whatever the peer's state:
  - INIT gives $00.
  - STATUS code $00 gives the device count (unchanged). Any other code gives $21 BADCTL.
  - CONTROL code $00/$01 gives $1F NOINT. Any other code gives $21.
  - Every other standard call gives $11 BADUNIT. A command past $09 gives $01.
- What it did before: $28 for everything except the device count once the chain was known,
  and before that it forwarded the call to the peer.
- The old `deviceCountCall` exception and the dead unit-0 test in the STATUS case are gone.
- `src/FujiNetLink.h`: new `SpError` constants `kSpBadUnit` ($11), `kSpNoInterrupt` ($1F)
  and `kSpBadCtl` ($21). **This header is included by the FujiNet targets** (the card, the
  link, the runtime and the tests).
- Sources:
  - [C] Liron ROM, BMOW steve-chamberlin/fpga-disk-controller `disasm.asm` @ 3148876,
    .LCC62-.LCCCB. I re-read it.
  - [B] Apple IIGS Firmware Reference ch. 7 p. 117 ("Only Status, Init, and Control calls
    may be made to unit zero") and the error table p. 155, both OCR. I re-read them.
- The answers are the same as SmartPortCard's (`SmartPortCard.cpp:1544-1547, :1676`).
- Not mirrored: the Liron's $04 BADPCNT check of the caller's parameter count on unit 0.
  It is kept as [F] in the comment, see below.
- DIX and the corpus are unaffected: no French Touch title uses the FujiNet card.
- Test: `tests/fujinet_card_smoke_test.cpp`.
  - New `testUnitZeroAnswersAsTheFirmware`. It covers every command on unit 0, run once
    with no peer and once with a known chain. It asserts nothing reaches the peer and the
    link makes no calls.
  - `testUnitPastTheChainIsAnsweredLocally`: CONTROL unit 0 code 0 now expects $1F
    instead of $28.
- ctest `fujinet_card`: Passed. `sp_over_slip_link`: Passed.
- DEV.md § FujiNet, "What the card answers itself": rewritten for unit 0 and for the $28
  past the chain (now [C]+[B]). It also records the AppleWin fork's $01 [D], so nobody
  "aligns" on it (C2).

## Citation / comment changes (about 35 sites)

FujiNet:
- `FujiNetLink.h` kSpMaxPayload: the "767 is the SmartPort limit" claim goes F -> **B**
  (IIgs FW Ref pp. 132, 135-136, 161-162, OCR). The firmware `MAX_DATA_LEN` goes D -> **C**,
  with the 8fde0c2c pin added.
- `FujiNetLink.h`:
  - parameter-count spec citation (wiki @ 21268d5): D -> **B**, with "unchanged at wiki HEAD 3d5685a".
  - network.cpp: D -> C.
  - kSpEndOfChain handle_init: D -> C.
  - SpDeviceType iwm.h: D -> C.
  - isPrinter printer.cpp: D -> C, with "still at 8fde0c2c :41-42".
  - isModem modem.cpp: D -> C.
- `FujiNetLink.h` SpError: the error-table citation is new ([B] IIgs FW Ref p. 155, OCR).
- `FujiNetCard.cpp`:
  - unit past the chain $28: F -> **C**+**B** (Liron .LCCCF; IIgs p. 155). The fork's $01 is recorded as D.
  - the "no reply for an unknown bus ID" citation: D -> C, plus master 8fde0c2c :624-641.
  - modem.cpp:633: D -> C.
  - INIT handle_init: D -> C, plus 8fde0c2c.
  - printer CONTROL $21: now [C] printer.cpp:141-160 + iwm.cpp:255-289 @ a42569f, and
    iwm.cpp:327-356 @ 8fde0c2c. It notes that the abort belongs to the go-desktop build.
    The [F] on the abort's mechanism is kept.
- `FujiNetCard.h`:
  - devrelay README: D -> C.
  - the protocol spec is now graded **[B]** (wiki @ 21268d5, unchanged at HEAD 3d5685a).
  - the firmware is added as a [C] source.
  - printer.cpp: D -> C.
  - The AppleWin fork stays [D].
- `SpOverSlipLink.h`:
  - wiki: now [B] with the HEAD note.
  - fujinet-firmware devrelay: D -> C, plus 8fde0c2c.
  - fuji.cpp chain list: D -> C.
- `SpOverSlipLink.cpp`:
  - handle_init :274: D -> C, plus 8fde0c2c.
  - FUJINET_DISK name :775: D -> C.
  - Request.cpp :873: the AppleWin fork stays D. The firmware line is split out as C
    (:48-50 @ 8fde0c2c).
  - live-run answers :976: D -> C.
  - printer $21 :991: given a [C] citation. The [F] on the mechanism is kept.

Uthernet I (CS8900A), `Cs8900aDevice.cpp` lineStatus comment:
- LinkOK delay: F -> **B** for the timings (DS271F2 § 3.11.4 p. 38, § 7.4 tLN4-tLN6 p. 118,
  § 5.8 p. 105). The comment records the data sheet's self-contradiction (25 vs 50 ms, C4);
  the old comment's "50 ms" becomes 50-150 ms. That both edges are immediate in POM2 stays [F].
- CRS: now quantified, [B] § 3.10.2 p. 35 / § 4.4.17 p. 63. That POM2 leaves it at 0 stays [F].
- LinkOK = 0 with AUIonly: F -> **B (inferred)** (§ 3.10.4.2 p. 36 + Fig. 13).
- 10BT/AUI bits with the cable out (C3): **comment only**. Both readings are written down,
  with how to settle it: a LineST read on a real Uthernet with the cable out after
  LineCTL = $00D3 (measurement disk § 1). No behaviour change.

Uthernet II (W5100):
- `W5100Device.cpp`:
  - setSocketStatus RX headers: was an ungraded AppleWin citation; now **[B]** v1.2.8
    §§ 5.2.2-5.2.4 pp. 52, 58-59 + [D] AppleWin @ d3c98bae.
  - buffer geometry: **[B]** RMSR/TMSR p. 24 + [D].
  - the partial-fit floorPow2: graded **[F]** (C5), with a way to settle it (RMSR = $0C on a real card).
  - MACRAW receive: [B] § 5.2.4 p. 59.
  - IPRAW receive: [B] § 5.2.3 p. 58.
  - readValueAt: [B] MR p. 20 + § 6.2 pp. 60-61. The report said p. 60; the IDM table and
    the AI text are on p. 61, checked against the page footers.
  - autoIncrement: [B] MR AI p. 20 + § 6.2 p. 61.
  - The floorPow2 comment was shortened to stay under the file-size budget.
- `W5100Device.h` Socket::headerSize: [B] + [D].
- `SessionCardsNet.cpp`:
  - the idle-socket cable pull: **[B]** W5100 v1.2.8 RTR p. 23 / RCR p. 24, and "no
    link-status register, only the LINKLED pin" (p. 11). The outcome stays [F].
  - RSR after a TIMEOUT: the weak counter-reading is added ([B] Sn_SR p. 30, "all resources
    … released"). It stays [F].

Network backends / TNFS:
- `SlirpNetworkBackend.cpp` martian filter: D -> **C** (libslirp v4.9.6, the library POM2
  links), plus the `#ifdef IN_EXPERIMENTAL/IN_CLASSE/IN_BADCLASS` caveat (C6).
- `BuiltinNatBackend.cpp` kGatewayMac 52:55: D -> **C** (libslirp v4.9.6 slirp.c:83, :1254).
- `TnfsClient.h` EAGAIN cap and min-retry cap: they stay [F]. Each now has the [C] precedent
  from FujiNet's own client:
  - `TNFS_MAX_BACKOFF_DELAY 3000` within 8 retries (tnfslibMountInfo.h:12-15, tnfslib.cpp:1600-1611 @ 8fde0c2c).
  - no cap on the MOUNT min-retry (tnfslib.cpp:1477-1499).
  - The report had these two line ranges swapped. I read both and corrected them.

DEV.md:
- § FujiNet: the paragraph above.
- § Network backends:
  - libslirp martian citation D -> C, plus the #ifdef caveat.
  - The `52:55` MAC citation now points at slirp.c:83 / :1254. Before, it pointed at
    `arp_table.c`.
- § Uthernet II: the RX-header table is now cited [B] (W5100 v1.2.8).

## NOT changed, and why

Needs the owner's decision:
- The Liron's **$04 BADPCNT** check on unit 0 (parameter count against table .LCDE3, checked
  before $11) is not mirrored in FujiNetCard. SmartPortCard does it. Mirroring it here could
  refuse fujinet-lib's count-4 "network unit" STATUS form if it ever addresses unit 0. To
  settle it, read fujinet-lib `sp_init`/`sp_find_device`. Recorded as [F] in the code and in DEV.md.
- TNFS caps (R15): POM2's 5000 ms EAGAIN back-off is looser than FujiNet's 3000. Aligning it
  is a design choice, not a hardware fact.

Needs a real-hardware measurement (kept [F], with how to settle each):
- CS8900A LineST 10BT/AUI bits with the cable out (C3).
- The IA kept across a reset (UthernetCard / Cs8900aDevice:319). Already F with a settle;
  nothing new.
- W5100 partial over-allocation (C5).
- LISTEN on a socket that is not INIT (W5100Device.cpp:700).
- RSR after a TIMEOUT close.
- An idle socket on a cable pull.
- The FujiNet link going down, as the Apple II side sees it.

Confidence too low / nothing to raise:
- SlirpNetworkBackend.cpp:262 (`sotranslate_out4`, 4.3.0): not re-fetched by the report.
- The Casso design citations stay D.
- UthernetIICard.cpp:95 AppleWin CtrlReset: already overruled by [B].
- FujiNetCard.cpp:265 `.byte $f7` from the fork's ROM: stays D.
- FujiNetCard.cpp:1121, the fork's handle_prodos_status: stays D.

Outside my files: nothing needed.

## Tests and guards
- Built `test_fujinet_card` and `test_sp_over_slip_link` (lock held for the build only).
- ctest `fujinet_card` Passed (the new case prints "unit 0 answers as the Liron firmware").
  `sp_over_slip_link` Passed.
- Comment-only targets: see the build/run result appended below.
- `check_file_sizes.sh`:
  - W5100Device.cpp went to +14 over its ceiling with the citations. I shortened comments
    back under the ceiling.
  - None of my files fail.
  - Failures in other agents' files: DiskImage, ImageWriter, M6502, Memory, Scc8530Device,
    TMS9918.
- `check_includes.sh`: clean.
- `check_doc_refs.sh`: passed.
- Second build: test_uthernet_cs8900, test_uthernet2_w5100, test_w5100_udp_recv, test_tnfs_client,
  test_builtin_nat, test_slirp_loopback_fence, test_session_cards_net — rc=0. ctest
  uthernet_cs8900_smoke, uthernet2_w5100_smoke, w5100_udp_recv, tnfs_client, builtin_nat,
  slirp_loopback_fence, session_cards_net: 7/7 Passed.
