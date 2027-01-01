# Debugger panel: layout, keys, header

How is the Debugger window laid out, which keys does it take, and what do its state rows and counters show?

Files: `src/debugger/Debugger_ImGui.h/.cpp`, `src/debugger/Debugger_ImGui_Restart.cpp`, `src/debugger/DebuggerMemoryRow.h`, `src/BeamPosition.h`, `src/Pom2Theme.h` (`ScopedMonoFont`)

The listing's decoding rules: [debugger-listing.md](debugger-listing.md).

## Layout

- **One command row** (`drawControls`, ending with `drawNavigation`): the run state in a fixed-width slot (Running /
  Stopped / Halted), the six verbs as icon buttons whose tooltips name the action and its key, Rec, Run To Cursor, Follow
  PC, Go to, Keys (?). Each item wraps (`sameLineOrWrap`) only when it does not fit.

  | Verb | Icon |
  |---|---|
  | Run / Stop | `ICON_FA_PLAY` / `PAUSE` |
  | Step, Step Over, Step Out | `FORWARD_STEP`, `ARROW_ROTATE_RIGHT`, `RIGHT_FROM_BRACKET` |
  | Step Back, Run Back | `BACKWARD_STEP`, `BACKWARD` |

- **Stop banner** (`drawStopBanner`): a line only when there is a reason (a hit, a halted CPU): the reason, then the bank,
  the access bank and the beam while they fit.
- **State**: two rows by default (`drawStateRow`: PC A X Y SP, the flags, the beam's V and H, the cycles since the mark,
  Reset, "more"; then the video switches, which the owner wants always in sight). Hovering shows what the five detailed
  rows show; "more" / "less" switch between the two (setting `debugger_header_detailed`, off by default).
  Two rows, no separator lines and no header row for the breakpoint list leave five more lines of code than the five rows did
  on a panel wide enough not to wrap, more on a narrow docked one.
- **The listing comes first and takes the height**: `avail` minus what sits under it THIS frame (the tab strip plus the
  open tab's measured height, `toolHeight_`, written as it is drawn; the breakpoint list capped at 200 px), floored at
  ten lines (eight of code), below which the window scrolls. The open tab is read when the frame begins (`toolTab_`), so a
  click takes effect on the next frame, the one sized for it.
- **Under it, one strip of `TabItemButton`s** (`drawTools`): "Breakpoints (n)", Assemble, Symbols, Source, Profiler, OS
  calls. Not a real ImGui tab bar, which always has a tab selected: these must be able to be all folded.
- The panel fits half a window: header rows are runs of tokens that wrap under their values.
- **Fixed-pitch columns**: `main.cpp` loads `fonts/DejaVuSansMono.ttf` (DejaVu 2.37, same licence as DejaVu Sans) and
  registers it with `pom2::setMonoFont`; listing, registers, breakpoint and watch lists, OS-call trace, source lines and
  profile table draw inside `ScopedMonoFont` at the current size, so zoom and DPI still apply. No mono font found: the UI
  font.

## The five detailed rows

CPU, Video, Memory, Beam, Cycles, each behind the same 8-character label.

- **Video**: GRAPHICS/TEXT, HIRES/LORES, PAGE1/PAGE2, MIXED, 80COL, DHGR, 80STORE, ALTCHAR, bright when on.
- **Memory** (`DebuggerMemoryRow.h`): the bank the CPU reads and the one it writes, `RAM R main W aux0`, for the RAM
  ($0200-$BFFF), $D000 and $E000, and one bank for ZP (ALTZP moves both) and $C300; $0400 and $2000 only when 80STORE
  sends the display pages to another bank than the rest. Yellow when it is not plain main RAM, ROM or I/O, or when nothing
  answers the reads (`--`, a RamWorks bank not installed). Pinned by `debugger` (`testMemoryRow`).
- **Beam H/V** (`BeamPosition.h`): reads `Memory::videoNow` through the SAME arithmetic `pushVideoEventLocked` stamps soft
  switches with, not a second video model. V = line (0-191 visible, then VBL to 262/312); H = cycle in the 65-cycle line
  (0-24 HBL, then bytes 0-39). [D] AppleWin @ 7fd7fd7c numbers its debugger's `v:` / `h:` the same way by default (hex
  there; POM2 shows both); its "abs / rel / part" cycle modes are POM2's total / last run / since mark.
- **Cycles**: since power-on, "since mark" with a Reset button, and the last run or step (break at A, Run, break at B reads
  B - A). A counter that went back (rewind, snapshot, cold boot) restarts the measure.

## Follow PC and scrolling

- The Follow PC box is the user's switch and only the user writes it. The wheel (three instructions a notch), Page Up /
  Down, Go to (a hex address or a symbol), a breakpoint jump and the operand's target SUSPEND following
  (`ListingCursor::lookingAround`) until the next step, stop, run or Tab.
- Suspended, the box shows a dash (`ImGuiItemFlags_MixedValue`); the note "(looking elsewhere: Tab = back to PC)" appears
  only where the row has room, since appearing on a wheel turn it must not move the listing under the pointer.
- While the machine runs and follows, the wheel is ignored (a stray trackpad event froze the listing).

## Keys

Taken while the Debugger has the focus, and then kept from the Apple II. AppleWin's set: [D] AppleWin @ 7fd7fd7c,
`Debug.cpp` `DebuggerProcessKey`.

| Key | Action |
|---|---|
| Space, F7 | step |
| Ctrl+Space, F8 | step over |
| Shift+Space | step out |
| Shift+F7 / Ctrl+F7 | Step Back / Run Back |
| Up / Down (Shift: one byte) | move the cursor |
| Ctrl+Down | run to cursor |
| Right / Ctrl+Right | follow the operand's target / set PC to the cursor |
| Shift+Right, Tab | return to the PC |
| Shift+Left | jump to the caller |

**A user pause comes forward.** F3, the toolbar, Machine ▸ Pause and the palette's `machine.pause` call
`Debugger_ImGui::focusOnUserPause` (`FocusIfOpen`, `Debugger_ImGui.h`): a pause does not change `debuggerStops()`, so
without it Space would go to the guest. Honoured at the next `render()` only if the panel is open, spent either way:
pausing a game never pops a debugger. The kiosk menu's pause does not ask.
