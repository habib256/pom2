# Keep this page on screen (Paint and Text editors)

The one way an editor changes the machine's display: what it writes, when it must
not act, and how the program's display is given back.

Files: `src/hgrpaint/HgrPaintModel.h`, `src/PaintDisplayHold.h`, `src/hgrpaint/IHgrPaintHost.h`, `src/Pom2HgrPaintHost.cpp`, `src/MachineRestartEpoch.h`, `src/MainWindow_HgrEditors.cpp`, `src/MainWindow_TextEditor.cpp`

Opt-in: Paint's View menu, *Keep this page on screen*; the Text editor's page row,
*Keep on screen*. OFF at every launch and never saved: it changes how the running
machine behaves, so the user arms it each time. The tooltip says POM2 sets the
display switches while it is ticked and the program's own flips are overridden.
No page pick writes a switch.

## What it writes

- State `hgrpaint::PageHold`, steps `armPageHold` / `stepPageHold` /
  `releasePageHold` (templates over the host). It puts the page on screen and
  redoes that on a LOSS only (`pom2::PaintDisplayHold::hold`, behind
  `holdShownPage`), which re-reads the switches and writes, under ONE lock, only
  those that differ from the pick (`hgrpaint::pickSwitches`). Never a soft-switch
  write while the page is shown. Status: "Held on screen (overriding the program)".
- **Page 2 under 80STORE**: with 80STORE on, PAGE2 switches page 1 between main and
  aux RAM instead of picking the displayed page, in every mode, 80 columns included
  ([B] Sather, *Understanding the Apple IIe*, Table 8.7 (p. 8-21); IIe Technical
  Reference, 80STORE; `Memory.h`'s table). So the hold switches 80STORE off ($C000)
  when, and only when, it shows page 2 with 80STORE on, on a //e-class machine
  (`hgrpaint::pagePickNeeds80StoreOff`). Page 1 and a ][ / ][+ are never touched.
- A card's picture is not seen: it holds the Apple's switches only.
- A double mode on a machine without one is refused (Suspended, nothing written, no
  `noteChangedByHand`), and the Paint editor falls back to HGR there.

## When it does not act

- Each write is a change by hand (`EmulationController::noteChangedByHand`): a
  replay barrier, so Step Back / Run Back never re-execute across it, and the end
  of an input recording or playback. So the hold does NOT act while one of those
  runs, or it would end it behind the user's back: "Hold paused: an input recording
  or playback runs".
- Nor while the machine is stopped or a rewind scrub owns it: a stopped program
  flips nothing, and Step Back / Run Back run with the machine stopped
  (`EmulationController::debugCanStepBack`).
- **ONE hold per host** (`IHgrPaintHost::holdOwner`): two editors holding two pages
  would flip the screen every frame, so arming one releases the other's, which says
  so.
- The restart count taken at arm time is passed into `holdShownPage` and compared
  under the lock the restarts are counted under, so a reset racing the editor's
  check is never overridden.

## Release

**Letting go gives the program's display back.** Before each write the hold keeps
what the program had set (`hgrpaint::HeldDisplay`: the switches at its first write,
then every switch that no longer holds what the hold left, which the program wrote
since). `IHgrPaintHost::releaseShownPage` writes those back as a change by hand (a
running input recording ends, saying so). It restores the program's LAST display,
not the screen at arm time. The other editor taking the hold keeps the record.

[F] Blind spot: a program write of the very value the hold already set does not
move the latch and is not seen; that switch then goes back to the program's earlier
value. Settled by: Memory recording the guest's own last write per switch.

| Released by | Display |
|---|---|
| unticking, or the owner's `releasePageHold` | given back |
| the window closed OR HIDDEN (a tab behind another, collapsed, kiosk, closed from a menu): `noteWindowHidden()` on the frame `Begin()` returns false or the X is clicked; both editors are drawn while closed, so they let go on that frame. "Keep on screen released: the window was hidden or closed" | given back |
| any machine restart. "Keep on screen released: the machine was reset or jumped in time" | nothing written: the restart's display stands |

A //e reset clears every switch but TEXT and MIXED, and the ROM's RESET handler
sets LORES, page 1 and TEXT ([C] //e Enhanced ROM $FA62 JSR $FB2F INIT).

Restarts are counted by `MachineRestartEpoch.h`: a reset (soft, hard, cold, a boot
from a slot: `EmulationController_Reset.cpp`, `EmulationController::bootFromSlot`),
a profile switch (it resets), and every time jump
(`EmulationController::noteTimeJump`: a session or snapshot load, a rewind scrub,
Step Back / Run Back). A restart also empties both editors' undo history.

## Tests

`page_monitor_policy`: page 2 under 80STORE is shown after the pick, in every mode,
and 80STORE is touched only when it had to be; the PageHold state acts on a loss
only and is released by release() and by a restart count that moved; against a fake
host the steps make no host call while the page is shown, one a frame while it is
lost, keep ONE owner per host and free it on a restart. The real host is checked by
`paint_ui_probe` ([Text editor § Tests](ui-text-editor.md#tests)).
