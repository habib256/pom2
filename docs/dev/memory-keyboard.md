# Keyboard latch and paste

How a key or a pasted byte reaches `$C000`, and why a paste waits.

Files: `src/Keyboard.{h,cpp}`, `src/MemoryPaste.cpp`, `src/Memory.{h,cpp}`

Host keys and settings: [machine reference](../machine-reference.md#reset-architecture).

## Latch

Latch + strobe live in `pom2::Keyboard` under its own `mtx_`. UI `queueKey()`
sets the strobe high; it stays high until `$C010`.

- `$C000` read: `softSwitchAccess()` → `Memory::readKeyLatch()`
  (`MemoryPaste.cpp`, the line-at-a-time hold) → `Keyboard::readLatch()`.
- `readLatch()` is lock-free over `latchMirror()` (an atomic republished under
  Keyboard's own mutex) unless the strobe is clear AND a paste byte is waiting
  (`pasteArmed_`, the second half of the mirror).
- The cold IIe status reads (`$C011/$C012/$C019`) use `keyboard_.lastKey7()`.
- `Memory::pasteText` forwards with `foldToUpper = !iieMode`;
  `Memory::queueKey` folds a live a-z to A-Z the same way on a ][ / ][+.

## Paste

**The hand-over happens on the `$C000-$C00F` read, never inside the `$C010`
access.** Re-arming the strobe there makes the //e's "wait for the key to come
back up" idiom (`BIT $C010` / `LDA $C010 : BMI -`) consume one queued byte per
poll.

**A paste goes a line at a time.** After a pasted Return with more queued,
`Keyboard::pasteHeld()` holds the rest until `Memory::readKeyLatch` sees the
text page (main + aux, sampled every 8192 cycles while the guest polls `$C000`)
unchanged for 0.1 s, or 2 s pass. The strobe alone outruns the SoftCard II
CP/M's 256-byte type-ahead ring (55 of 80 pasted lines arrived). No CPU wired =
no time = no hold.

Pinned: `paste_smoke`, `input_io_smoke`, `ui_worker_contention`.
