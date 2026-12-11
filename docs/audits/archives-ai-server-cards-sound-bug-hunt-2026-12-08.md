# Archives, AI control server, small cards, sound cards — bug hunt 2026-12-08

Four reviewers under `BRIEF-bug-hunt.md`, read-only, one slice each, on
subsystems the hunts of 2026-12-03 to 12-07 had not covered. Every finding
was checked against the code before it was applied; each fix is pinned by a
test that fails on the code before it (run both ways on 2026-12-08).

## Fixed

| Slice | Defect | Evidence | Correction and pin |
|---|---|---|---|
| Archives | A 716-byte `.7z` whose packed header names 32 000 000 empty files made the LZMA SDK allocate about 530 MB before `open()` could refuse the count. | Reproduced (`pom2_headless`, peak RSS 530 006 016 bytes). The allocator's ceiling was per allocation; the SDK sizes four per-file arrays inside `SzArEx_Open`. | A 64 MiB budget for the sum of the allocations made while the directory is read (`SevenZipArchive.cpp`). `seven_zip_archive` opens the crafted archive. |
| Archives | A ShrinkIt archive wrote every disk record into `media_cache` (3000 files from 225 KB), on the thread that took the drop. | Reproduced. The zip/7z caps of 2026-12-01 were never applied to `resolveExchange`. | The same caps (100 disks, 128 MiB), names still computed over all images, a note for what is left. `media_source`, 150 records. |
| Archives | The ROM download summary was cut at 191 bytes, in the URL of the first error — losing the dump's name. | Confirmed by reading (`snprintf` into `buf[192]`). | Built with `std::string` (`RomFetch.cpp`). |
| Archives | `readFile` could not see a read that failed partway. | `istreambuf_iterator` never sets the stream state. | The length read is compared with the file's size. |
| AI server | `POST /snapshot/load`, `POST /mem` and `POST /cpu` ignored the machine-rebuild gate: a snapshot could be restored onto a half-switched machine after an identity check against the OLD machine, behind a 200. | Confirmed by reading: `switchProfile` takes the lock in separate scopes and moves `machineId` at its end; `storeProgramImage` already refused for this reason. | All three answer 409 while the gate is up; the snapshot's identity check moved under the lock. `ai_control_server_smoke`. |
| AI server | The 10 s response deadline was per `sendAll` call (two per response) and tested only between sends, each of which could block 4 s more. | Confirmed by reading; the read side had the same defect fixed earlier (`recvBounded`). | One deadline per response, each send's timeout cut to what is left. |
| AI server | `GET /printer/spool` named a CCS 7710 `"fujinet"`. | Confirmed by reading. | `SlotPeripheral::printerSpoolCard()`. |
| AI server | `attach()` re-stored `ctrl_` / `display_` on every rebuild while the worker read them unlocked (a formal data race; same value). | Confirmed by reading. | Written only when they differ. |
| AI server | `POST /cpu` took `{"a":-9223372036854775808}` as "absent" (the sentinel) and answered 200. | Confirmed by reading. | Presence read off the body. `ai_control_server_smoke`. |
| Cards | The SDK's `attachEzColor` never gave the card its clock: on a PAL core the VDP ran at 59.51 Hz, and under an already-fast accelerator at the multiplier times its rate. | Confirmed by reading; the test measured it. The desktop was fixed on 2026-10-31. | The clock handed at the plug (`Pom2Core.cpp`). `pom2_core_api` counts frame flags over 20 s on a PAL core. |
| Cards | The DAN ][ reply queue had no bound: host memory under MAX, a 16-bit length that truncated a rewind's record, a session its own loader refused past about 3.5 KB. | Confirmed by reading. No shipped driver does it. | Past five unread block replies a new command drops the backlog ([F]: what the ATmega does there is unknown — settled by `Apple2Arduino.ino`'s send loop against the 82C55 mode-2 handshake). `dan2_card`. |
| Cards | A crafted DAN ][ record ("collecting, 6 bytes in"; "write in flight, 512 bytes in") wedged the parser, every later byte growing a vector. | Confirmed by reading. | Refused at load. `dan2_card`. |
| Cards | Signed overflow from restored time values: the ThunderClock+'s held Time-Set instant, the No-Slot Clock's offset. | Confirmed by reading; crafted files only. | Bounded in `safeClockState` and `NoSlotClock::loadSnapshotState`. |
| Cards | The E-Z Color's restored frame counter was bounded at 262 × 228, above a frame (17 067): a value in between dropped one VBlank flag. | Confirmed by reading. | Bounded at `TMS9918::kCyclesPerFrame`. |
| Sound | The SSI263 formant voice's level followed the render rate — twice as loud at ×2, half at 50 % — against the host-pacing law. | Reproduced in a simulation of the same arithmetic (RMS 0.1195 / 0.0590 / 0.0294 at 22 050 / 44 100 / 88 200 Hz). | The impulse and the noise scaled to their 44.1 kHz energy; no tuned constant changes ([F], Casso's). `ssi263_formant`. |
| Sound | The formant voice's resonators locked at a constant at 0.25 % slow motion and below (float state at a 19-48 MHz render rate). | Reproduced in simulation. | The resonator state is `double`. |
| Sound | The original S.A.M. popped at half scale on every time jump (rewind, Step Back, quick and session load), idle or not. | Confirmed by reading. | `Dac8Audio::reset()` settles the DC blocker on code $00. `sam_card`. |

