# Abstraction Levels panel (LLE / HLE)

How the panel knows which level each subsystem really runs at, and what its switches
do. The taxonomy is [`docs/lle_vs_hle.md`](../lle_vs_hle.md).

Files: `src/AbstractionLevels_ImGui.cpp`, `src/AbstractionLevels_ImGui.h`, `src/AbstractionCatalog.cpp`, `src/AbstractionCatalog.h`, `src/MainWindow_Abstraction.cpp`

Help → Abstraction Levels, setting `show_abstraction`, palette `panel.abstraction`,
fed by `MainWindow::renderAbstractionPanel`.

## Static catalog, live state

- The subsystem table (id, group, level, what is modelled, why not lower, files) is
  static data in the ImGui-free `AbstractionCatalog`, mirroring the doc's master
  table. The Slot Configuration picker tags every card from it through
  `abstractionEntryForCardKey`, which owns the key → row aliases (the SmartPort
  variants, the Mockingboard family, the Echo cards).
- Everything machine-dependent comes in as a `Snapshot` the caller fills: the panel
  needs no emulator headers and takes no lock.
- Plug state comes from `slotCards[]`, one uniform test that also covers the cards
  MainWindow keeps no pointer to, **and** from the live SlotBus: `slotCards[]` is
  only the plan, and a ROM-gated card refused for a missing dump (CFFA, Slinky,
  Videoterm, Workstation, Grappler 1981, PIC) leaves its slot empty while the plan
  still names it. The rule is `pom2::slotPlanKeyLive`.

## The "Now" column

The reason the panel exists: every ROM-driven low level degrades *silently* to a
working higher one when its dump is absent (`docs/lle_vs_hle.md` § "Keeping a level
once you have it"). The column reports **degraded**, not merely missing, from:

- `DiskIICard::usingBitLss`, the honest test: a mounted WOZ forces the bit-level path
  even with no `diskii_p6.rom`, read by POM2's own sequencer
  (`DiskIICard::ownSequencerStep`);
- `ClockCard::romFromDump`, `GrapplerCard::isRomLoaded`,
  `SmartPortCard::isLironRomLoaded`.

## Six switchable boundaries

A choice of *level*, not of catalog key. A side whose dump is missing is greyed: a
switch that silently landed on the fallback would repeat the mistake the panel
exposes.

| Boundary | Levels | How |
|---|---|---|
| Mouse Card | L0 MAME ⇄ H1 AppleWin | card swap |
| ProDOS block storage | L2 CFFA ⇄ H1 HDV | card swap |
| Printer interface | L2 Grappler+ ⇄ H1 synthetic | card swap |
| Colour pipeline | L1 OpenEmulator ⇄ H1 artifact LUT | render path, instant |
| CCS 7710 | its PROMs ⇄ POM2's page (`ccs7710_firmware`) | `pom2::applySettingWithRebuild` |
| DAN ][ | its EPROM ⇄ POM2's page (`dan2_firmware`) | `pom2::applySettingWithRebuild` |

Card swaps go through `MainWindow::swapSlotCardVariant`, which swaps **in place, in
the slot the card occupies** (moving it would be a second unasked-for change, and
slot numbers are baked into most software), then rebuilds via
`restartEmulationFromSettings` under the same persist/rollback contract as
[Apply](ui-slot-config-apply.md).

## Tests

`abstraction_catalog`: every key the picker offers resolves to a row (CARDS-001);
each group is one contiguous run, because the window prints a heading whenever the
group changes; `slotPlanKeyLive`.
