# UX, web/WASM, accessibility and distribution: improvements for POM2

Research date: 2026-11-18. All web findings were retrieved on that date. Most
dates attached to a project ("2025", "2026-08-11") are the source's own dates.
The "POM2 today" claims come only from the repo docs listed in the brief
(CLAUDE.md, README.md, docs/backlog/{wasm,input,display,ui-debugger,
release-1.0,possibilities}.md, docs/decisions/project-scope.md, and
docs/USER-GUIDE.md § WebAssembly build / browser import). No source code was
read, so "absent" means "not documented in those files".

## 1. Web emulators: what the successful ones do, and where POM2 stands

### Takeaway
Leading web emulators compete on four things: links that boot a disk, built-in
software catalogues, persistent storage, and an embed API. POM2 already has the
deep links (`?preset=`, `?disk=`, `?nodisk=1`, `?url=`), drag-drop and an
explicit file picker, and IDBFS automatic resume. It lacks an embed/postMessage
API, PWA/offline install, an in-browser software catalogue, multi-disk links,
and OPFS.

### Cited Findings
- **Apple2TS deep links** (README, 2026-11-18): disks load from the URL hash (`#disk1.woz,disk2.woz`). Per-drive params are `&s6d1=`, `&s6d2=`, `&s7d1=` (hard drive) and `&s2d1=`/`&s4d1=`, with aliases `&disk=` and `&harddrive=`. Multi-disk slots use `&s6d1_1=`, a `|label` suffix names a disk, `?machine=` picks the machine, and a **Link Builder UI** generates the links. — [ct6502/apple2ts](https://github.com/ct6502/apple2ts)
- **Apple2TS software browsing**: "Choose Disk Image" shows a **thumbnail catalog**. It also browses the **Internet Archive** (an Apple II games library, with favourites), browses **DemoZoo** with search and type filters, and includes a **4cade export catalog**. Archives (`.zip`, `.7z`, `.gz`) auto-extract. A multi-disk badge offers a quick-swap menu. Disks save to local storage, OneDrive or Google Drive. The UI has 13 languages via Weblate. Gamepads "will only work with a secure (https) context". — [ct6502/apple2ts](https://github.com/ct6502/apple2ts)
- Apple2TS's integrated **AI agent** can read screen text, CPU registers and memory, and manage breakpoints, with Claude, ChatGPT, Gemini, DeepSeek or Ollama as the provider. Copy screen is Alt+C and paste is Alt+V. — [apple2ts.com](https://apple2ts.com/); [GitHub](https://github.com/ct6502/apple2ts)
- **apple2js** README: disks load by drag-drop, and on iOS also from iCloud/Dropbox. Joystick goes through the Gamepad API. The README documents no URL parameters, no on-screen keyboard, no PWA and no accessibility. — [whscullin/apple2js](https://github.com/whscullin/apple2js)
- **Infinite Mac embedding** (launched 2025): an `/embed?...` URL is built with an HTML builder page. The embed page posts `emulator_loaded` / `emulator_exited` / `emulator_error` messages and screen updates to the parent page. The host page controls the resolution and sends input. SharedArrayBuffer can require COEP and/or `allow="cross-origin-isolated"` on the iframe. Safari has no SharedArrayBuffer inside iframes, so the embed falls back to a slower mode there. — [infinitemac.org/embed-docs](https://infinitemac.org/embed-docs); [persistent.info, 2025-07](https://blog.persistent.info/2025/07/infinite-mac-embedding.html)
- **Infinite Mac persistence** (2023): writes go to a disk image stored in **OPFS**, which replaced an IndexedDB export-on-shutdown. OPFS is unavailable in Safari private windows, so the site feature-detects it. A URL parameter downloads a specific library item for sharing (2024). — [persistent.info 2023-09](https://blog.persistent.info/2023/09/infinite-mac-improved-persistence.html); [persistent.info 2024-11](https://blog.persistent.info/2024/11/infinite-mac-macintosh-garden-library.html)
- **EmulatorJS**: a virtual-gamepad toggle for touch devices arrived in 4.0.7, and virtual gamepads for more systems plus `EJS_controlScheme` in 4.0.6. Layouts are configurable through `EJS_VirtualGamepadSettings`. The embed docs use `EJS_player`/`EJS_core`/`EJS_gameUrl` and recommend an iframe inside SPAs. An open issue (April 2025) reports that Android fullscreen forces landscape when embedded. — [EmulatorJS changelog](https://emulatorjs.org/docs/changelog/); [embed docs](https://emulatorjs.org/docs/embed/); [discussion #544](https://github.com/orgs/EmulatorJS/discussions/544); [issue #984](https://github.com/EmulatorJS/EmulatorJS/issues/984)
- **COOP/COEP on static hosts**: GitHub Pages cannot set headers, so a service-worker shim (coi-serviceworker) injects them and reloads the page once. It must be served from the page's own origin. COEP is `require-corp`, so cross-origin resources need CORS or CORP headers or they are blocked. — [aletheia-works/coi-serviceworker](https://github.com/aletheia-works/coi-serviceworker); [Wasmer docs](https://docs.wasmer.io/sdk/wasmer-js/how-to/coop-coep-headers/)
- **Emscripten `-sAUDIO_WORKLET`** depends on Wasm Workers and SharedArrayBuffer. A maintainer says it is "fundamentally linked" to SharedArrayBuffer, and without cross-origin isolation it fails with `SharedArrayBuffer is not defined`. — [Emscripten settings](https://emscripten.org/docs/tools_reference/settings_reference.html); [emscripten #22191](https://github.com/emscripten-core/emscripten/issues/22191)
- **WASMFS + OPFS vs IDBFS**: IDBFS sits on MEMFS, so every file is held in RAM and persistence needs `FS.syncfs` (or `autoPersist`). WASMFS/OPFS avoids whole-file buffering and needs no sync call. One report finds WASMFS+OPFS more than 2x slower than IDBFS for small (<512 B) I/O. WASMFS rules out the legacy FS backends. — [Emscripten FS API](https://emscripten.org/docs/api_reference/Filesystem-API.html); [emscripten #24639](https://github.com/emscripten-core/emscripten/issues/24639); [columbaengine](https://columbaengine.org/blog/wasmfs-opfs/)
- **Installability (PWA)** needs a web app manifest, a service worker and HTTPS. Service workers pre-cache versioned asset lists. The sources consulted put IndexedDB at "50 MB to GBs", a better fit than the Cache API for big payloads. These are generic (Blazor-oriented) guides, not web.dev. — [MS Learn, Blazor PWA](https://learn.microsoft.com/en-us/aspnet/core/blazor/progressive-web-app/?view=aspnetcore-10.0); [dev.to](https://dev.to/zeeshanali0704/frontend-system-design-offline-support-and-progressive-web-apps-pwas-4k8m)
- **POM2 today** (repo docs):
  - Drag-drop onto the canvas or an empty drive, plus File > Import disk and boot (WASM-001, implemented and CI-smoked 2026-10-23).
  - URL params `?preset=`, `?disk=`, `?nodisk=1`, and `?url=` for an http(s) image of at most 64 MiB, which needs CORS (`raw.githubusercontent.com` works). The downloaded copy lives in the tab only.
  - IDBFS automatic resume and session download.
  - Single-threaded build: no SharedArrayBuffer is needed, and the local server sends COOP/COEP anyway.
  - Audio buffer ladder of 2048 frames in the browser and 4096 on phones. The worklet is frozen (WASM-003), and its doc notes the worklet needs cross-origin isolation, which on GitHub Pages means a service-worker shim.
  - Touch input is frozen (WASM-002, UI-008).
  - archive.org has no CORS, so the browser bundle carries its own //c + //e ROMs.

  — docs/USER-GUIDE.md § WebAssembly build; docs/backlog/wasm.md; CLAUDE.md § Build & run

### Inferences
- POM2's `?url=` matches Apple2TS's core deep-link feature. The cheap gaps are:
  - a **Link Builder** (a dialog that writes the current preset and disk URL to the clipboard);
  - **multi-disk / per-drive** params (`s6d2=`, a 3.5" drive, HDV), so two-disk games and DIX-like setups can be linked;
  - a `|label`-style display name.

  Each reuses the existing `?url=` fetch path. Value is high and effort is small.
- An **embed mode** is cheap if modelled on Infinite Mac: `?embed=1` hides the menu and docking and shows the screen only (close to kiosk), plus `postMessage` events (`loaded`, `error`, `exited`). It would let Apple II authors (pom2games, French Touch, 4am's pages) put a playable POM2 on their own sites. The single-threaded build avoids the SharedArrayBuffer-in-iframe limit Infinite Mac hits on Safari. Value is medium to high and effort is small to medium.
- **PWA/offline**: a manifest plus a service worker that pre-caches the `.wasm`/`.data` packfile would make the GitHub Pages demo installable and offline-capable. It also opens the door to the coi-serviceworker shim if WASM-003 is ever unfrozen, since the same SW can carry both. Risk: COEP `require-corp` could break `?url=` downloads from hosts that send no CORP/CORS headers. raw.githubusercontent.com sends CORS, but each host would need testing. Value is medium and effort is small to medium.
- **OPFS**: IDBFS keeps whole files in RAM. For 32 MiB HDV images (A2FileCmd, Total Replay) that duplicates memory and makes `syncfs` writes coarse. OPFS via WASMFS is Emscripten's direction, but it is all-or-nothing (no other legacy FS backends), it has a reported small-I/O regression, and it is missing in Safari private windows. Treat it as a measured experiment, not a migration: its value is medium, its effort medium to high, and its risk is to core criterion 3, user files.

### Gaps
- I did not fetch the pages for v86, js-dos, the Internet Archive's Emularity, RetroArch web or Clock Signal web, so their feature sets are not cited here.
- I did not verify how Apple2TS reaches the Internet Archive from the browser, given that archive.org lacks CORS (the CLAUDE.md claim). It could be a proxy or a snapshot it hosts. That matters for POM2's browser-side library.
- The docs I read do not say whether the Gamepad API works in POM2's browser build. The input backlog repeatedly states "browser build not exercised", and Apple2TS notes gamepads need https, which GitHub Pages provides.
- I found no measured latency comparison between Emscripten's AudioWorklet and miniaudio's default Web Audio path.

## 2. Mobile and touch

### Takeaway
Touch play matters for a browser emulator that opens on phones, but the Apple
II mobile field is thin. Apple2ix is the only dedicated touch-first Android
app found, and it is old. Apple2TS has a basic touch keyboard, and EmulatorJS
shows the standard pattern: an automatic virtual gamepad with configurable
layouts. POM2's touch work is frozen (WASM-002, UI-008), but its kiosk on-screen
keyboard (F2) and D-pad-navigable menus are a reusable base.

### Cited Findings
- **Apple2ix (Android)**: a configurable touch joystick that generates axis and button events, a keypad mode that sends keystrokes instead, and an on-screen soft keyboard. Only Android was officially released. The minimum Android version is stated as 2.3.3 in one place and 4.0 in another, an internal contradiction. Activity dates from about 2015. — [A2Central 2015](https://a2central.com/2015/12/apple2ix-for-android/); [deadc0de.org](https://deadc0de.org/apple2ix/android/)
- **Apple2TS** on-screen keyboard: "touch key once to enable it then touch the desired letter key", with joystick keys mapped to the numpad. — [apple2ts.com](https://apple2ts.com/) (via search summary)
- **EmulatorJS** virtual gamepad: configurable layouts, and on-screen controls reportedly appear automatically when no gamepad is detected. That last point comes from a third-party guide and is unverified against the official docs. — [EmulatorJS changelog](https://emulatorjs.org/docs/changelog/); [tech-insider guide](https://tech-insider.org/emulatorjs-pokemon-browser-setup-2026/)
- **A2io** is a Bluetooth game-port receiver for real Apple IIs. It turns a phone into a virtual paddle, gamepad or motion controller (iOS 13+, Android 9+). It is hardware, not an emulator, but it shows demand for phone-as-controller. — [8bitreality.com](https://8bitreality.com/)
- **POM2 today**:
  - The README says the browser opens a PAL //c with an MB4c.
  - The kiosk has an F1/Start game menu and an F2/Select on-screen keyboard, navigated with arrows or the D-pad.
  - WASM-002 (touch to mouse via a JS wrapper) and UI-008 (ImGui twin thumb-sticks plus Open/Solid-Apple, "2 d") are both frozen and need "a named software requirement or an explicit request".

  — README.md; docs/USER-GUIDE.md § kiosk; docs/backlog/wasm.md; docs/backlog/ui-debugger.md

### Inferences
- The cheapest mobile win reuses the kiosk overlay: on a coarse-pointer device (`matchMedia('(pointer: coarse)')`), start in kiosk/embed layout, map a tap to the F2 keyboard, and draw a translucent stick plus two fire buttons that feed the existing keyboard-joystick / paddle path (INPUT-004 policy). Unfreezing requires naming software. Candidates are the default browser disk itself (DIX, which needs only keys) and the bundled Dirtbike / ChromaBreak / Micro-Sokoban titles, which are POM2's own and need arrows/fire.
- A native iOS/Android app is not justified. Apple2ix's thin history and Apple2TS being web-only suggest the browser is the mobile channel for Apple II.

### Gaps
- I found no 2025-2026 release of any native Apple II emulator for iOS or Android (ActiveGS's current status was not checked). Mobile Safari audio unlock and fullscreen behaviour for POM2 is not documented.

## 3. Accessibility

### Takeaway
No surveyed Apple II emulator documents screen-reader support. Dear ImGui
exposes nothing to assistive technology: AccessKit integration is an open
request, not a feature. POM2's realistic accessibility lever is its existing
screen-text decoder (File > Copy screen text, `GET /screen/text`, headless
`--screen-text`). Wiring that to the OS text-to-speech engine, or to a hidden
ARIA live region in the browser, would make text-mode software usable by blind
users without touching ImGui. Interface zoom (75-250 %) already exists.

### Cited Findings
- Dear ImGui has "no current accessibility implementation". The proposed route is an "accessibility cmdlist" mapped onto AccessKit (issues #8022 and #4122). NVDA and Narrator read nothing from an ImGui menu (#7131). One downstream project (f3d) concluded there is little to do until ImGui supports AccessKit. — [imgui #8022](https://github.com/ocornut/imgui/issues/8022); [imgui #7131](https://github.com/ocornut/imgui/issues/7131); [f3d #2339](https://github.com/f3d-app/f3d/issues/2339)
- An issue opened 2026-11-10 proposes collecting each frame's labelled interactive items, possibly through the ImGui test-engine item hooks, and exposing them through each platform's accessibility API. — [dunkbing/mydear #21](https://github.com/dunkbing/mydear/issues/21)
- AccessKit "is still early" and may not support widgets such as tree views (a forum opinion). — [Ziggit](https://ziggit.dev/t/accessible-immediate-mode-guis/12210)
- No speech or screen-reader feature is documented for Apple2TS. Its AI agent and Alt+C copy-screen are the closest things. — [ct6502/apple2ts](https://github.com/ct6502/apple2ts)
- **POM2 today**:
  - UI-011 (completed 2026-11-06): one RAM decoder drives Copy screen text, `/screen/text` and `--screen-text`. It handles 40/80 columns and mixed mode, and returns empty output in pure graphics.
  - Interface zoom runs from 75 % to 250 % (USER-GUIDE ~l.155).
  - The kiosk menus are arrow and D-pad navigable.
  - The pointer-free "Keyboard joystick" exists.

  — docs/backlog/ui-debugger.md; docs/USER-GUIDE.md

### Inferences
- **"Speak screen" / "announce changes"** (value high for the few users concerned, effort small to medium):
  - On desktop, diff the decoded text between frames and send new lines to the platform TTS: `NSSpeechSynthesizer`/AVSpeech on macOS, SAPI on Windows, speech-dispatcher on Linux.
  - In the browser, write the diff into an `aria-live="polite"` DOM element. The user's own screen reader then voices it, and POM2 never has to bundle TTS. A `speechSynthesis` fallback is optional.
  - This is host-side, so the evidence-grade rule does not apply. A hotkey plus a setting would keep it opt-in.
- **Keyboard-only UI**: ImGui's `ImGuiConfigFlags_NavEnableKeyboard` provides Tab/arrow navigation of the panels, and POM2 already routes a gamepad through menus. Whether the desktop enables keyboard nav was not checked, since I read no source. It costs at most a setting.
- **High-contrast theme**: a contrast variant of `Pom2Theme`, together with the existing zoom, is a cheap addition (small). There is no evidence of user demand.
- A full AccessKit bridge for ImGui widgets is a research project upstream. Do not schedule it.

### Gaps
- I found no source documenting requests from blind retro-computing users specific to Apple II emulators (for example on r/apple2 or AppleFritter), and no source on AppleWin speech features. Both remain unverified.

## 4. Distribution channels and update notice

### Takeaway
POM2 ships AppImages (x86-64, aarch64, two Pi variants), a universal `.dmg`, a
Windows `.zip` and a self-host WASM zip, with file associations implemented
(UI-010). The 2026 landscape changed in one important way: since 2026-09-01
the **official Homebrew cask repository disables casks that fail Gatekeeper**,
so an ad-hoc-signed POM2 cannot go there. A personal tap remains allowed. On
Windows, **SignPath Foundation** offers free OV signing to OSS projects. It
removes "unknown publisher" but does not instantly clear SmartScreen. The
low-cost reach channels are Flathub, a personal Homebrew tap, Scoop/winget
manifests, and an AUR `-bin` package.

### Cited Findings
- Homebrew: "starting September 1, 2026, casks that fail Gatekeeper checks will be disabled", in the main cask repo only. Homebrew 5.0 (November 2025) removed `--no-quarantine`. Users "can still install unsigned apps from their own taps". One discussion counts 387 of 7,624 casks failing. A third-party blog counts 598 of 7,824 disabled, a figure unverified against any official source. — [Homebrew discussion #6334](https://github.com/orgs/Homebrew/discussions/6334); [#6482](https://github.com/orgs/Homebrew/discussions/6482); [HN](https://news.ycombinator.com/item?id=45907259); [1dot.ai](https://1dot.ai/blog/glance-quicklook-alternative-disabled-2026)
- **SignPath Foundation** signing is free for OSS. It requires reputation, an OSI licence, MFA, a published code-signing policy page and manual approval of each signing. The binaries show **"SignPath Foundation"** as publisher. Microsoft describes it as OV-level, and SmartScreen reputation still builds over time. A claim that it gives EV-like instant trust contradicts Microsoft's description. — [Microsoft Learn: code signing options](https://learn.microsoft.com/en-us/windows/apps/package-and-deploy/code-signing-options); [signpath.org](https://signpath.org/); [example issue](https://github.com/Enard52/NEXUS/issues/73)
- **Flathub** hosts emulators of the same kind, for example Basilisk II (`net.cebix.basilisk`, x86_64 + aarch64) and RetroArch. — [Flathub Basilisk II](https://flathub.org/en/apps/net.cebix.basilisk); [Flathub RetroArch](https://flathub.org/en/apps/org.libretro.RetroArch)
- **POM2 today**:
  - The packages are as listed above. File associations exist as `Info.plist` (Alternate rank), `.desktop` + MIME on Linux, and an opt-in `FileAssociations.ps1` on Windows (UI-010; installed-package checks pending).
  - macOS notarization is deferred by decision (RELEASE-011, 2026-11-02), and Windows signing is "undecided".
  - An opt-in "notice of a new release, no download, no install" is listed as a *possibility* (medium).
  - `packaging/bundle.manifest` is the payload source of truth, and desktop packages carry no ROM.

  — README.md; docs/backlog/ui-debugger.md; docs/backlog/release-1.0.md; docs/backlog/possibilities.md; CLAUDE.md

### Inferences
- **Windows**: apply to SignPath Foundation now. It costs nothing and helps with AV false positives and the "unknown publisher" prompt. That makes it the best value-to-effort answer to RELEASE-011's "Windows undecided". Microsoft's Azure Artifact/Trusted Signing is a paid alternative and its eligibility was not checked here.
- **macOS without notarization**:
  - Keep the release-notes warning.
  - Publish a personal tap `habib256/homebrew-pom2` (the official cask is closed to POM2).
  - Optionally provide a Homebrew *formula* that builds from source, since Gatekeeper does not quarantine a locally built binary. That last point is my inference and needs checking.
- **Linux**: a Flathub manifest (GLFW/OpenGL/ALSA-Pulse, network for the ROM download, `--filesystem=home` or portals for disk images) gives discoverability and updates. The Flathub/AppImage relationship for POM2 is a policy choice, not a technical one. An AUR `pom2-bin` wrapping the AppImage is a few lines. Both are small to medium.
- **Windows packaging**: Scoop and winget manifests can point at the existing zip. Winget may flag unsigned binaries; this is unverified.
- **Update notice**: the opt-in possibility already in the backlog is the right scope. Sparkle/WinSparkle auto-install is not, because unsigned updates are a security hazard and Sparkle expects signed builds; that point is unverified here. A "What's new" panel showing `docs/releases/v<x>.md` on the first launch after an upgrade is a cheap offline variant of the same idea.
- **Reproducible builds** are already release criterion 3 ("builds reproducibly from a clean checkout"). Bit-for-bit reproducibility was not researched.

### Gaps
- Not checked: winget/Scoop policies on unsigned binaries, Chocolatey, Snap, Steam or itch.io terms for a GPL emulator that downloads ROMs, current Flathub policy on apps that download copyrighted firmware at runtime, and the Sparkle signing requirement.

## 5. Integration: libretro, shaders, RetroAchievements, launchers, Discord

### Takeaway
The only libretro Apple II core is **AppleWin**. It has no //c, no achievements
and no memory monitoring. The only RetroAchievements-supported Apple II
emulator is the standalone **RAppleWin**. A POM2 libretro core would be the
only //c, //c+ and PAL Apple II in RetroArch and frontends such as
ES-DE/RetroDECK/RetroBat. It is a large project, though, and conflicts with
POM2's ImGui-centred UI (Slot Config, Disk Library). Slang shaders via
librashader are feasible on desktop (OpenGL 3.3+) but duplicate POM2's core
composite pipeline. Discord Rich Presence is cheap, low-value polish.

### Cited Findings
- **libretro AppleWin core** (docs page dated 2026-10-22):
  - Models: ][, ][+, J-Plus, //e (unenhanced and enhanced), Pravets, Base64A and TK3000. **No //c.**
  - Formats: woz, dsk, po, nib, 2mg, hdv, zip, gz, m3u and others.
  - Save states, rewind and Disk Control are supported. **Achievements, Memory Monitoring and Cheats are unsupported.**

  — [libretro docs: AppleWin](https://docs.libretro.com/library/applewin/); [core info](https://github.com/libretro/libretro-core-info/blob/master/applewin_libretro.info)
- RetroDECK issue (July 2025): the AppleWin libretro build "appears to be in a usable state", with an upstream merge in progress, and a request to improve Apple II support in ES-DE. — [RetroDECK #1174](https://github.com/RetroDECK/RetroDECK/issues/1174)
- RetroBat lists applewin, mednafen, bizhawk, libretro:applewin, libretro:mame and mame for Apple II. — [RetroBat wiki](https://wiki.retrobat.org/systems-and-emulators/supported-game-systems/home-computer/apple/apple-ii)
- **RetroAchievements**: RAppleWin (an AppleWin fork) is the only supported Apple II emulator. The BizHawk core was refused partly for lacking WOZ support. An Apple II DevJam ran in March 2025. A forum user notes there is no Linux build with RA support. — [RA emulator support](https://docs.retroachievements.org/general/emulator-support-and-issues.html); [RA unsupported cores](https://docs.retroachievements.org/developer-docs/unsupported-emulators-and-cores.html); [RA forum 33705](https://retroachievements.org/forums/topic/33705); [DevJam](https://retroachievements.org/forums/topic/30138); [Steam Deck thread](https://retroachievements.org/forums/topic/31582?comment=299231)
- POM2's own backlog lists RetroAchievements as "not for now". It needs the RA team's approval, and its hardcore mode forbids rewind, state loads and `POST /mem` writes. — docs/backlog/possibilities.md § game companions
- **librashader**:
  - Runtimes: OpenGL 3.3+ and 4.6 (GL2 unsupported), plus others.
  - C API via a single-header dynamic loader (`librashader_ld`) for `.dll`/`.so`/`.dylib`, with `.slangp` presets.
  - Shader packs are Rust-API-only.
  - One emulator vendored the 0.12.1 C header with OpenGL ES.

  — [SnowflakePowered/librashader](https://github.com/SnowflakePowered/librashader); [CLI.md](https://github.com/SnowflakePowered/librashader/blob/master/CLI.md); [goosestation PR #56](https://github.com/ilyalissoboi/goosestation/pull/56)
- **Discord Rich Presence**: PCSX2 added it to its Qt builds, toggled in Interface settings (2022). Showing the game *title* is a later PR (#15085), and its merge status was not confirmed. — [PCSX2 on X](https://x.com/PCSX2/status/1576260840122068994); [PCSX2 PR #15085](https://github.com/PCSX2/pcsx2/pull/15085)
- **POM2 today**:
  - Its own CRT stack has per-monitor presets.
  - The composite OpenEmulator pipeline is *core* and release-blocking.
  - It has a C++ SDK facade (`pom2_corpus` boots through it), `pom2_headless`, and a loopback AI-control HTTP API.

  — CLAUDE.md; docs/decisions/project-scope.md

### Inferences
- **libretro core** (value medium to high for reach, effort high):
  - The SDK facade and `pom2_headless` show that the machine already runs without ImGui. A core would need:
    - `retro_run` driving one frame;
    - video from the CPU renderer (the GPU OE pipeline would need `retro_hw_render`);
    - audio from the mixer;
    - core options for profile and slots;
    - `.m3u` for disk swap;
    - a ROM path through RetroArch's `system/` directory, which fits POM2's SHA-256 catalogue.
  - Distinctive offer: //c, //c+, PAL and Le Chat Mauve. It should go after 1.0 and needs an explicit scope decision. The project-scope file has no row for it.
- **RetroAchievements**: following the backlog, keep it out. It needs RA approval and a hardcore mode that disables rewind, state loads and memory writes. The libretro core would be the natural future carrier (rcheevos memory map), not the standalone app.
- **Slang presets via librashader**: as an optional, desktop-only "user shader" slot after the CRT glass pass, it would give access to the RetroArch shader ecosystem (crt-royale and so on). Costs: a Rust-built dependency, no WebGL story (unverified), and overlap with DISPLAY-010 and the per-monitor CRT presets. Value is low to medium and effort medium. It should not touch the core composite path.
- **Launchers**: LaunchBox, ES-DE and Pegasus need only a stable CLI. POM2 has `POM2 [--kiosk] [--preset X] <disk>`. Documenting a one-line "front-end recipe" (kiosk plus preset, ESC or F1 to exit) is a docs-only task. Adding a POM2 entry to ES-DE's `es_find_rules` would need a PR upstream.
- **Discord RPC**: small, but it means a network/IPC dependency and needs the title of the running disk, which POM2 has only as a file name. Its value for an Apple II emulator is low. Skip it unless requested.

### Gaps
- I could not check ES-DE's `es_systems.xml` apple2 entries or LaunchBox's Apple II emulator list directly; the search returned no ES-DE source. Whether a Discord RPC SDK is still maintained by Discord was not verified.

## 6. Onboarding and built-in software library

### Takeaway
The best-loved web emulators turn "find a disk" into a click: Apple2TS with
Internet Archive, DemoZoo and 4cade catalogues, and Infinite Mac with its
Macintosh Garden library plus shareable item links. POM2 has a good
first-launch path (ROM download offer, Welcome panel, five bundled disks,
F11-to-BASIC hint, Disk Library with search) but no remote catalogue. The
richest legal candidate is **Total Replay** (MIT code, archive.org, 32 MB HDV).
Its game payloads are third-party, though, which conflicts with POM2's "no
third-party disk in repo or package" rule unless it is fetched at the user's
request, the way ROMs are.

### Cited Findings
- **Total Replay** on archive.org: v6.1, released 2026-08-11, one 32 MB bootable hard-disk image. It runs on any Apple ][ with 64K and Applesoft, and "in all major emulators". The 4cade code is MIT-licensed. v6.0 had 519 games and v5.2 had 502. — [archive.org/details/TotalReplay](https://archive.org/details/TotalReplay); [a2-4am/4cade](https://github.com/a2-4am/4cade); [4am on Mastodon](https://mastodon.social/@a2_4am/116692026599759651)
- **Apple2TS**: thumbnail catalogue, Internet Archive library with favourites, DemoZoo search, and a 4cade catalogue (§1). **Infinite Mac**: Macintosh Garden library with a URL parameter per item (§1).
- **POM2 today**:
  - The first launch offers the ROM download (archive.org `pom2_firm`, RetroBIOS fallback).
  - UI-013 shows missing-firmware guidance on the machine screen.
  - The Welcome panel exists. The Disk Library has five bundled disks, search/sort and "All media".
  - UI-009 thumbnails need a decision: cover art or captured screen.
  - The desktop accepts an http(s) URL, a `.zip`/`.gz` or `tnfs://`, cached in `media_cache`.
  - UI-004 guided tutorials are frozen.
  - The "offer DOS 3.3 System Master/ProDOS download" possibility is blocked on a licence decision.

  — README.md; CLAUDE.md; docs/backlog/ui-debugger.md; docs/backlog/possibilities.md

### Inferences
- **"Get Total Replay" button** in the Disk Library, desktop only: download from archive.org on an explicit click with a SHA-256 gate, into `media_cache`, then auto-plug HDV and boot. It mirrors the existing ROM-offer pattern and the A2FileCmd on-demand download, and turns POM2 into "500 games in one click". It needs a project decision on third-party disks fetched at user request, the same reasoning as ROMs. Value is high and effort small to medium.
- **Curated online catalogue** (a static JSON of title, URL, SHA-256, required profile and slots, a screenshot), read from POM2's own GitHub repo. It would cover the author's GPL games, DIX, and links to 4am/Asimov items. It also resolves UI-009, because each entry carries its screenshot, and it can drive the browser through `?url=` where the hosts send CORS. Value is medium to high and effort medium.
- **Per-disk profile hints**: Apple2TS's link builder and POM2's "Needs" column in the bundled-disk table could become machine-readable metadata, so that booting DIX switches to //e PAL + Mockingboard automatically. Value is medium and effort small.

### Gaps
- I did not verify the exact Total Replay file names or licence wording on the archive.org item, or whether archive.org serves that item with CORS for the browser build.
- The legal status of redistributing or deep-linking the cracked commercial titles inside Total Replay was not researched. That is a decision for the maintainer.

## 7. Prioritised improvement list (value to effort), mapped to POM2 state

### Takeaway
The highest-value, lowest-effort items all extend what POM2 already has:
- the `?url=` deep links (link builder, multi-drive);
- the kiosk overlay (embed mode, touch);
- the screen-text decoder (speech);
- the ROM-download pattern (Total Replay and a catalogue);
- free or own-channel distribution (SignPath, a Homebrew tap, Flathub).

The big-ticket item is a libretro core.

### Cited Findings
All rows are backed by the citations in §§1-6. "State" comes from the POM2 docs
read on 2026-11-18.

| # | Improvement | POM2 state | Value | Effort | Notes |
|---|---|---|---|---|---|
| 1 | "Copy link to this setup" (link builder) + per-drive URL params (`d2=`, 3.5", HDV) + display label | Partial: `?preset/disk/nodisk/url` exist | High | Small | Model: Apple2TS `s6d1/s6d2/s7d1`, Link Builder |
| 2 | Speak-screen / ARIA live region fed by the existing screen-text decoder | Absent (decoder exists, UI-011) | High (for blind users) | Small-Med | ImGui itself cannot be made screen-readable today |
| 3 | Windows signing via SignPath Foundation | Absent (RELEASE-011 "Windows undecided") | Med-High | Small (+ approval) | Publisher shows "SignPath Foundation"; SmartScreen still builds reputation |
| 4 | Personal Homebrew tap; AUR `-bin`; Scoop/winget manifests | Absent | Medium | Small each | Official homebrew/cask closed to failing-Gatekeeper casks since 2026-09-01 |
| 5 | Embed mode `?embed=1` + `postMessage` events | Absent | Med-High | Small-Med | Model: Infinite Mac `/embed`; single-thread build avoids Safari's SharedArrayBuffer-in-iframe limit |
| 6 | "Get Total Replay" one-click (desktop), SHA-gated | Absent; pattern exists (ROM offer, A2FileCmd download) | High | Small-Med | Needs scope decision on third-party disks |
| 7 | Curated online catalogue with screenshots (also settles UI-009) | Absent; UI-009 needs decision | Med-High | Medium | Apple2TS IA/DemoZoo/4cade catalogues |
| 8 | PWA manifest + offline service worker for the GitHub Pages demo | Absent (not documented) | Medium | Small-Med | Same SW could host coi-serviceworker later |
| 9 | Touch overlay (stick, 2 fire, tap for F2 keyboard) on coarse pointers | Backlog, frozen (WASM-002, UI-008) | Medium | Medium | Name software to unfreeze: bundled Dirtbike/ChromaBreak/Sokoban |
| 10 | Flathub package | Absent | Medium | Medium | Review policy on runtime ROM download unverified |
| 11 | "What's new" panel on first launch after upgrade (offline); opt-in release notice | Possibility (notice) | Low-Med | Small | No auto-install (unsigned) |
| 12 | High-contrast theme; confirm ImGui keyboard nav | Partial (zoom 75-250 %, kiosk D-pad nav) | Low-Med | Small | |
| 13 | AudioWorklet (`-sAUDIO_WORKLET` + Wasm Workers + coi shim) | Backlog, frozen (WASM-003) | Medium | Med-High | Needs cross-origin isolation; COEP may break `?url=` hosts lacking CORS/CORP |
| 14 | OPFS via WASMFS for large HDV persistence | Absent (IDBFS) | Medium | Med-High | All-or-nothing FS switch; small-I/O perf report; core criterion 3 risk |
| 15 | libretro core (//c, //c+, PAL unique in RetroArch) | Absent; no scope row | Med-High (reach) | High | Only AppleWin core exists, no //c; post-1.0 |
| 16 | librashader `.slangp` user-shader slot (desktop) | Absent; own CRT stack | Low-Med | Medium | Don't touch core composite path |
| 17 | Front-end recipe docs (ES-DE / LaunchBox / Pegasus) | Partial (CLI + kiosk exist) | Low-Med | Tiny | Docs-only |
| 18 | RetroAchievements | Possibility, "not for now" | Low (now) | High + RA approval | Only RAppleWin supported; hardcore mode forbids rewind/state/mem writes |
| 19 | Discord Rich Presence | Absent | Low | Small | Skip unless requested |

### Inferences
- Items 1, 2, 3, 4, 5 and 17 can be done without touching any *core* subsystem (scope ruling), so they carry no release risk.
- Items 13 and 14 touch the browser audio and persistence paths. Item 14 sits in core criterion 3 (user files) and needs goldens before any change.
- Item 15 is the only one that changes POM2's audience materially and needs a written scope decision first.

### Gaps
- These notes have no measured user-demand data (download counts, issue requests) to weight the "Value" column. The values are reasoned from the competitors' feature sets.
- The browser gamepad, the desktop ImGui keyboard nav and any PWA artifacts were not verified, because no source code was read.
