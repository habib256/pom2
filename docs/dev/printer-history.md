# Print history (`PrinterHistory`)

How printed sheets are archived on disk, and what keeps them from being lost, overwritten or deleted.

Files: `src/PrinterHistory.h/.cpp`; fed by `pumpImageWriter`

`ImageWriter`'s own sheet stack is capped at 32 and dies with the process. This writes every ejected sheet with ink on
it to the per-user `printouts/history/`, as a PNG plus a tab-separated index row (printer, ribbon, paper size, raster
dimensions). The ImageWriter panel lists them newest first; a click puts one back on the canvas. Capped at 200 pages,
PNGs deleted with their rows: an emulator left running must not quietly fill a disk.

**The index is not JSON**, deliberately: POM2 has only a flat one-level extractor (`AiControlJson.h`
`jsonParseValueAt`), not a document parser. Tab-separated text also survives a truncated final line and reads in a
terminal.

## Invariants

- **Archive against the MONOTONIC eject counter** (`ImageWriter::sheetsEjected`), not `completedPageCount()`. The page
  stack is capped and reused, so a form-feed burst between two frames pushes sheets off it and a count-based archiver
  loses them silently. When it cannot reach everything it logs how many it missed.
- **Archiving does not depend on a source**: `pumpImageWriter` archives every frame, so a job already in the printer's
  buffer is kept after its card is unplugged.
- **The filename counter resumes from the directory, not only from the index.** `highestPageFileNumber()` scans and
  `resumeCountersFromDirectory()` advances both counters past it, including on the two paths that skip the sweep (a
  bad index, a missing one). A counter left at 1 would overwrite the oldest printout and show two rows of one image.
- **The index is written to a temp file and renamed**, so a crash mid-write leaves the previous one intact. An
  unrecognised index yields an EMPTY history, not rows pointing at files POM2 cannot vouch for.
- **A bad index must not delete the printouts.** The sweep that removes every PNG the index does not mention runs
  **only behind an index that parsed** (`readIndex`). A bad one is renamed `<index>.bad-<stamp>`, a fresh one is
  written on the next page, and every PNG stays.

## Writer thread

- It has a liveness predicate: if it died, the wait fails instead of hanging the window.
- The respawn re-checks liveness **under the same lock that pushes the page** (`addPage`), because `writerAlive_` is
  cleared during the old writer's unwinding.
- A writer that dies disowns its queue on the way out (`AliveGuard`): every unwritten item moves to `failedFiles_`, so
  the page is *reported lost* rather than silently held.

## Two POM2s on one history

- Merge, pick the page number, write the index and delete the evicted files are one step under a lock on
  `printouts/history/index.lock` (an empty file, never deleted). `flock` with a 2 s bounded wait, then unlocked with
  one warning: a hung peer must not freeze the render thread. Never held across a PNG encode.
- Erase copies the selected filename before draining pending writes: failure reconciliation can move or erase the
  selected row.
- Erase and clear merge the on-disk index before committing their changes.

Test: `printer_history` (the invariants, concurrent printing, deletion after a failed background write).
