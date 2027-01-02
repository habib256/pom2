# POM2 Libretro v1.3.6

The RetroArch core shares the Apple II emulation changes in POM2 v1.3.6.

- Batocera users can choose among four CRT shader sets. The included
  setup selects `pom2-crt` for Apple II unless you choose another set.
- Archive cache names stay consistent when a platform reserves the
  original name. Disk lists handle more line endings.
- Compact RAM write codes accept a leading dollar sign. A malformed
  group of codes is rejected as a whole.
- The 80-column display starts seven dots to the left of the 40-column
  position. Accelerator timing now accounts for more bus waits.

Keep copies of existing save states before replacing them. Paint and
the debugger are available in the desktop application.
