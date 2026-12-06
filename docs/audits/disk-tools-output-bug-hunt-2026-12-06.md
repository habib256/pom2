# Disk tool output audit — 2026-12-06

The audit covered the command-line paths that open or publish output files.
Both defects reproduced on macOS and can destroy a user's disk image.

- Six simultaneous `pom2_disk new` commands targeted one absent 65,535-block
  ProDOS image without `--force`. All six reported success. A dangling
  symlink was also replaced because the early check followed the link.
  `new`, `boot` and `recover` now publish through the shared exclusive
  filesystem operation. The same six-process check produced one success,
  five refusals and a catalog matching the winning writer.
- Passing an alternate spelling of the source image as the output of
  `get` replaced a 143,360-byte DOS 3.3 or ProDOS image with a six-byte
  file. The DOS 3.3 and ProDOS `list` commands use the same output path.
  CP/M `get` also opened its output for truncation. All three tools check
  filesystem identity before opening the extraction or listing output.

`disk_tools_smoke` checks source hashes after rejected operations, a hard
link where supported, a dangling symlink where supported and a CP/M
extraction to a separate file. Its existing cases still check `--force`,
direct-boot creation, WOZ recovery and extraction round trips. Eight
targeted CTest cases passed.
