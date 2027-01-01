# Windows: first launch, startup failures, end of session

How POM2.exe handles its console, its first window and a Windows sign-out, and what the CI launch test proves.

Files: `src/HostConsole.h`, `src/HostConsole.cpp`, `src/WindowFit.h`, `src/SessionEndHost.h`, `src/SessionEndHost.cpp`, `packaging/windows/POM2.manifest`, `tests/windows_launch_test.ps1`, `.github/actions/windows-launch-test`

## The console

POM2.exe stays a **console program**: from a terminal `--help`, the log and the
exit status work and the shell waits. Started from Explorer, Windows opens a
console for it; with Windows Terminal as the default host that window comes up
late, in front of the emulator, and closing it kills POM2. Two halves remove it:

- `consoleAllocationPolicy = detached` in the manifest (Windows 11 24H2 and
  later): no console is made;
- `pom2::releaseOwnConsole()` before `glfwInit` on the others: a console that POM2
  alone holds (`GetConsoleProcessList` = 1) is let go, so it may still flash. A
  console shared with a shell and a redirected stream are kept.

**The standard streams are reopened on `NUL` first**: a freed console's handle
value can be given to the next file opened, and the log would be written into
that file.

## Startup failure

`pom2::reportStartupFailure` says why a start stops: on stderr, and in a dialog
**only when nobody would read stderr**, i.e. no shell shares the console AND
stderr is neither a pipe nor a file. That is decided in `releaseOwnConsole`,
before the streams go to `NUL`; a modal dialog blocks an unattended start for
ever. The usual reason is no OpenGL 3.2 (no graphics driver, a remote desktop, a
virtual machine).

## Window placement

One rule, `WindowFit.h` (`window_fit`), for the first window (1568x850), the saved
geometry (`setGlfwWindow`) and the three ways out of kiosk: the work area that
holds it, else the one it overlaps most, else the primary, where it is recentred;
the size and the whole frame, title bar included, inside that work area.

## End of a Windows session

GLFW 3.4 handles neither `WM_QUERYENDSESSION` nor `WM_ENDSESSION`, and the process
may be killed as soon as the second returns, so **the quit saves run INSIDE it**
(`SessionEndHost`): `MainWindow::saveForSessionEnd` (machine stopped, media,
window geometry, settings), the ImGui layout, then the recordings and the
printer's last page (`saveAtSessionEnd`, `main.cpp`).

- They are the functions of the ordinary quit; nothing is destroyed, no frame is
  drawn after them, and a process left alive closes normally.
- A disk whose last save fails goes to a rescue copy:
  `EmulationController::rescueUnsavedMedia` asks every card
  (`SlotPeripheral::rescueUnsavedMedia`, which each card's destructor also calls)
  and the //c+ drives. A disk once rescued is not rescued again, so a process left
  alive makes no second copy (`media_rescue`, case 4c).
- The ADTPro server is stopped there as well, which saves or rescues the volumes
  it serves.

## The launch test

`tests/windows_launch_test.ps1` starts the real exe on the runner's desktop in the
CI and release jobs, on a 1366x768 screen with an empty profile:

1. once with the host's OpenGL (none there): the dialog must appear; unattended,
   with stderr on a pipe: no dialog, the reason on stderr, a failure status;
2. four times with Mesa's software renderer copied beside the test's copy of the
   exe, never into a package. The third and fourth reopen a geometry saved on a
   bigger screen and on a monitor that is gone; each checks the drawn frame, title
   bar included;
3. it sends both session messages and reads `state.cfg` when the second returns;
4. a 6502 program writes to a hard disk and a floppy through `--ai-control` and
   the session ends before the autosave: both files must carry the writes, or a
   copy of each when another program holds the files;
5. the Restart Manager has Windows close POM2 itself.

Screenshots: artifact `windows-launch-shots`. **It proves nothing** about a
vendor's graphics driver or about sound, and does not cover signing out for real,
which would end the CI job with the session.
