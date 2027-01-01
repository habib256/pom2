# The connector inventory

What each machine really has to plug things into, which setting key each connector
uses, and what the Slot Configuration window may offer on it.

Files: `src/SlotConnectors.h`, `src/SystemProfile.h`, `src/SystemProfile.cpp`, `src/MainWindow_SlotPanel.cpp`, `src/Memory.cpp`

`buildConnectorLayout(cfg)` returns data (no ImGui, no machine state, so a headless
test pins it). A row exists only if the connector exists, is named as the manual
names it, and its `ConnectorKind` says what the user may do: `ExpansionSlot` (pick
any card), `BuiltIn` (soldered, read-only), `ExternalPort` (a connector on the
case), `InternalHeader` (the //c's internal expansion connector), `AuxSlot` /
`AuxMemory` (the //e auxiliary connector and its RamWorks size). An Apple //c has
**no expansion bus at all** (`ProfileConfig::noPhysicalSlots`), so seven "Slot n"
rows are only true of a II / II+ / //e.

| Machine | Sections |
|---|---|
| II / II+ | Expansion slots (7 free; slot 0, the Language Card, is not modelled as a card) · Ports (game port, cassette jacks) |
| //e | Expansion slots · Auxiliary connector (80-column card read-only + RamWorks size) · Ports (game port, cassette jacks) |
| //c | External ports (serial 1 printer DIN-5, serial 2 modem DIN-5, hand controls DB-9, disk port DB-19 = SmartPort chain + 5.25" drive 2, video expansion DB-15) · Built-in devices (internal 5.25" drive, slot 6) · Internal expansion connector (CPU socket: Mockingboard 4c) |
| //c+ | Same, except: serial ports are mini-DIN-8; the internal drive is the 3.5" (slot 5) and the disk port row is slot 6 (external 5.25" + SmartPort chain); the CPU-socket board is the 4c+ (its $C400 page replaces the ROM 5 memory-expansion driver; the mouse firmware is at $C700) |

## Rules

- **A connector is a LABEL over a slot index, not a new mechanism.** Each row
  carries the POM2 slot it drives; the persistence guard (`slotKeyIsUserChoice`) and
  the plug back-end are the ordinary ones. On a //c the DB-15 video expansion is
  slot 7 (the canonical Chat Mauve slot), the internal header slot 3.
- **The settings key comes from `pom2::slotCardSettingKey(cfg, slot)`**:
  `slot_N_card`, except on a //c-class machine the internal header
  (`iic_expansion_card`) and the DB-15, slot 7 (`iic_rgb_adapter`). Every reader and
  writer goes through it: sharing `slot_3_card` with the //e would put a //e's
  Mockingboard inside every //c.
- **Built-in beats kind.** A connector whose slot carries a `BuiltInSlot` is
  read-only whatever its kind: the //c's serial ports are sockets, but the 6551
  behind them is not a card you can swap. This also makes the //c PAL's DB-15 row
  read-only (the profile solders the adapter on at `builtInSlots[7]`).
- **A port offers only what fits it.** `Connector::accepts` lists the card keys
  (empty = the whole catalog, only ever true of a real expansion slot). A DB-15
  video connector cannot take a Disk II controller, so the picker offers none.
- **Cards you cannot use are listed, not hidden**, under "Not available on this
  machine" with the reason: *no expansion bus on this machine (its forced INTCXROM
  masks slot ROM entirely)* or *ROM dump missing*. A card that silently vanishes
  reads as a gap in POM2 rather than as a fact about the machine.

## The //c's Mockingboard 4c

- **The //c comes with the 4c** (owner, 2026-12-18): a missing `iic_expansion_card`
  is `mockingboard` on every //c-class profile. Apple sold the //c without one, but
  DIX and the other //c demos stop at their loader's "KO". An empty value is a
  removal. Old desktop configurations saved an empty default, so
  `pom2::adoptIicMockingboardDefault` drops such a value once per configuration
  (marker `iic_4c_default_seen`).
- **It sleeps until written**: $C400-$C4FF stays the //c ROM (the ROM 0 mouse
  firmware, which the boot code calls) until a program writes into the page.
  `Memory::iicExpansionAwake_`: set by a write routed to `peripheralForIicRomPage`,
  cleared by `clearRam` (power-on / cold boot only; Ctrl-Reset leaves it awake, as
  MAME's `reset_w` does), carried in the paging snapshot section (byte 10).
  Evidence and the open [F]: the comment on that member in `src/Memory.h`. Pinned
  by `iic_mockingboard_4c`.
- Awake, it has ONE 6522 behind both halves of the page, its two AYs on that 6522's
  port A (`MockingboardCard::setMockingboard4c`,
  [Mockingboard 4c](audio-mockingboard-4c.md)).
- **Trap: awake, it hides the mouse firmware until the next power cycle**, and with
  it the //c's only VBL interrupt source: `$C019` on a //c is the VBLINT *latch*
  (IIc Tech Note #9), which a poller never sees set while VBL interrupts are off.
  A2osX 0.95 trips over this: its Z80-card probe writes `$C400`, its mouse search
  finds no `$D6` at `$C4FB`, its polled tick never comes and it never reaches the
  shell. Pinned in `a2osx_boot`.

## Staged changes

- Every row is staged, AUX memory included: picking a RamWorks size carries the
  accent dot, counts toward the pending total, is persisted by Apply with the same
  rollback as the slot keys, and is discarded by Revert. The row set also has the
  LLE/HLE + scope tags, duplicate detection, the Chat Mauve model sub-row, and the
  three slot-3 warnings on a //e.
- `pendingChangeCount` is the number on the staged badge and the gate on Apply; it
  lives in `SlotConnectors.h` because ImGui offers no seam to test it through.
  Invariant: **a row the user cannot edit must never make Apply offer a cold boot**.
  The panel force-feeds the draft with the profile's built-in cards, so counting all
  seven slots would badge "5 staged changes" on a //c behind a button that wipes
  RAM.
- Its two sentinels are not values: an empty Chat Mauve draft and a negative
  RamWorks draft both mean "nothing staged". A //c-class profile never stages the
  Chat Mauve model: the DB-15 connector fixes it.

What Apply writes: [Slot Configuration: Apply](ui-slot-config-apply.md).

## Tests

`slot_connectors`: a //c exposes **no** `ExpansionSlot` and no row named after a
slot, a II+ no internal header and no AUX connector; on every machine a slot index
drives exactly one row, otherwise the panel could stage two cards into one slot;
`pendingChangeCount`, built-in case included.
