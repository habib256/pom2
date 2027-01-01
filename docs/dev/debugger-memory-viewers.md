# Memory Viewers: hex and code windows

How do the eight Memory Viewer windows read the machine without side effects, choose a bank, and write a byte?

Files: `src/memoryviewer/MemoryViewer_ImGui.h/.cpp`, `src/memoryviewer/MemoryViewerPolicy.h/.cpp`, `src/Pom2MemoryViewer.h/.cpp`, `src/DebugCoordinator.h/.cpp`, `src/DisasmListing.h/.cpp`

## Eight windows, a fixed pool

Tools ▸ Memory ▸ Memory viewer is viewer 1; New Memory Viewer (palette `memviewer.new`, the `+` of a viewer's toolbar,
"Show in a new Memory Viewer") opens the first one closed.

- Each is a catalog row: `PanelId::MemViewer` … `MemViewer8`, `panel.memviewer` … `panel.memviewer8`, `show_memviewer` …
  `show_memviewer8`; hidden from the menus and the palette lists (`PanelRegistry::hideFromUi`) but persisted, closed by a
  preset's `showOnly`, captured and restored by a personal layout.
- Window identity is fixed (`memview::windowId`: `Memory viewer`, `Memory viewer 2` … `8`; the title gives the mode or the
  physical bank, `Code aux0` in Code, before `###<id>`), so imgui.ini, the dock and `UserLayouts` find each one. That is why
  it is a pool: ImGui and the layout files key everything on the window name.
- A viewer opened in a dock that never knew it joins viewer 1's node (`SetNextWindowDockID`, first use only). Presets dock
  all eight where viewer 1 goes (Basic Dev: tabs behind the Apple II Screen).
- "Show $xxxx in the Memory Viewer" (the Debugger's menus, `DebugAddressAction::ShowInMemoryViewer`, taken by MainWindow
  with `takeMemoryViewerRequest`; the heatmap; the memory maps) goes to the viewer focused last when it is open, else the
  first one open, else viewer 1 (`memview::showTarget`, `DebugCoordinator::showInMemoryViewer`). It means what the CPU
  sees, unless the asking window names the bank (`show`, the heatmap).

## One lock per frame for all of them

`DebugCoordinator::renderMemoryViewers` knows before any window is begun what the open viewers need. The first viewer whose
`Begin` says it is visible takes ONE `lockState()` and fills a `MemoryViewerFrame`: the CPU's view (`snapshotCpuView`), the
bank of each page, each physical bank shown, PC / SP / ISA / cycles / breakpoints. Every viewer draws from that copy with no
lock held; a closed viewer, or a tab behind another, takes no lock.

What a viewer asks (a byte typed in, a gutter click, run to here, set PC, a Debugger menu pick) is queued and applied after
every viewer has drawn, each action taking the lock itself (`flushPendingWrites`, `takeRequest`). Typing a byte is
`Debugger::patchMemory` under the lock (not a stop, not a pass; `noteChangedByHand`), the undo / redo record built
from `peekCpuWriteTarget` for low RAM. The callback delegates to
`debugger::writeViewerByte` under the command's state lock. It checks the
CPU write bank below $C000 and the visible language card from $D000.
An absent RamWorks target has kind `Ignored`. Refusal returns −1 before
recording a bank or reporting an edit. A main RAM write remains valid
when only the read side points at absent RAM.

## Hex view

- Per row: the address with its physical bank as the Debugger names it (`main:$7E82`, `aux0:`, `lc1:`/`lc0:`, `rom0:`,
  `slot6:`), the bytes, the Apple II text column (`textScreenChar` + `memview::appleTextStyle`: normal, inverse boxed,
  flashing dim-boxed, MouseText `?`). 8 / 16 / 32 bytes a row or **fit** (the widest power of two that fits).
- Drawn by the draw list from its top address each frame, one invisible button over the grid hit-tested by arithmetic: no
  item per byte, no clipper list. Mono font (`ScopedMonoFont`).
- **Sources**: the CPU view, main RAM, an aux / RamWorks bank, LC bank 1 / 2 (main or aux N), the ROM, a slot's ROM, read
  with the heatmap's side-effect-free peeks (`lcPhysicalPeek`, `auxPhysicalPeek`, `romPeek`, `internalIORomData`); a slot
  ROM only through the card's own `peekSlotRom` / `peekExpansionRom`, else `--`.
- **The I/O page `$C000-$C0FF` is shown `--` in the CPU view and never read** (a read is an action); hovering names the
  switch (`AppleIoNames.h`). `$C100-$CFFF` is what `peekCpuView` says.
