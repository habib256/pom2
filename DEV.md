# DEV.md

Index of the implementation notes. They live in [docs/dev/](docs/dev/), one
page per subject: page `x` below is `docs/dev/x.md`. Sources are in `src/`,
without their extension. File → page: [docs/subsystem-map.md](docs/subsystem-map.md).

Evidence: the silicon is the reference; every hardware claim carries its grade,
`[A]` measured to `[F]` unknown, and its source (table and rules: `CLAUDE.md`
§ Conventions). MAME is one grade-D source among several and names its revision;
a datasheet, a ROM or a measurement is presumed right against it, not proved
right: a conflict is investigated and both readings written down. Bare
`file:line` MAME references predate that rule; the standing audit
`docs/audits/BRIEF-parite-amont.md` pins them a subsystem at a time.

## CPU and accelerators

| Page | Answers | Source |
|---|---|---|
| `cpu-6502` | Opcodes, bus cycles, IRQ, decimal | `M6502` |
| `cpu-6502-corpus` | Tom Harte results | tests |
| `cpu-z80` | Z80 flags, sweeps | `Z80` |
| `cpu-zip-chip` `cpu-fastchip` | Socket accelerators | `ZipChip` `FastChip` |
| `card-transwarp` | Slot accelerator; when speed is read | `TranswarpCard` |

## Memory, clock, profiles

| Page | Answers | Source |
|---|---|---|
| `memory-bus` | ROM shapes, IIe paging, power-on RAM | `Memory` |
| `memory-soft-switches` `memory-floating-bus` | $C0xx effects, VBLINT; undriven reads, scanner address | `Memory` |
| `memory-keyboard` | Latch, paste | `Keyboard` |
| `memory-ramworks` | Aux banks | `Memory` |
| `memory-reset-boot` | What each reset clears, boot slot | `Memory` |
| `clock-threading` `clock-host-pacing` | Worker, clock sources; speed and sound | `EmulationController` `HostPacing` |
| `profile-switching` `profile-iic-rom-mig` | Switch order; //c ROM banks, MIG | `SystemProfile` `MemoryProfile_IIcClass` |

## Snapshots, rewind, sessions

| Page | Answers | Source |
|---|---|---|
| `state-snapshot` `state-card-blobs` | Format; SLOTn/PACEn records | `MachineSnapshot` |
| `state-rewind` | Ring, media-write epoch | `RewindBuffer` |
| `state-sessions` | Load path, card kinds | `SessionArchive` |
| `state-input-recording` | `.pom2rec` | `InputRecording` |

## Display

| Page | Answers | Source |
|---|---|---|
| `display-overview` `display-char-roms` | Modes, DHGR/DLGR, 80 col; fonts | `Apple2Display` `CharRomDump` |
| `display-beam-racing` `display-beam-columns` | Mid-frame replay; column of each switch | `Apple2Display_Beam` |
| `display-composite-oe` `display-applewin-ntsc` | NTSC decoders | `NtscPostProcessor` `AppleWinNtsc` |
| `display-pal-encoder` | PAL //e colour | `PalColourEncoder` |
| `video-colour-burst` `video-burst-monitors` | Burst per line; monitor models | `Apple2Display_Burst` `BurstMonitor` |
| `display-crt-glass` `display-crt-settings` | Effects; per-monitor presets | `CrtEffectStack` `CrtPresets` |
| `display-mono-phosphor` `video-text-frame-skip` | Mono tint, persistence; static TEXT skip | `Apple2Display` |
| `display-chat-mauve` | RGB cards, Eve, Video-7 | `LeChatMauveCard` |
| `display-voxel3d` | 3D view | `Voxel3DRenderer` |
| `card-videx-videoterm` `card-ultraterm` | 80-160 col, Card Monitor | `VidexVideotermCard` `VidexUltratermCard` |
| `card-vidhd` `card-ezcolor` | Super Hi-Res; TMS9918A | `VidHDCard` `EzColorCard` |

## Audio

| Page | Answers | Source |
|---|---|---|
| `audio-device` | Buffer ladder, mix, stereo | `AudioDevice` |
| `audio-speaker` `audio-cassette` | $C030; tape deck | `SpeakerDevice` `CassetteDevice` |
| `audio-mockingboard` `audio-mockingboard-4c` `card-mockingboard-soundii` `audio-megaaudio` | 6522, IRQ timing; variants | `Mockingboard` `Via6522` |
| `audio-ay-psg` `card-phasor` | AY synthesis; 4-AY card | `AyPsgSynth` `PhasorCard` |
| `audio-ssi263` `audio-ssi263-voices` | Chip; its three voices | `Ssi263` |
| `card-echoplus-ssi263` `card-echoplus-tms5220` | `echoplus` / `echoplus_tms` | `EchoPlusCard` `EchoPlusTMS5220Card` |
| `card-alf-music` `card-sam` | SN76489; DACs | `AlfMusicCard` `SamCard` |
| `card-mountain-musicsystem` `card-porte-parole` | DMA oscillators; MEA8000 | `MountainMusicSystem` `PorteParoleCard` |
| `card-passport-midi` | MIDI, host ports | `PassportMidiCard` |
| `audio-aykeys` `audio-aykeys-formats` | AY Keyboard; PT3/YM/VGM | `Pom2AyKeysHost` |
| `audio-capture` `audio-sfx-editor` | VGM/YM/WAV; beeper cues | `AyMusicExport` `Pom2SfxHost` |
| `audio-floppy-sounds` `audio-floppy-35` `audio-printer` | Mechanical sounds | `FloppySoundDevice` `PrinterSoundDevice` |

