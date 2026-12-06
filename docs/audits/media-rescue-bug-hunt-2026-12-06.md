# Disk rescue audit — 2026-12-06

The audit exercised the last copy written after a disk save fails and the
notice shown on the next launch.

| Case | Before | Verified after correction |
|---|---|---|
| Eight simultaneous rescues of different guest states for the same image, with no fallback folder | Only one rescue succeeded. The others received a filename collision and returned failure. | All eight copies kept their own bytes under distinct names. The original image kept its bytes. |
| One legacy notice and one containing tabs, line breaks, backslashes and accented characters in its paths | The reader returned four entries for two disks and split the paths. | The reader returned two entries with both paths intact and consumed the notice file. |

The rescue writer retries a collision with the next suffix in the same
folder. It publishes only to a new name. The notice writer escapes field
delimiters and backslashes in versioned rows while the reader still accepts
legacy tab-separated notices. Both regressions are covered by `media_rescue`.
