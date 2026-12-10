# Network domain: evidence that can raise POM2's F / E / D claims

Researched 2026-12-10. Scope: Uthernet I (CS8900A), Uthernet II (W5100), FujiNet
(SP-over-SLIP, TNFS), and the built-in NAT / libslirp where it models behaviour you can observe.
Input: `research/network.txt` (21 F/E claims, 37 D claims).

All downloads are under
`(local download folder) network/`, one
folder per source. Nothing was executed from them. Text came from `pdftotext`
(digital PDFs, not OCR) unless marked **OCR**. Page numbers are the printed page
numbers. I checked them against the footer of each page.

Verified means I read the passage myself. Inferred means I reasoned from a passage that does
not state the point outright. Each row says which.

---

## 1. Contradictions (read these first)

### C1. FujiNet relay: calls to **unit 0**: POM2 answers $28, Apple's SmartPort firmware answers differently. Confidence: high on the firmware reading, medium on whether it should apply.

- **What POM2 does** (`src/FujiNetCard.cpp:511-515`). Once the chain is known, every call to unit 0
  gets `kSpNoDevice` ($28). The one exception is the device-count STATUS (code $00). This includes
  **INIT to unit 0**, which is decided at line 511, before the `kSpInit` case at :694.
- **What the firmware does.** [C] Liron (UniDisk 3.5 interface card) ROM disassembly, BMOW
  `steve-chamberlin/fpga-disk-controller` `disasm.asm` @ 3148876 (lines 1050-1140,
  labels LCC3C…LCCCF). CLAUDE.md says the //c 32 KB ROM's `$C500` page is the
  Liron's, byte for byte. The firmware copies the parameter list to `$42+Y`, so `$43` is the unit and `$46` the
  status/control code. If unit = 0:
  - STATUS code $00: returns the device count. Any other code: `LDA #$21` (BADCTL).
  - CONTROL: code $00 or $01 gives `$1F` (NOINT); any other code gives `$21`.
  - **INIT: `CPX #$05` → `JSR LCDED` (re-initialises the bus) → A = $00**.
  - every other command gives **`$11` (BADUNIT)**.
- [B] *Apple IIGS Firmware Reference* (Addison-Wesley 1987), ch. 7, p. 117,
  "SmartPort assignment of unit numbers" (**OCR**, archive.org djvu text): "Calls that
  allow you to reference the SmartPort itself use a unit number of zero. Only
  Status, Init, and Control calls may be made to unit zero." The error table on
  p. 155 (**OCR**): "$11 BADUNIT An invalid unit number was given", "$28 NODRIVE
  … device is not connected", "$1F NOINT Interrupt devices are not supported",
  "$21 BADCTL The control or status code is not supported by the device".
- **Impact.** Small. A guest that issues INIT to unit 0 sees $28 where the Apple firmware
  returns $00. A guest that reads a non-zero status code from unit 0 sees $28 where it would see $21.
  Units *past the end of the chain* are correct: see row R2.
- **Caveat.** POM2's FujiNet card is a relay with a synthetic ROM, not a Liron. The
  Liron/IIgs firmware is the contract SmartPort software is written against, which is why it applies.
- **Suggested line:**
  `// [C] Liron ROM (BMOW fpga-disk-controller disasm.asm @ 3148876, LCC92-LCCCB) — unit 0: INIT → $00, STATUS code≠0 → $21, CONTROL → $1F/$21, other → $11 BADUNIT; [B] IIgs Firmware Reference ch. 7 p. 117 (OCR) — only Status, Init and Control may go to unit 0.`

### C2. AppleWin's FujiNet fork answers **$01** for a unit it has no connection for. POM2's $28 is the better reading.
[D] FujiNetWIFI/AppleWin @ 67a5056 `source/SmartPortOverSlip.cpp:118-125`:
`find_connection_with_device(unit_number)` returns null → `regs.a = 1`.
The C-grade firmware (C1) and the B-grade manual both give $28 NODRIVE for a unit past
the chain. Record this so that nobody "aligns" POM2 on the fork later. Confidence: high.

