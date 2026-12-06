# Text page file bug hunt — 2026-12-06

The review followed the Text Editor's 80-column load and save paths through
the editor's memory copy, the host file writer, and pair naming.

| Reproduced defect | Fix |
|---|---|
| An AUX destination that was a directory made Save fail after replacing the existing main half. | Stage both writes. Keep a backup of the existing main half until AUX publication succeeds, and use it to restore main if the second commit fails. Remove a newly created main half on that path. |
| A guest write between drawing and saving made a pair with current main RAM and older aux RAM. | Write both halves from the editor's frame snapshot. |
| Selecting a malformed 2 KB AUX file in a split pair treated it as a legacy full page and altered both banks. Selecting the main file rejected the same pair. | Use legacy decoding only for standalone files. A pair with a companion requires two valid 1 KB halves before it edits any RAM. |

`text_editor_keys` exercises the editor's file actions, including a failure
injected after staging, rollback with and without a previous main file, and
standalone legacy loading. The initial regression cases produced four
failures on the previous macOS build. Publication uses two filesystem commits.
If rollback itself fails, the error reports the previous main half's backup
path when one exists.
