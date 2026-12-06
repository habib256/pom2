# Screenshot export audit — 2026-12-06

`saveScreenshotPng` numbers exports from F9 and the memory heatmap in the
same directory. The audit exercised that entry point with two cases.

| Fixture | Before | Expected |
|---|---|---|
| Eight simultaneous saves with distinct pixels | All eight reported success and returned just four distinct paths on the macOS run. | Each save returns its own path and each PNG contains the pixels from that save. |
| Existing `Screenshot_1002.PNG` and `SCREENSHOT_1003.PPM` | The scan selected `screenshot_1002.png` and overwrote the earlier PNG on the case-insensitive test volume. | The new capture is `screenshot_1004.png` and both existing files retain their bytes. |

The sequence scan matches the ASCII filename pattern without regard to case.
The commit uses the atomic writer's create-only mode. A collision advances
the number and reuses the already encoded PNG.

The `screenshot_export` test covers both cases and checks that retries leave
no temporary files behind. `atomic_file_replace` tests the shared writer.
