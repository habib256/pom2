# Session save collision audit — 2026-12-06

Session archives can contain unsaved disk changes as well as CPU and memory
state. The audit prioritized two paths that promise to create a new archive
or ask before replacing one.

| Case | Before | Expected after correction |
|---|---|---|
| An archive appears after the desktop picker submits a previously free name. | The writer replaced it without confirmation. | The archive keeps its bytes and the dialog offers **Replace** or **Cancel**. |
| A timestamped quick save finds all names through suffix 99 occupied. | It replaced the file at suffix 99. | It saves a loadable archive under a new suffix and preserves all earlier files. |

Both paths use the shared atomic writer's create-only mode. The numbered
save encodes the session once, then reuses those bytes on a filename
collision. Numbered quick slots still accept intentional replacement.

`session_file_picker` exercises the late arrival and the existing explicit
replacement flow. `session_machine` checks the crowded timestamp,
reopens the new archive and compares the existing files byte for byte.