## Slots and other cards

| Page | Answers | Source |
|---|---|---|
| `slot-bus` `slot-c800-release` | Windows, IRQ, NMI; $C800 per card | `SlotBus` `SlotPeripheral` |
| `slot-connectors` `slot-media-bays` | Ports per machine; card catalogue | `SlotConnectors` `SlotCardCatalog` |
| `slot-rom-asm` | POM2's own slot ROMs | `SlotRomAsm` |
| `card-softcard` `card-softcard2` `card-als-cpm` | Z80, CP/M | `SoftCardZ80` `SoftCardIICard` `AlsCpmCard` |
| `card-applicard` `card-premium-softcard` | Z80, own RAM; aux slot | `ApplicardCard` `PremiumSoftCard` |
| `card-saturn` `card-slinky` | RAM cards | `SaturnCard` `SlinkyCard` |
| `card-thunderclock` `card-no-slot-clock` | Clocks | `ClockCard` `NoSlotClock` |

## Serial and network

| Page | Answers | Source |
|---|---|---|
| `card-super-serial` `card-super-serial-transport` | ACIA, lines; telnet, modem | `SuperSerialCard` |
| `card-ccs7710` | 6850 serial | `Ccs7710Card` |
| `card-workstation` | LocalTalk card, ForeignBus | `WorkstationCard` |
| `chip-scc8530` `chip-scc8530-sdlc` | Async; SDLC | `Scc8530Device` |
| `card-uthernet1` `card-uthernet2` `card-uthernet2-host` | CS8900A; W5100; its host side, fence | `UthernetCard` `UthernetIICard` |
| `network-backends` `network-builtin-nat` | Backends, fence; own NAT | `NetworkBackend` `BuiltinNatBackend` |
| `card-fujinet` `network-fujinet-link` | Guest side; transports, locks | `FujiNetCard` `SpOverSlipLink` |
| `network-fujinet-n-device` `network-fujinet-peer-notes` | `N:`, loopback; real-peer traps | `FujiNetNetDevice` |
| `network-tnfs` | TNFS fetch | `TnfsClient` |
| `host-sockets` `host-serial-port` | Host traps | `SocketCompat` `SerialPort` |
| `adtpro-vsdrive` | VSDrive pacing | `adtpro/` |

## Storage

| Page | Answers | Source |
|---|---|---|
| `storage-formats` `storage-image-formats` | Read/write matrix; 5.25" detection | `DiskImage` |
| `storage-diskimage` `storage-woz` | Tracks, sector order; WOZ, FLUX | `DiskImage` |
| `card-disk2` `storage-disk2-surface` `storage-disk2-write-cut` | Card; flux, weak bits; cut writes | `DiskIICard` |
| `storage-mount` `storage-media-locks` | Phased mount/eject; claims | `MediaMount` |
| `storage-autosave` `storage-atomic-write` | When; how a save commits | `MediaAutosave` `AtomicFileReplace` |
| `storage-external-change` `storage-rescue` | File changed outside; failed last save | `MediaAutosave` `MediaRescue` |
| `storage-notch` | Write-protect | `MediaNotch` |
| `storage-media-source` `storage-7z` | URLs, archives | `MediaSource` `SevenZipArchive` |
| `storage-hdv-card` `storage-cffa` `card-apple-scsi` | Hard disks | `ProDOSHardDiskCard` `CffaCard` `scsi/` |
| `storage-prodos-host-folder` | Folder as volume | `ProDOSVolume` |
| `storage-smartport-card` `card-liron` `storage-smartport-bus` | HLE card; real ROM; wire | `SmartPortCard` `LironCard` `SmartPortBusDevice` |
| `storage-smartport-iic` `storage-iic-external-port` | //c slot 5; 3.5" port | `IIcExternalSmartPort` |
| `storage-iwm` `storage-iwm-disk2` | IWM; shared with Disk II | `IWMDevice` |
| `storage-disk35-image` `storage-sony35-drive` `storage-sony35-gcr` | 3.5" images; drive; GCR | `Disk35Image` `Sony35Drive` `Sony35Gcr` |
| `card-dan2` | SD volumes | `Dan2Card` |
| `storage-host-tools` `storage-damaged-disks` | `pom2_*` tools; odd disks | `DiskBuilder` `diskcommander/` |

## Printers