### C3. CS8900A LineST: the **10BT / AUI bits** when no link is present may not match the chip. Confidence: medium-low.
- POM2 (`Cs8900aDevice.cpp:852-860`): with the cable out, it returns `$0014` only (10BT = 0, AUI = 0).
  With AUIonly set, it returns `AUI` and nothing else.
- [B] CS8900A data sheet DS271F2 (Cirrus Logic, Jan 2004; bitsavers
  `CS8900A-ds_200401.pdf`):
  - § 4.4.17, p. 63: "10BT If set, the CS8900A is using the 10BASE-T interface",
    "AUI If set, the CS8900A is using the AUI".
  - § 3.10.4.3 Auto-Select, p. 36: "If valid packets and link pulses are not
    detected, the CS8900A selects the AUI."
- **Reading 1:** with LineCTL AutoAUI/10BT = 1 and no link, a real chip would report
  **AUI = 1**. In 10BASE-T-only mode with the cable out it would still be "using" 10BASE-T,
  so **10BT = 1**.
- **Reading 2:** LineST's reset value is `0000 0000 0001 0100`. That is 10BT = 0 under the
  10BASE-T-only reset configuration, so these bits may only become valid once SerRxON/SerTxON is set.
- **Settled by:** a LineST read on a real Uthernet with the cable out, after the driver sets
  LineCTL (IP65 writes `$00D3`). The read should be added to the measurement disk's § 1.

### C4. CS8900A data sheet contradicts itself on the link-loss time, and POM2's comment quotes one end of the range.
POM2 (`Cs8900aDevice.cpp:848`) says a real chip "drops it 50 ms after it goes out". Three statements in the same data sheet:
- § 4.4.17 p. 63: "… for at least 50 ms".
- § 3.11.4 p. 38: "Link-Loss timer finishes (between 25 and 150 ms)".
- § 7.4 Switching Characteristics, "10BASE-T Link Integrity" table, p. 118:
  **tLN6 "Last Receive Activity to Link Fail (Link Loss Timer)" min 50, max 150 ms**.
  The same table gives tLN5 "Maximum Received Link Pulse Separation" as 25-150 ms.

The 25 in § 3.11.4 looks like tLN5 copied in by mistake. The table and the register text agree on ≥ 50 ms.
Suggested correction: "50-150 ms". See row R3.

### C5 (not a contradiction: POM2 does something where the chip's behaviour is undefined). W5100 RMSR/TMSR over-allocation.
[B] W5100 datasheet v1.2.8 (WIZnet, 2019) RMSR p. 24: "If there is not enough
memory to be assigned, the socket should not be used". The example is 0xAA, where sockets 2 and 3 "can
not be absolutely used".
- For 0xAA, POM2 (`W5100Device.cpp:827-860`) gives sockets 2 and 3 size 0, which matches.
- For a partial overflow (e.g. 1 KB + 8 KB), POM2 gives socket 1 the largest power of
  two that still fits (4 KB). That is POM2's own choice. The datasheet only says "should not be used".
- Grade POM2's choice **[F]**, not [D]. What a real chip does there is unknown.

### C6 (refinement). libslirp v4.9.6's martian filter only covers 240/4 when the host's headers define the macros.
[C] libslirp v4.9.6 `src/ip.h:245-278`: the `240/4` arms of `in_martian` and
`in_martian_destination` are inside `#ifdef IN_EXPERIMENTAL` / `IN_CLASSE` /
`IN_BADCLASS`. So libslirp's own 240/4 coverage depends on the platform's headers.
POM2's own `framesNamesReservedRange` already makes this moot. The comment at
`SlirpNetworkBackend.cpp:168` can say so.

---

## 2. Claims improved (one row per claim)

