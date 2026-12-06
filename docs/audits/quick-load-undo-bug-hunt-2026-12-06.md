# Quick-load undo audit — 2026-12-06

The audit followed the desktop shortcut, menu and command palette to
`QuickSlots::run`. A quick load clears rewind history, so its undo
checkpoint can be the only copy of the preceding machine state.

## Reproduced

Two controllers shared the quick-save directory. The first quick-loaded from
PC `$2222`, and the second from PC `$5555`. Undo on the first then restored
`$5555`. Both windows published their checkpoints to the same fixed filename.
The regression in `session_machine` failed at the first window's PC check
on the original code. The fixed staging names also had the same ownership
problem if two loads overlapped.

## Fix and checks

Each quick load publishes a uniquely named session archive. The window
adopts the archive only after a successful load. Undo and redo use the same
sequence. A refused load preserves the previous checkpoint and removes the
new archive. Window shutdown removes the current checkpoint when possible.
The old shared filename is left on disk and the shortcut uses only
checkpoints created by its own window.

The regression checks two independent undo histories, cleanup on close,
and refusal to undo from a window that has yet to quick-load. The existing
cases also exercise redo, refusal to load a broken slot, and stale-checkpoint
cleanup after a write failure. This is a desktop persistence defect.
Six targeted CTest cases passed on macOS, including `session_machine` and
`session_catalog`.