| Page | Answers | Source |
|---|---|---|
| `card-printer-parallel` `card-grappler` | Cards | `PrinterCard` `GrapplerCard` |
| `printer-imagewriter` `printer-imagewriter-models` | Feeds, test index; eleven heads | `ImageWriter` |
| `printer-imagewriter-commands` `printer-imagewriter-line-feed` | Escapes; LF after CR | same |
| `printer-imagewriter-fonts-dots` `printer-imagewriter-paper` | ROM fonts, dots; form, tray | same |
| `printer-imagewriter-pacing` `printer-imagewriter-serial` `printer-imagewriter-panel` | BUSY; DTR, XON; DIPs | same |
| `printer-screen-dump` `printer-history` | Screen to printer; archive | `PrinterScreenDump` `PrinterHistory` |

## Input

| Page | Answers | Source |
|---|---|---|
| `card-mouse` `card-mouse-applewin` `input-iic-mouse` | `mouse`; `mouseaw`; //c | `MouseCard` `MouseCardAppleWin` `IIcMouse` |
| `input-mouse-capture` `input-mouse-fire-buttons` | Grab; PB0-PB2 | `MouseGrab` `MousePaddleButtons` |
| `input-joystick` `card-4play` | Paddles, pads | `JoystickInput` `FourPlayCard` |

## Debugger and inspectors

| Page | Answers | Source |
|---|---|---|
| `debugger-overview` | Start here: CPU hook, stops | `Debugger` |
| `debugger-breakpoints` `debugger-listing` `debugger-panel` | BP, watches; disassembly; keys | `Debugger` `DisasmListing` |
| `debugger-step-back` `debugger-replay-witness` | Replay; its checks | `EmulationController_TimeTravel` |
| `debugger-symbols-source` `debugger-profiler` `debugger-instruction-trace` | Source maps; cycles; trace | `DebuggerSourceMap` `InstructionTrace` |
| `debugger-memory-viewers` `ui-memory-viewer` | Windows; reads, edits | `memoryviewer/` |
| `debugger-heatmap` `debugger-heatmap-window` | Recorder; window | `MemoryHeatmap` |
| `debugger-beam-inspector` `inspector-page` | Beam view; video pages | `ScreenProbe` `hgrpaint/` |
| `debugger-os-call-trace` `debugger-mcp` | MLI, BDOS…; MCP/DAP | `OsCallTrace` `McpProtocol` |
| `inspector-disk` `inspector-disk-525` `inspector-disk-35` `inspector-disk-blocks` `inspector-disk-trail` | Disk Inspector | `diskinspector/` |

## Windows and editors

| Page | Answers | Source |
|---|---|---|
| `ui-mainwindow-files` `ui-mainwindow-ownership` | Who owns what | `MainWindow` |
| `ui-coordinators` `ui-panel-registry` `ui-command-palette` | Policy classes; add a panel | `PanelRegistry` |
| `ui-window-shell` `ui-docking` `ui-user-layouts` `ui-theme` | Menus, layouts, zoom | `UserLayouts` `Pom2Theme` |
| `ui-slot-config` `ui-slot-config-apply` `ui-config-profiles` | Slot windows; keys written | `MainWindow_SlotPanel` |
| `ui-disk-library` `ui-floppy-emu` | Media windows | `FloppyEmuDevice` |
| `ui-crt-panel` `ui-abstraction-levels` `ui-keyboard-panel` | Panels | `crtsettings/` `AbstractionCatalog` `Keyboard_ImGui` |
| `ui-pinch-zoom` `ui-screenshot` | Zoom; F9 | `PinchZoom` |
| `paint-editor` `paint-canvas-tools` `paint-dhgr` `paint-patterns` `paint-shades` `paint-text-fonts` | HGR Paint | `hgrpaint/` |
| `paint-sprite-editor` | Sprites | `hgrsprite/` |
| `ui-text-editor` `ui-text-editor-typing` `ui-text-editor-import` `ui-editor-page-hold` | TEXT pages; page hold | `textpaint/` `PaintDisplayHold` |

## Host, command line, packages

| Page | Answers | Source |
|---|---|---|
| `cli-dispatcher` `cli-kiosk` `cli-session-sequences` | Phases; kiosk; session order | `CliDispatcher` |
| `ai-control-server` `ai-control-routes` | Security; HTTP routes | `AiControlServer` |
| `rom-status` `rom-fetch` `packaging-rom-offer` | ROM identity; download; offer | `romstatus/` |
| `packaging-payload` | What ships | `packaging/` |
| `host-settings-store` `host-logging` | state.cfg; log | `Settings` `Logger` |
| `host-thread-guard` `host-utf8-paths` `host-windows-launch` | Exceptions; paths; Windows | `ThreadGuard` `Utf8Path` `HostConsole` |
| `wasm-build` `wasm-files` `wasm-links` `wasm-persistence` | Browser | `wasm/` `PersistentFs` |

## Tests and performance

| Page | Answers | Source |
|---|---|---|
| `testing-coverage` `testing-fuzz` `testing-corpus-video` | Floor, skips; fuzz; video | `tests/` `pom2_corpus` |
| `headless-capture` | Boot smoke | `pom2_headless` |
| `performance-overview` | Where to start | `docs/PERFORMANCE.md` |