- Only the CPU view below `$C000` and from `$D000` can be typed over (`memview::editable`); the flush refuses anything else
  whatever is staged.
- **Changed** (`memview::ChangeTracker`, the Watch window's rule over 64 KiB): stopped, different from the stop before this
  one; running, changed since the previous UI frame and kept marked 45 UI frames (host time, display only). A viewer that
  was hidden starts over.

## Banks in one click

CPU, or boxes that combine as the switches do (`memview::Switches`): Main or Aux for $0200-$BFFF, LC1 or LC2, and ALTZP for
the side of page zero, the stack and the language card. One bank is its own source (`auxN` alone has its own page zero:
ALTZP ticked); several make a `DebugBank::Mixed`, a viewer's own kind that `sourcePart` resolves to the one bank behind each
address, so nothing outside the viewers ever sees it. The list beside them has every bank. The view stays where it stands; a
source with no byte there goes to the last place seen in its half of the map (`chooseSource`). A bank the machine has not
(another profile, a smaller RamWorks, a card taken out) gives the CPU view back.
A request for `lc0` or `auxNlc0` names shared RAM at $E000–$FFFF only.
Below $E000 it falls back to the CPU view. Above that boundary the current
LC2 choice can be kept because LC1 and LC2 show the same cell.

## Code view

The Debugger's [listing](debugger-listing.md), with the Debugger keeping its own scroll rule and line menu through
`ListingHooks`; `disasmFollowTarget` (`DisasmNavigation.h`) follows an operand in both.

- It never follows the PC unless its Follow box says so.
- It decodes the CPU's view, or a chosen bank's bytes laid over it (`composeCode`): aux code calling the ROM reads through,
  and each line names its bank. No line is the PC's when the CPU runs another bank there (`ListingFrame::pcElsewhere`);
  "Set the PC here" and "Show in the Debugger's listing" are off on a line the CPU does not see, and Tab goes to the PC, in
  the CPU view when the bank chosen holds another byte there.
- Line menu: break here / remove, run to here, set PC (stopped), show in the Debugger, follow the operand, the operand's own
  menu.

## Keys and mouse

| Where | Input | Action |
|---|---|---|
| Hex | wheel | 3 rows a notch (`memview::wheelSteps`) |
| Hex | Up/Down, Left/Right (Shift extends), Page Up/Down, Home/End | a row, a byte, a screen, `$0000` / the last screen |
| Hex | click, drag | select a byte, a range (status line: start, end, length; past an edge the grid scrolls) |
| Hex | double-click | follow the little-endian word there |
| Hex | Enter or a hex digit, Escape | type over the byte (two digits commit and move on), clear |
| Code | wheel, Up/Down (Shift: a byte), Page Up/Down, Tab | scroll, the PC |
| Code | Right, Enter or double-click; Left | follow the operand; back |
| Code | Shift+double-click | open the operand in another Code window; the caller stays in place even when all eight are open |
| Both | Alt+Left / Right, mouse back / forward | history (`memview::History`, 64 bank-qualified addresses) |
| Both | Ctrl+G, Ctrl+F (Command on macOS) | Go to (an address, a label, `bank:$addr`), Find (hex bytes or Apple II text, in the selected bank) |

Also Places and Find next / previous. Fixed-width hex rows and narrow Code tabs scroll horizontally. Follow PC / SP /
`($zp)` is suspended by a scroll until the machine next stops or runs. The Debugger's stepping keys never fire from a
viewer: a focused viewer captures the keyboard.

## Compare (`memview::Comparison`)

Captures the full Hex view or its selection from the shared frame. Each viewer owns its reference and keeps it while hidden
or showing another bank. Refresh compares only bytes readable in both snapshots. The highlighted bytes, their old values and
the Previous/Next buttons use the same address list. Capture and refresh use the frame copy: no machine lock, no write to
the guest.

## Settings and tests

- `show_memviewer`…`show_memviewer8`, and `memory_viewer_state`: one entry per viewer that differs from the default,
  `index:mode,source,addr,width,text,follow,zp` (`memview::serialize` / `parse`; a damaged entry leaves that viewer at its
  default, a later field is ignored).
- No rows slider, region colours or bookmarks: the window's height, Go to, Places and the history cover them. The overlay
  on the memory maps is fed by the viewer.
- `memory_viewer_policy` (rows, wrap, fit, selection, history, follow, sources, editable, text styles, the change rule, the
  pool, the settings text); `memory_viewer_write_lock` (headless ImGui: the copy, the wheel by three rows, a click and two
  digits typed, the write only after the frame); `disasm_navigation` (`disasmFollowTarget`); `user_layouts` (several viewer
  ids in a layout); `panel_registry` (the catalog rows).
