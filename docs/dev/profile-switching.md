# Profile switching

In what order does a change of machine rebuild everything, and why in that order?

Files: `src/ProfileSwitch.h/.cpp`, `src/SystemProfile.h/.cpp`, `src/SlotConfigurationCoordinator.cpp`, `src/MainWindow_SlotConfig.cpp`, `src/CliDispatcher.cpp` (`parsePresetName`)

The profiles, their ROM probes, default and built-in slots: [machine reference](../machine-reference.md#system-profiles).
//c-class ROM banks, MIG and IWM mode: [profile-iic-rom-mig.md](profile-iic-rom-mig.md).

## The transaction

`MainWindow::applyProfile(SystemProfile)` → `applyProfileTransaction` → `pom2::switchProfile`. A switch is a **full cold reset**.

- `ProfileSwitch` is the machine half (TODO G5-6), with no ImGui and no GLFW. The window supplies `ProfileSwitchHooks` (its card
  composer, the display's aux memory, the rebuild coordinator, the deferred host endpoints) and keeps the title, the ROM
  panel fields and the AI server label.
- `ProfileSwitch.h` lists the order: **it is the contract**. "Step N" anywhere in the code or the docs is this numbering:

| Step | What |
|---|---|
| (before) | Read and validate the candidate main ROM through an isolated `Memory`. Missing or unreadable firmware refuses the switch: a failed load must not keep the outgoing ROM under a new profile. `Memory::AppleIIRomImage` keeps the bytes until step 5, so installation does not reopen a path that may have changed during the flush |
| (before) | Flush the outgoing media (the worker is already stopped). A refused flush ends the switch with nothing changed |
| 0 | `afterFlush`: stop the host workers (FujiNet links, SSC listeners) and commit `activeProfile`, **before** step 7, which reads it to force the built-in slots |
| 1 | Clear the rewind ring: it recorded the previous machine |
| 2 | Snapshot the mounted media for step 8 |
| 3 | `beginLocked`: tear down the slot cards under the state lock |
| 4 | Cold memory: **`setIIEMode(...)` first** (so `clearRam()` sees the right aux configuration and step 5 lands in the right map), RamWorks banks, wipe RAM/aux/LC, reset the soft switches |
| 5 | Main ROM, with `pickLower16KFor32K` on the //c and //c+ |
| 6 | Character ROM: the toolbar's `charRomLocale` wins over the profile probe |
| 6b | CPU mode, before the slot rebuild ([below](#step-6b-the-cpu-mode-comes-before-the-slots)) |
| 7 | `plugSlots`: slots from the settings, built-in slots overriding `slot_N_card` |
| 7a | `afterPlug`, lock released: deferred host endpoints |
| 8 | Re-mount the media of step 2 (not a loaded session's: the user's own startup disks come from the keys) |
| 10 | Default cycles a frame + `setVideoStandard()` + `installSocketAccelerator()` (the //c Plus's own Zip, the user's Zip Chip / FASTChip, or none) + the snapshot machine identity |
| 11 | `hardReset()`, restart the worker |
| 12 | Persist `system_profile`; skipped when `settingsReadOnly()` (kiosk), and when the start-up or Reload ROM restores a profile nobody picked |
| 13 | `publishLocked`; then the window refreshes the title, the ROM panel fields and the AI server's profile label |

There is no step 9.

CLI `--preset` takes the same path, after the ROM auto-probe, and wins over it. `parsePresetName` has every alias:

| Canonical | Aliases |
|---|---|
| `ii`, `ii+` | `apple2`; `apple2plus` |
| `iie-u` | `iieunenhanced`, `apple2e-1983`, `//e-u` |
| `iie` | `apple2e`, `//e` |
| `iic`, `iic+` | `apple2c`, `//c`; `apple2cplus`, `//c+` |
| `iie-u-pal` | `iieupal`, `iie-unenh-pal`, `//e-u-pal`, `apple2e-1983-pal`, `frenchtouch` |
| `iie-pal` | `iiepal`, `apple2e-pal`, `//e-pal` |
| `iic-pal` | `iicpal`, `apple2c-pal`, `//c-pal`, `chatmauve` |

## Step 6b: the CPU mode comes before the slots

- `resolveCpuModeSetting` is the `cpu_mode_override` policy (`auto|nmos|65c02`, clamped on //c-class), shared with
  `MainWindow::resolveCpuMode`.
- `plugSlotsFromSettings` asks the live CPU whether it is a 65C02, and `SlotCardFactory` picks the CFFA firmware from the
  answer: `cffa20ee02.bin` for a 6502, `cffa20eec02.bin` for a 65C02 (1979 of 4096 bytes differ). Set after the rebuild, the
  answer would be the OUTGOING machine's.
- A 6502 refuses the 65C02 build: 30 65C02-only opcodes on its boot path ([C] traced 2026-12-22). A 65C02 falls back to the
  6502 build.
- A live change of CPU kind with a CFFA plugged rebuilds the slots: `pom2::applyCpuModeSetting` →
  `SlotPeripheral::firmwareDependsOnCpu`.

## Step 10: the clocks

`setVideoStandard` computes `emulatedCpuClockHz()` = the standard's clock × `baseCyclesPerFrame / vt.cyclesPerFrame` (the ratio taken
as 1 under MAX and above `kHostPacingSoundCeiling`, `budgetIsUnpaced`; exactly 1 on every stock profile) and hands it to
the speaker, cassette, floppy sounds and every slot card. The Slot Config re-plug reads the same value, and the toolbar's
1× bucket is the profile's stock budget. The //c+'s 4× is a `ZipChip` that reaches the fan-out through
`applyAcceleratorClock`, which also sets `Memory::setVideoClockRatio(1 / mul)`: the beam keeps the crystal's time.
See [clock-threading.md](clock-threading.md#clock-sources). Pinned by `device_clock_fanout`, `slot_card_factory`.

## Fresh-install default: `iie-pal`

With no `system_profile` key, `MainWindow`'s constructor passes `"iie-pal"` as the *default value* of that `getString`;
it does **not** initialise `activeProfile` to it. `activeProfile` comes from the ROM auto-probe (//e if an //e ROM resolved,
else II+), and `applyProfile` runs only when the resolved key **differs** from the probe. `applyProfile` is what installs the
PAL video standard, the 20280-cycle budget and the `setCpuClock` sweep.

**Trap**: setting `activeProfile = AppleIIePAL` directly skips all that and leaves a //e at 60 Hz while the UI says PAL.

`MainWindow::restoreStartupProfile` (`MainWindow_Startup.cpp`): with no //e ROM the default follows
`defaultProfileForRoms`: the ][+ if its ROM loads, else `iic-pal` if the //c firmware does (a fresh package; `otherOnly`), else
any machine that loads, else the auto-probe.
`--ii-plus` wins over all of them. It is a restore, so the key is not written.

The default slot map is `kDefaultCards[]` in `SlotConfigurationCoordinator.cpp`, consumed by its `resolve()`, applied by
`MainWindow::plugSlotsFromSettings`; any `slot_N_card` key overrides it. **Slot 3 is empty by design**: a //e's 80 columns are
internal (`$C300` firmware + the AUX ext80, both under `iieMode`), and a card there fights the SLOTC3ROM switch.
The legacy `clock_card_enable=false` opt-out in `resolve` is unreachable: it fires only when `slot_4_card` is absent, and the
plan then holds the default `mouseaw`, never `clock`.

## Built-in slots (`ProfileConfig::builtInSlots`)

`std::array<std::optional<BuiltInSlot>, 8>` per profile (`SystemProfile.cpp`).

- //c and //c+: sl1 + sl2 `ssc` (the two on-board serial ports), sl4 `iicmouse` (native IOU mouse, firmware at `$C400` on the
  //c, `$C700` on the //c+), sl5 `smartport35`, sl6 `diskii`. sl3 and sl7 stay free; the //c PAL profile also locks sl7 to
  `chatmauve`.
- `plugSlotsFromSettings` forces the card whatever `slot_N_card` says; `renderSlotConfigPanel` shows the row disabled with a
  "built-in" badge.

## Tests

| Test | Pins |
|---|---|
| `profile_switch` | the step order and the steps that can lose something, across //e → //c → //c PAL → //e, a refused flush, `persist=false` |
| `system_profile_smoke` | `SystemProfile`; `testBuiltInSlots`, `testIicRomBankSwitch`, `testIicInternalRomAlwaysMapped` |
| `device_clock_fanout`, `slot_card_factory` | the clocks and the firmware choice above |
