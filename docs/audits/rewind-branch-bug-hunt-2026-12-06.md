# Rewind branch audit — 2026-12-06

This pass covered the rewind transport, ring eviction and the entry points
for debugger replay. A stale frame can restore guest RAM and device state
from an execution the user has left. The stop-before-capture case can be
tested deterministically through `tickFrame()` without a worker thread.

## Reproduced and fixed

After rewinding, Play queued a cut at a deque index. Only the next capture
consumed it. Play followed immediately by Pause allowed a second scrub to
reopen discarded history and overwrite the pending cut on resume. Shrinking
the history in that interval also shifts the saved index. If eviction takes
every frame through the branch point, only frames from the discarded run
remain in the ring.

The controller now queues the cut at the selected cycle. The first locked
execution, capture, scrub, seek or debugger replay applies it. When eviction
has removed every frame at or before that cycle, the cut clears the ring.

The new case in `rewind_transport` failed on the original code at the
assertion that a second scrub cannot expose later frames. It exercises
the unchanged cap, front eviction and eviction of the entire retained
part of the branch. It also checks that a single CPU step commits the cut
without waiting for a frame capture.

## Checks and documentation

The transport keeps the media-write check ahead of restoring frames, so a
write during a scrub still invalidates history. The ring still reconstructs
forward from a keyframe and enforces increasing cycle stamps on capture.
The user guide describes the Play and Step behavior. DEV describes cycle-based
truncation, resize deltas and chain eviction.

The reproduction uses emulated execution and makes no hardware timing claim.

## Validation

On macOS, the desktop build and the rewind, Disk II and debugger tests
passed. `rewind_transport` also passed three consecutive runs. The test
inventory, documentation links and coordinator lock checks passed.