Citations corrected against the files at `mame0289`: `ClockCard.cpp` /
`ClockCard.h` (four line references), `SaturnCard.cpp`, `SlinkyCard.cpp`,
`Dac8Audio.h`, `SamCard.*` (pins added, grades unchanged: D). Stale comments
corrected in `AiControlServer.*`, `EchoPlusCard.h`, `Ssi263.h`,
`MediaSource.*`, `RomFetch.h`, `SevenZipArchive.h`, `TnfsMedia.cpp`, and
three sentences of `DEV.md` § AI control server.

## Open at the time of the audit

The [December 11 follow-up](../../CHANGELOG.md#2026-12-11--session-compatibility-and-offline-disk-recovery) records the fixes and regression criteria for these three findings.

- **The Echo's session record carries the audio thread's cursor**
  (`Ssi263::appendSnapshot`: `playbackPhoneme_`, `playbackOffset_`,
  `resampleAccum_`), so the same machine saves different bytes with the host
  rate and the pacing — against "a card's session record holds no
  host-sample state". The Phasor's and the Sound II's records embed the same
  blob. Confirmed by reading; not fixed here because the fix changes three
  record formats with a fallback for old sessions (the Echo+ TMS5220's
  precedent, `appendSessionState`). In `TODO.md`.
- **The MEA8000's snapshot validator is loose**: a crafted session can load
  a zero bandwidth with a charged filter (a double pole at z = 1), or a
  history of 1e12 that clips for about 175 ms. No out-of-bounds access. The
  fix needs the reachable tables of the reference decoder; in `TODO.md`.
- **The TNFS cache key is a 64-bit FNV-1a**, invertible step by step; a
  forged URL fetched first would be served offline in a genuine one's place.
  Plausible, no collision computed. Moving to SHA-256 (as `MediaSource` did
  on 2026-11-07) needs an owner decision on the existing FNV-named copies,
  which may hold a guest's saves. In `TODO.md`.

## Not known

- The 64 MiB directory budget is an estimate (about 20 MB for 65 536
  entries), not measured against a real archive of that size, nor against a
  header packed with PPMd.
- [F] Saturn: whether a block-select access keeps the pre-write
  (`SaturnCard.cpp`; MAME differs between mame0289 and master). Settled by
  the schematic, or RAMTEST128K on a real card.
- A browser older than Fetch metadata (Safari < 16.4) sends no
  `Sec-Fetch-*`: in token-less mode a cross-site `<img>` on
  `/slot-log?slot=N` passes as native and drains entries it cannot read. Not
  tested on such a browser.
- `ProgramLoad.cpp` uses `std::filesystem::u8path` directly; not checked
  against `tools/check_utf8_paths.sh`'s allow-list.