| # | file:line | now | new | source | quote / paraphrase | verdict | ready-to-paste line |
|---|---|---|---|---|---|---|---|
| R1 | `src/FujiNetLink.h:60` | F | **B** | *Apple IIGS Firmware Reference* (Addison-Wesley 1987), ch. 7. Read call "Byte count", p. 132; Control-call note, pp. 135-136; bus packet format (Fig. 7-15), pp. 161-162. All **OCR** (archive.org item `Apple_IIGS_Firmware_Reference_1987_Adn-Wesley_Publishing`, djvu text) | "All of the current implementations of the SmartPort utilizing the SmartPort Bus have a limitation of 767 bytes." / "the Read byte count, and the Control call list contents in some SmartPort implementations may not be larger than 767 bytes." / "a command packet contains as few as zero and as many as 767 data bytes" | CONFIRMS | `/// [B] Apple IIGS Firmware Reference ch. 7 pp. 132, 135-136, 161-162 (OCR) — 767 bytes is the SmartPort bus packet limit (Read byte count, Control list).` |
| R2 | `src/FujiNetCard.cpp:506` | F | **C** (+B) | [C] Liron ROM disassembly, BMOW `fpga-disk-controller/disasm.asm` @ 3148876, `.LCCCF` (lines 1134-1139). [B] IIgs Firmware Reference ch. 7 error table p. 155 (**OCR**) | `LDA #$28 / LDX L07F8,Y / CPX L0043 / BCC → error`: if the device count found at INIT is less than the unit, the call fails with **$28**. Manual: "$28 NODRIVE No device connected" | CONFIRMS (units past the chain). For unit 0 see C1 | `// [C] Liron ROM (BMOW disasm.asm @ 3148876, .LCCCF) — unit > device count → $28 NODRIVE, as here; [B] IIgs Firmware Reference ch. 7 p. 155 (OCR). [D] the FujiNet AppleWin fork @ 67a5056 answers $01 (SmartPortOverSlip.cpp:118-125).` |
| R3 | `src/Cs8900aDevice.cpp:848` (delay) | F | **B** for the timings. The model's immediacy stays F | CS8900A DS271F2: § 3.11.4 p. 38; § 7.4 "10BASE-T Link Integrity" p. 118; § 5.8 pp. 105-106 | Link goes up after "a single packet … or two link pulses separated by more than 2 to 7 ms and no more than 25 to 150 ms" (§ 3.11.4). The link partner sends a pulse every 8-24 ms (tLN2, 16 typ.), so LinkOK should rise about 16-48 ms after the cable goes in. It drops 50-150 ms after the last activity (tLN6). § 5.8 gives another reading: "The original IEEE 802.3 specification requires the MAC to wait until 4 valid link-pulses are received before asserting Link-OK". It also says FLP bursts from an auto-negotiating partner are not valid NLPs | REFINES (the "50 ms" is the floor of 50-150; see C4) | `// [B] CS8900A DS271F2 § 3.11.4 p. 38 + § 7.4 p. 118 (tLN4-tLN6) — LinkOK up on one packet or two link pulses 2-7 ms…25-150 ms apart (§ 5.8 p. 105 says four, the original 802.3 rule); down 50-150 ms after the last activity. [F] here both edges are immediate.` |
| R4 | `src/Cs8900aDevice.cpp:850` (CRS) | F | F remains (it is a modelling choice), now quantified by **B** | DS271F2 § 3.10.2 p. 35; § 4.4.17 p. 63; tTRX3/tTRX5 p. 118 | CRS is set from about 540 ns after a frame starts until 1.3-2.3 bit times after its EOF. At 10 Mb/s that is about 58 µs for a minimum frame and about 1.2 ms for a 1518-byte frame. A polling guest *can* therefore catch CRS = 1 on a real card | REFINES | `// [B] CS8900A DS271F2 § 3.10.2 p. 35 / § 4.4.17 p. 63 — CRS high for the whole frame (≈58 µs min, ≈1.2 ms max at 10 Mb/s). [F] POM2 delivers frames whole, so CRS reads 0.` |
| R5 | `src/Cs8900aDevice.cpp:851` (LinkOK on AUI) | F | **B (inferred)** | DS271F2 § 3.10.4.2 "AUI Only" p. 36; Fig. 13 p. 37 | "When configured for AUI-only operation, the AUI and its interface to the ENDEC are active, and the 10BASE-T transceiver is powered down." Fig. 13 puts the Link Pulse Detector that feeds LinkOK inside the 10BASE-T transceiver. So with AUIonly set, LinkOK = 0 is the reading the data sheet supports. In Auto-Select the 10BASE-T receiver "remains active" (§ 3.10.4.3), so this does not hold there | CONFIRMS (by inference) | `// [B] CS8900A DS271F2 § 3.10.4.2 p. 36 + Fig. 13 — AUIonly powers the 10BASE-T transceiver (and its link-pulse detector) down, so LinkOK reads 0 (inferred; not stated).` |
| R6 | `src/SessionCardsNet.cpp:90` | F | **B** for the mechanism. The cable-pull outcome stays F | W5100 datasheet v1.2.8 (WIZnet `W5100_DS_V128E.pdf`, 2019): RTR p. 23, RCR p. 24, Sn_CR SEND_KEEP p. 28. Same passages in v1.1.8: pp. 22, 27 | RTR: "Re-transmission will occur if there is no response from the remote peer to the commands of CONNECT, DISCON, CLOSE, SEND, SEND_MAC and SEND_KEEP". RCR: TIMEOUT once retransmissions exceed RCR (default 8, RTR default 200 ms). The common register map (p. 14) has no link-status register; the only link indication is pin 66, LINKLED. An idle socket sends nothing, so nothing can time out until the program issues a command | REFINES (supports POM2's "would show nothing until its next transmission") | `//   [B] W5100 datasheet v1.2.8 pp. 23-24 (RTR/RCR) — retransmission, hence TIMEOUT, only after CONNECT/DISCON/CLOSE/SEND/SEND_MAC/SEND_KEEP; no link-status register (only the LINKLED pin, p. 11), so an idle socket cannot notice a pulled cable.` |
| R7 | `src/FujiNetLink.h:64`, `src/SpOverSlipLink.h:25-27`, `src/FujiNetCard.h:41` | D | **B** | FujiNet wiki "Apple II SP over SLIP" (`FujiNetWIFI/fujinet-firmware.wiki`). The page was last changed at **21268d5**. Wiki HEAD is 3d5685a (2026-12-06), so POM2's pin is current | This is the protocol's normative specification (request/response tables, parameter counts). The project that defines the protocol wrote it | CONFIRMS (the pin has not aged) | `/// [B] FujiNet wiki "Apple II SP over SLIP" @ 21268d5 (unchanged at wiki HEAD 3d5685a, 2026-12-06) — the protocol spec.` |
| R8 | every `fujinet-firmware …` citation: `FujiNetLink.h:54, :69, :83, :91, :117, :129`; `FujiNetCard.cpp:498, :518, :696`; `FujiNetCard.h:33, :207`; `SpOverSlipLink.h:31, :104`; `SpOverSlipLink.cpp:274, :775, :873, :976` | D | **C** | The brief's own rule: the FujiNet firmware is the device's own code. FujiNet-PC, the only SP-over-SLIP peer, is that firmware built for a PC. Some pins re-read at **master 8fde0c2c (2026-12-10)**, newer than POM2's "HEAD 3e27b25" | Still true at 8fde0c2c: `iwm.h:100 MAX_DATA_LEN 767`; `iwm.cpp:880-896 handle_init` (no reply once every device has a bus ID); `iwm.cpp:624-641` (no device for the bus ID → `_activeDev` null → nothing sent); `devrelay/types/Request.cpp:48-50` (CONTROL skips `11+2`); `device/iwm/printer.cpp:41-42`, where the printer DIB still advertises `SP_TYPE_BYTE_FUJINET_MODEM` (correct in v1.5.2 a42569f `printer.cpp:51`) | CONFIRMS. Re-grade only. Add 8fde0c2c to the pin tables | e.g. `/// [C] fujinet-firmware lib/bus/iwm/iwm.h MAX_DATA_LEN 767 — :148,250 @ v1.5.2 a42569f, :100 @ 3e27b25 and 8fde0c2c.` |
| R9 | `src/SpOverSlipLink.cpp:976` / `FujiNetCard.cpp:646` ("v1.5.2 answers CONTROL to its printer with $21") | D | **C** | fujinet-firmware v1.5.2 a42569f: `lib/device/iwm/printer.cpp:141-160` (`process()` has no CONTROL case and falls through to `iwm_return_badcmd`); `lib/bus/iwm/iwm.cpp:255-289`; `lib/bus/iwm/iwm_slip.cpp:210-231` | A bad CONTROL calls `iwm_decode_data_packet`, which in SLIP builds calls `current_request->copy_payload` and is harmless on an empty list. It then sends `SP_ERR_BADCTL` ($21). At master 8fde0c2c, the default `virtualDevice::iwm_ctrl` → `iwm_return_badcmd` → `transaction_error(BADCTL)` (`iwm.cpp:327-356, 451-454`) | CONFIRMS the $21. Says nothing about the go-desktop abort (§ 3) | `// [C] fujinet-firmware v1.5.2 a42569f printer.cpp:141-160 + iwm.cpp:255-289 — CONTROL to the printer → iwm_return_badcmd → $21 BADCTL; same at 8fde0c2c (iwm.cpp:327-356).` |
| R10 | `src/SlirpNetworkBackend.cpp:168` | D | **C** | libslirp v4.9.6 (gitlab.freedesktop.org `slirp/libslirp`, tag v4.9.6) `src/ip.h:245-278`, `src/ip_input.c:139-143` | `in_martian_destination`: 127/8, 0.0.0.0, 240/4 except broadcast. Gate at `ip_input.c:139-143` | CONFIRMS the lines. libslirp is the library POM2 links, so this is the program's own code, not "another emulator". Add the #ifdef caveat (C6) | `// [C] libslirp v4.9.6 src/ip.h:245-278 (in_martian_destination: 127/8, 0.0.0.0, 240/4 but the broadcast — the 240/4 arm #ifdef IN_EXPERIMENTAL/IN_CLASSE/IN_BADCLASS) and src/ip_input.c:139-143.` |
| R11 | `src/BuiltinNatBackend.cpp:137` | D | **C** | libslirp v4.9.6 `src/slirp.c:83` (`special_ethaddr = {0x52,0x55,0x00,…}`) and `:1254, :1340, :1350, :1371` (`memcpy(…, special_ethaddr, ETH_ALEN - 4)`; the IPv4 address fills the last four bytes) | 52:55 followed by the virtual host's IPv4 address | CONFIRMS | `// [C] libslirp v4.9.6 src/slirp.c:83, :1254 — virtual hosts' MAC = 52:55 + their IPv4 address.` |
| R12 | `src/W5100Device.cpp:449` (`setSocketStatus` header sizes) and `:1226`, `:1241` (MACRAW / IPRAW receive), all `[D] Uthernet2.cpp:212-234 / 661-701` | D | **B** | W5100 datasheet v1.2.8: § 5.2.2 UDP p. 52; § 5.2.3 IP raw p. 58; § 5.2.4 MAC raw p. 59 (I rendered the figure and read it) | UDP: an "8byte header" (peer IP 4, port 2, size 2). IPRAW: "6byte header", "Data size except for 6byte of header". MACRAW: "2byte header", **"Data size include 2 bytes of header"**. MACRAW is "only supported in socket 0" (p. 58). Sn_MR p. 26 says the same | CONFIRMS all four sizes and both length conventions | `// [B] W5100 datasheet v1.2.8 §§ 5.2.2-5.2.4 pp. 52, 58-59 — RX header: UDP 8 (IP, port, size), IPRAW 6 (size excludes header), MACRAW 2 (size INCLUDES the 2 header bytes); MACRAW socket 0 only.` |
| R13 | `src/W5100Device.cpp:812` (buffer geometry, `[D] Uthernet2.cpp:441-485`) | D | **B** (POM2's partial-overflow choice → F, see C5) | W5100 v1.2.8 RMSR/TMSR p. 24 | Four 2-bit codes, 1/2/4/8 KB, assigned from socket 0 within 8 KB, initial value 0x55. An over-allocated socket "should not be used" | CONFIRMS the decode | `// [B] W5100 datasheet v1.2.8 p. 24 (RMSR/TMSR) — 2 bits a socket, 1/2/4/8 KB from socket 0 within 8 KB; [F] the floorPow2 remainder for a partly-fitting socket is POM2's (the datasheet: "should not be used").` |
| R14 | `src/W5100Device.h:581` / `W5100Device.cpp:1737`, `:1807` (indirect window, auto-increment, `[D] Uthernet2.cpp:1154-1207`) | D | **B** | W5100 v1.2.8 MR p. 20 (bit 1 AI, bit 0 IND); § 6.2 p. 60 (IDM_AR0/1 big-endian, IDM_DR, auto-increment) | "if this bit is set as '1', the address will be automatically increased by 1 whenever read and write are performed" | CONFIRMS. The Uthernet II manual pp. 12-13 already covers the card's wrap behaviour | `// [B] W5100 datasheet v1.2.8 MR p. 20 + § 6.2 p. 60 — indirect mode: IDM_AR0/1 (MSB first), IDM_DR, AI auto-increments on each access.` |
| R15 | `src/TnfsClient.h:111`, `:117` (EAGAIN and min-retry caps) | F | **F**, now with a [C] precedent | fujinet-firmware 8fde0c2c `lib/TNFSlib/tnfslibMountInfo.h:12-15`; `tnfslib.cpp:1477-1499, 1600-1611` | FujiNet's own client: `TNFS_RETRIES 8`, `TNFS_TIMEOUT 2000`, `TNFS_RETRY_DELAY 1000` (replaced by the server's MOUNT minimum), **`TNFS_MAX_BACKOFF_DELAY 3000`** (EAGAIN back-off is clamped to 3 s, and each EAGAIN uses one of the 8 retries). It puts **no** cap on the server's min-retry | REFINES. POM2's 8 retries match. Its 5000 ms back-off cap is looser than FujiNet's 3000. Its 10 s min-retry cap is stricter than FujiNet's (none) | `/// [C] FujiNet's own TNFS client (fujinet-firmware tnfslibMountInfo.h:12-15 @ 8fde0c2c) caps EAGAIN back-off at 3000 ms within 8 retries; [F] POM2's 5000 ms / 10000 ms caps are its own.` |

Raised: **R1, R2, R3, R5, R6** move up from F/E (R3 and R6 partly). **R7-R14** move up from D,
covering about 25 D citation sites. R4 and R15 gain a quantified source but keep F, because the
behaviour they describe is POM2's own choice.

---

## 3. Searched but not improved, and what would settle each

| claim | what I looked at | status / what would settle it |
|---|---|---|
| `Cs8900aDevice.cpp:319` + `UthernetCard.cpp:89`, `UthernetCard.h:55,103` (IA kept across a reset; [E] "real HW keeps it") | DS271F2 §§ 3.3.1-3.3.4 pp. 19-20, § 4.6.2 p. 71. Cirrus AN83 rev 3 (Jun 2001, bitsavers `CS8900A-trm_200106.pdf`) p. 46. Linux `cs89x0.c` @ v6.12 | No source says the IA survives a reset. The B sources lean the other way. DS271F2 § 3.3.1.5: a SelfCTL RESET is "a chip-wide reset". § 3.3.1.7: software suspend resets "all registers … except" the I/O base and SelfCTL. AN83 p. 46: "If an EEPROM is not connected … it will always come out of reset using its default configuration … (including software resets)". And the IA's default is "undefined" (§ 4.6.2). Linux reads the IA back after reset **only when an EEPROM is present** (`cs89x0.c:1376-1396`). Keep it F. Settled by the measurement-disk test already planned (write IA, set SelfCTL bit 6, read $0158-$015D) |
| `UthernetCard.cpp:72-74` (slot pin 31 → J1.6 through the 74LS04) | a2retrosystems.com support and links pages, web search for a Uthernet schematic or clone | No schematic is published (the site lists none). Settled by continuity on a real card, or the RxCTL software test in the audit |
| `W5100Device.cpp:700` (LISTEN on a socket that is not INIT) | W5100 v1.2.8 Sn_CR p. 27, Sn_SR p. 30. v1.1.8 the same | The datasheets say only "LISTEN … It is only used in TCP mode" and that SOCK_LISTEN follows a LISTEN "at the SOCK_INIT status". Undocumented. Settled on a real Uthernet II |
| `SessionCardsNet.cpp:101` (Sn_RX_RSR after a TIMEOUT close) | v1.2.8 Sn_SR p. 30: SOCK_CLOSED means "all resources for the connection is released". Errata sheet v2.6. WIZnet forum (**403**, even through scrapling stealth). Search snippets mention a user who saw RSR = 42 on a SOCK_CLOSED socket, which would be grade E at best | "All resources released" *could* be read as RSR → 0. That is a weak counter-reading to POM2's choice and should be recorded beside it. Settled by a capture on a real card |
| `SpOverSlipLink.cpp:991` / `FujiNetCard.cpp:646` (printer CONTROL $00 aborted fujinet-go-apple2-desktop) | v1.5.2 and master code paths (R9). POM2 commits 9d06bdcb and 198386fc (both 2026-08-21: the 11+2 framing fix came first, the printer abort was observed after it) | Neither the v1.5.2 nor the master path throws on an empty framed list. So the abort belongs to the go-desktop build (repo `FujiNetWIFI/fujinet-go-apple2-desktop`), not the firmware revisions read. Keep F. Settled by re-running the reset against FujiNet-PC v1.5.2 / master |
| `SessionCardsNet.cpp:320` (FujiNet with the link down, as the Apple II side sees it) | The SP-over-SLIP spec says nothing about it | Nothing exists to read. It needs a real FujiNet (the ESP32 board on a //c) with its WiFi or host dropped |
| `W5100NameResolver.h:115` (10-minute serve-stale bound) | RFC 8767 § 5, already cited | A design choice, not hardware. Nothing to raise |
| `SlirpNetworkBackend.cpp:262` (`sotranslate_out4` port test from 4.3.0) | Not re-fetched | Not verified this pass. It would rise to [C] the same way as R10 |
| Casso design citations (`NatTcp.h:24`, `BuiltinNatBackend.h:53`, `NatDhcp.h:12`, `NatGuestSink.h:10`, `NatPacket.h:20`, `NatUdp.h:23`, `NatHost.h:21`) | — | These record where the design came from, not facts about hardware. D is correct (Casso is an emulator). Nothing to raise |
| `UthernetIICard.cpp:95` (AppleWin CtrlReset) | — | Already overruled in the code by [B] Uthernet II manual p. 10 and its schematic. It stays as the record of the D reading |
| `FujiNetCard.cpp:265` (`.byte $f7`, AppleWin fork `spoverslip.s`) | Read @ 67a5056 | That ROM is the emulator's own card firmware, so D is the right grade. The $F7 value already rests on ProDOS 8 TN #21 |

---

## 4. Documents worth keeping

| document | where | covers |
|---|---|---|
| CS8900A data sheet **DS271F2** (Jan 2004, 138 pp.) | https://bitsavers.mirrorservice.org/components/crystalSemiconductor/_dataSheets/CS8900A-ds_200401.pdf | All registers; resets (§ 3.3); interface selection (§ 3.10.4); link pulses (§ 3.11.4); auto-negotiation caveat (§ 5.8); full timing tables (§ 7.4, tLN1-tLN6 p. 118). Page numbers match POM2's DS271F4 citations where I checked (pp. 63, 71) |
| Cirrus **AN83** rev 3, "CS8900A Technical Reference Manual" (Jun 2001) | https://bitsavers.mirrorservice.org/components/crystalSemiconductor/_dataSheets/CS8900A-trm_200106.pdf | Schematic and software checklists ("RESET is active high"; "wait until SelfST INITD"); behaviour after reset with no EEPROM (p. 46) |
| CS8900A DS271F6 (2015), first 26 pages only | https://datasheet.chipsmall.com/CS8900A-IQZ/140337.pdf | Incomplete. The full F5 and F6 were not found |
| **W5100 datasheet v1.2.8** (WIZnet; history up to 1.2.7, 2016) | https://docs.wiznet.io/img/products/w5100/W5100_DS_V128E.pdf | Every register. §§ 5.2.1-5.2.4 programming flows with the RX header figures (pp. 52, 58-59). RTR/RCR. Indirect mode (§ 6.2). Revision history (v1.1.6 changed only SEN/SCLK) |
| W5100 datasheet **v1.1.8** (2009) | https://people.ece.cornell.edu/land/courses/ece4760/FinalProjects/s2009/hh236_qc36/hh236_qc36/references/W5100_Datasheet_v1_1_8.pdf | Its page numbers match POM2's "v1.1.6" citations (SEND_KEEP p. 27, "ESTABLISHED : Timeout" p. 46). v1.1.6 itself was only on scribd and was not fetched |
| **W3150A+/W5100 Errata Sheet v2.6** (2015) | https://docs.wiznet.io/img/products/w5100/3150Aplus_5100_ES_V260E.pdf | Erratum 1: a SEND/SEND_MAC in UDP or IPRAW issued at the moment a packet arrives never completes (no SEND_OK, TX_RD ≠ TX_WR). Errata 2-3: ARP with a 0.0.0.0 IP or a 0.0.0.0 peer. SPI mode 3 not supported. No POM2 claim cites these yet. Worth a look if the model ever wants to be bug-compatible |
| Uthernet II manual (a2RetroSystems, PDF dated 2018-11-18, 52 pp.) | http://dserver.macgui.com/Uthernet%20II%20manual%20draft.pdf | The version POM2 already cites (2018-11-17) |
| *Apple IIGS Firmware Reference* (Addison-Wesley 1987) | https://archive.org/details/Apple_IIGS_Firmware_Reference_1987_Adn-Wesley_Publishing (PDF and djvu text) | Ch. 7 SmartPort: unit-0 rule (p. 117), call formats, the 767-byte limit (pp. 132, 136, 161-162), error codes (p. 155), bus protocol |
| Liron ROM + disassembly (BMOW) | https://github.com/steve-chamberlin/fpga-disk-controller @ 31488767 (`disasm.asm`, `LIRONALL.bin`, original Liron EAGLE schematic) | SmartPort controller behaviour: unit checks, error codes, INIT |
| FujiNet wiki, "Apple II SP over SLIP" | https://github.com/FujiNetWIFI/fujinet-firmware/wiki/Apple-II-SP-over-SLIP (wiki git 21268d5) | The protocol spec. Its note about sending Control $00 on a 6502 reset is the source of POM2's reset courtesy |
| fujinet-firmware master **8fde0c2c** (2026-12-10) | github.com/FujiNetWIFI/fujinet-firmware | `lib/bus/iwm/iwm.{h,cpp}`, `lib/device/iwm/printer.cpp`, `lib/devrelay/types/Request.cpp`, `lib/TNFSlib/*`. Newer than POM2's 3e27b25 pin |
| libslirp v4.9.6 | https://gitlab.freedesktop.org/slirp/libslirp/-/tree/v4.9.6/src | `ip.h` martian filters, `ip_input.c`, `slirp.c` virtual MAC |
| FujiNet AppleWin fork @ 67a5056 | github.com/FujiNetWIFI/AppleWin | Grade D. Its $01 for an unknown unit (C2) |
