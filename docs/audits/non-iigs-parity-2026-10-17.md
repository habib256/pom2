# Non-IIgs emulator parity — 2026-10-17

The emulator comparison's gaps, IIgs excluded: what was implemented and what
stays open. The open table was reconciled with the backlog and the code on
2027-01-01; a row without a link has no other home and was not re-tested. Each
change and its checks: entries of 2026-10-17 to 2026-10-19 in the
[archived changelog](../archive/CHANGELOG-pre-1.3.0.md). The validation runs of
2026-10-17 were on macOS: no sanitizer, Windows/Pi/Intel, interactive browser or
physical-card run was claimed.

## Implemented

| Area | Behaviour worth knowing | Pinned by / contract |
|---|---|---|
| Step Over, Step Out, stop handling | Follow the outer RTS and stack frame, not PC+3 | `debugger` |
| Conditional breakpoints, symbols, profiling, history, source lines | Bank-qualified; disabled instrumentation leaves the CPU loop unchanged | `debugger`; [debugger guide](../debugger-banks.md) |
| Uthernet II LISTEN | Local TCP accept on `127.0.0.1:Sn_PORT` under the loopback opt-in; a denied port or failed bind returns CLOSED+TIMEOUT. Source: WIZnet W5100 datasheet, Sn_CR / Sn_SR / interrupts | `w5100_socket_seam`, `uthernet2_w5100_smoke` |
| Host-folder ProDOS files | Tree files up to 16 MiB minus one; staging bounded by volume capacity | `prodos_volume_smoke` |
| Native file choosers | AppKit, Win32, zenity/kdialog; cancel differs from an unavailable backend | Interactive checks: [UI-002](../backlog/ui-debugger.md#ui-002) |
| SNES MAX | Two standard SNES joypads, not every device on that connector. Start/Select belong to the card: F1 and Shift+F2 open the kiosk menu and keyboard. An accelerator does not shorten the seven-clock latch | `snesmax_card` |
| Windows test entry point | `POM2_PORTABLE_TESTS_ONLY` configures the core regressions without the POSIX-only harnesses | [RELEASE-007](../backlog/release.md#release-007) |
| Snapshots and sessions | ENV identity and non-mutating preflight (`.pom2snap`); `.pom2session` rebuilds the machine and its media | `snapshot_environment`, `snapshot_preflight`, `session_*`; [session contract](../session-format.md) |

SNES MAX references: MAME
[`snesmax.cpp`](https://github.com/mamedev/mame/blob/master/src/devices/bus/a2bus/snesmax.cpp)
and [`joypad.cpp`](https://github.com/mamedev/mame/blob/master/src/devices/bus/snes_ctrl/joypad.cpp).

## Still outstanding

| Work | What remains |
|---|---|
| Sessions | Streamed audio decks. Every catalogue card is supported; a live transport is restored with its cable pulled ([contract](../session-format.md)). `.pom2snap` keeps its separate CPU/RAM contract. |
| Development tools | Variables and stack locals, expression evaluation outside breakpoint conditions, card-private bank identities, Z80 and card-CPU breakpoint/profiling hooks, a full assembler/IDE, richer script integration. cc65 `.dbg` import is done ([guide](../debugger-banks.md)). |
| Speech/audio | Validation against recordings: [AUDIO-011](../backlog/audio.md#audio-011) (SSI263 voices, older SSI263P, Phasor outputs, Echo+ pin timing and analog). |
| Video | VidHD and Le Chat Mauve: [DISPLAY-001, 011, 016 to 018](../backlog/display.md). Independently captured hardware images. Reproduce old split reports before implementing speculative fixes. |
| Preservation/storage | Complete SWIM/SuperDrive hardware; arbitrary MFM track formatting (writes go into existing CRC-valid MFM MOOF sectors only); GCR HLE block-to-capture writing; partitioned image/unit mapping; raw captures (A2R 3 on a real one: [STORAGE-017](../backlog/storage.md#storage-017)); additional historical controllers. CHD is closed as won't-do ([scope](../decisions/project-scope.md)). |
| Network | LAN/interface/port mapping for the W5100's own `LISTEN`, and libslirp forwarding ([NETWORK-010](../backlog/network.md#network-010)); the built-in NAT already publishes ports (`uthernet_nat_forwards`). TAP/pcap, LocalTalk/AppleShare peers, self-contained FujiNet ([NETWORK-001](../backlog/network.md#network-001)); browser transport has separate limitations. |
| Expansion hardware | RamFactor, Second Sight, sampler cards, Corvus/Sider, other coprocessors, digitizers/IEEE-488, light pen/trackball, dongles. Survey and skips: [PARKED-001](../backlog/parked.md#parked-001). Saturn, UltraTerm, Passport MIDI, MusicSystem and SCSI Rev C have since shipped. |
| Clones | ROM/memory/keyboard/device profiles and regression software for Pravets, TK3000, Base64A, Basis 108, Laser and Franklin ([out of scope](../decisions/project-scope.md#out-of-scope) unless asked). |
| Product tools | Multi-machine UI, portable game projects, video recording (the sound mix records to WAV), user scripting/creative-language tools, native choosers in the remaining export panels. |
| Web/mobile | Touch controls, virtual joystick, measured audio latency: frozen, [WASM-002 and 003](../backlog/wasm.md). |
| Distribution evidence | Pi/ARM and Intel Mac execution, chooser checks on every OS, signing/notarization ([release backlog](../backlog/release.md)); a larger comparable protected-software corpus. |

The ProDOS root's 51-entry limit and per-file 24-bit EOF are filesystem
limits. Recursive subdirectories, four host paddle axes, printing,
voxel/rewind support and the browser's PAL wall-time pacing already exist: do not reintroduce them as pending.
