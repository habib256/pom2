# Print history deletion audit — 2026-12-06

The ImageWriter panel looks up the selected history row and passes it by
reference to `PrinterHistory::erase`. The store drains its background
writer before deleting a page. If a write failed, draining the queue
also removes that row and shifts the rows below it.

The regression stored `p000001.png` and `p000002.png`, then forced the
third page's write to fail by placing a directory at its output path.
Deleting the selected `p000002.png` reported success, left it on disk and
deleted `p000001.png`. The contents of the old list position had changed
while `erase` was draining writes.

`erase` now copies the selected filename before draining the writer. The
`printer_history` regression checks that the selected PNG is deleted, the
other PNG remains, and reopening the store shows only the retained page.
