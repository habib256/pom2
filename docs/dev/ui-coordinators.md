# The UI coordinators

Which `pom2::*Coordinator` holds which host policy, so that it is reachable from a headless test and cannot reach ImGui.

Files: `src/*Coordinator.h`, `src/*Coordinator.cpp`, `src/SlotConfigurationCoordinator_Build.cpp`, `src/StorageCoordinator_*.cpp`, `src/SlotRestart.cpp`

**None of them owns a card**: `SlotBus` does, and a coordinator that needs one
re-resolves it under `lockState()` at the moment it acts. That is the rule that
survives a topology rebuild.

## Slots

**`SlotConfigurationCoordinator`**: the two *non-topology* configuration values,
`effectivePlan_` (the settings after profile fixtures and the multi-instance
policy) and `draft_` (staged UI edits, never applied implicitly). Owns
`kDefaultCards[]` and `isMultiInstance`. SlotBus stays the sole authority for
what is actually plugged.

`SlotConfigurationCoordinator_Build.cpp` owns `buildResolvedPlan`, in this order:

1. dispatch resolved cards;
2. eligible Premium auxiliary card;
3. runtime overlays;
4. media restoration against the finished topology;
5. fresh paced/machine/crystal clock fan-out (including slot zero).

MainWindow supplies per-card UI and transport wiring; the same composition
policy runs headlessly in `slot_configuration_build`. Media reads keep the
stopped-worker rebuild exception; the StateAccess argument proves ownership of
the machine lock.

**`SlotRebuildCoordinator`**: the *sequencing* of a topology rebuild, a `Phase`
state machine (Stable / Prepared / WorkersStopped / Rebuilding) plus eight
`Hooks`.

- Host network workers (FujiNet link, SSC telnet) are joined in
  `stopHostWorkers` **with the machine lock released**; `beginLocked` then
  detaches consumers and clears the SlotBus. It exists to make it impossible to
  clear the bus before those joins, or to publish AI endpoints before the
  replacement topology is coherent.
- An exception in the middle is recovered by `abandonLocked` (back to Stable,
  endpoints published again), which `MainWindow`'s two rebuild entry points call
  before reporting the failure with the machine paused.
- `restartSlots` (`SlotRestart.cpp`) drives this sequence when the profile stays
  the same. It refuses to discard embedded media, flushes before taking the
  mount snapshot and restores the user's startup paths after a session rebuild.
  A staged plan takes precedence over the live session plan.
- Startup, profile switches and slot restarts share `applyProfileRamWorks`.
- Test: `slot_rebuild_coordinator`, failures before and after teardown.

**`SlotProvisioningCoordinator`**: additive, session-only slot provisioning for
explicit boot intent (`ensureHdvBootTarget`, `ensureSmartPortBootTarget`). It
never tears a topology down and never rewrites the user's slot plan.

## Storage

**`StorageCoordinator`** coordinates media discovery, mounting, ejection and
write-back.

| File | Does |
|---|---|
| `StorageCoordinator.cpp` | Disk II, generic bays and bulk operations |
| `_Routed.cpp` | selects the Sony, SmartPort or HDV target. When a SmartPort bay changes type, the new unit is loaded before the old one is replaced: a failed load preserves the mounted medium and its settings |
| `_SmartPortPanel.cpp` | translates panel actions |
| `_Internal.cpp` | collects setting updates and saves them after callers release the machine lock |
| `_HdvBays.cpp` | `mountHdvIntoFreeBay`: [Disk Library](ui-disk-library.md) |
| `_Chains.cpp` | the chains the user sizes (Liron units), the ProDOS HD card's drive 2 |
| `_Diversions.cpp` | the settings keys follow a disk that began saving to a copy beside its image |
| `_Notch.cpp` | applies [the notch](storage-notch.md) |
| `_Restore.cpp` | restores settings and rebuild snapshots |
| `_Persist.cpp` | captures the bus; defines `pom2::diskIIPathSettingKey` without depending on the emulation controller |

## The others

| Coordinator | Policy |
|---|---|
| `AudioCoordinator` | the whole `AudioSource` registration inventory (Mockingboard / Phasor / EchoPlus / EchoPlusTms5220 / S.A.M. / Porte Parole / A.L.F.) plus per-card volume and mute, resolving live cards under the machine lock so a profile rebuild cannot leave the audio callback holding a dangling card |
| `PrinterCoordinator` | the host printer cable: discovers every interface card (PrinterCard / Grappler / the parallel cards behind a `CentronicsPrinter` / FujiNet / SuperSerial / CCS 7710), picks exactly one by physical priority, drains it, reports the sources it ignored. Its drain bumps `pom2::mediaWriteEpoch()`: printed output is irreversible, so a rewind may not cross it |
| `NetworkCoordinator` | the host side of the FujiNet relay: one snapshot/apply pair for the panel, the card re-resolved under the lock each time, plus host-only state with no emulated counterpart (serial device scan, helper program paths, status line) |
| `DevicePanelCoordinator` | the frontend's immutable view of slot devices: an `InventorySnapshot` of which slot holds Chat Mauve / SmartPort / FujiNet / Uthernet I & II / clock, captured under `lockState()`, so an ImGui panel sees only Snapshot + FrameResult and never a raw card pointer |
| `MouseCoordinator` | the renderer-free host-mouse boundary: which mouse card kind is plugged (None / MAME / AppleWin / IIc, the //c's IOU mouse), the AppleWin inspector snapshot, the ProDOS screen-holes snapshot, and the routing of host pointer input, without retaining a SlotBus alias |
| `DebugCoordinator` | the eight Memory Viewers at the emulation-state boundary: one copy under the lock per frame for all of them, drawing unlocked, every write and action after unlocking (docs/dev/debugger-memory-viewers.md § Memory Viewers: hex and code windows`) |
