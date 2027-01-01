# Thread exception barrier (`ThreadGuard.h`)

How a long-lived thread is spawned, what happens when its body throws or the system refuses it, and which threads POM2 has.

Files: `src/ThreadGuard.h`, `tests/thread_guard_test.cpp`

The rule itself is in [conventions](../conventions.md): an exception escaping a
`std::thread` calls `std::terminate()`, with **no log line, no message and no
snapshot**, indistinguishable from a segfault for the user.

## Which form

| Form | Use |
|---|---|
| `pom2::guardedThread(tag, fn)` | the normal spawn |
| `pom2::runGuarded(tag, fn)` | wrap an existing body, when the thread is constructed some other way. The detached lookups and the FujiNet fetch need it: each has a promise, a flag or a count to settle on the failure path, which the guard cannot do for them |
| `pom2::startGuardedThread(out, tag, fn)` | the same spawn, a refusal turned into a logged `false` |

The guard does **not** restart the thread, nor repair state the dying thread was
halfway through mutating: it turns an unobservable process death into a logged,
observable dead thread. A caller with a coherent "this subsystem is stopped" state
publishes it right after the guard returns: the CPU worker sets `Mode::Stopped` and
`workerParked_`, so `waitUntilParked()` returns at once instead of burning its
200-step poll on a thread that will never park.

The CPU worker is the most exposed: `workerLoop()` calls `rewind_.capture()`, which
grows multi-MB vectors against a 256 MiB budget, so `bad_alloc` there is a live
possibility.

## Two traps

- **A thread can be refused.** `std::thread`'s constructor throws
  `std::system_error` (EAGAIN) on the caller's thread, where no barrier stands. The
  caller of `startGuardedThread` puts its own state back:

  | Caller | On a refusal |
  |---|---|
  | AI server, serial card | close their listening socket |
  | ADTPro server (real Apple II or the one inside POM2) | gives its volumes back |
  | FujiNet link | gives its port back |
  | MIDI output | stays off and says so |
  | Media request, ROM fetch, LaserWriter | end with an error |
  | Print history, 3.5" queue | do the work inline |
  | Floppy autosave's executor | lets the exception reach `MediaAutosave::start`, which keeps the capture and retries. It starts its thread BEFORE it queues the job: a job queued with no worker makes `drainMediaCommits()`, so the quit, wait for ever |

  The CLI's start-up threads (`main.cpp`) and `pom2_adt`'s still throw.
- **A body can end by exception**: a flag that says "busy" or "running" is cleared
  by a scope guard in the body, not by its last line (the LaserWriter's `busy_`, the
  telnet and Hayes workers' `listening_` with their caller hung up, the AI server's
  `running_`, the print history, the ROM fetch, the media request, the ADTPro
  server). Read, not tested: nothing makes those bodies throw on demand.

## The threads, by guard tag

The tag is the string a crash is logged under; grep for it.

| Tag | Thread | Where |
|---|---|---|
| `"Emulation"` | CPU worker (`runGuarded` inside the `std::thread`) | `EmulationController_Reset.cpp` |
| `"Disk35WriteBack"` | 3.5" write-back queue | `EmulationController.cpp` |
| `"MediaCommit"` | floppy media commits behind the floppy autosave | `BlockWriteBackExecutor.cpp` |
| `"SSC"`, `"Hayes"` | SSC telnet worker, its Hayes modem worker | `SuperSerialTcpTransport.cpp` |
| `"FujiNet"` | FujiNet SP link | `SpOverSlipLink.cpp` |
| `"FujiNetN"` | FujiNet HTTP fetch | `FujiNetNetDevice.cpp` |
| `"PrinterHistory"` | print-history writer | `PrinterHistory.cpp` |
| `"AI"` | AI control server | `AiControlServer.cpp` |
| `"LaserWriter"` | LaserWriter/Ghostscript spooler | `PostScriptRender.cpp` |
| `"RomFetch"` | RetroBIOS ROM fetch | `romstatus/RomStatus_ImGui.cpp` |
| `"MediaURL"` | media-URL download | `MediaRequest.cpp` |
| `"DiskCommander"` | Disk Commander's catalog job | `diskcommander/CatalogOpenJob.cpp` |
| `"MidiOut"` | MIDI-out scheduler | `MidiOutputCoordinator.cpp` |
| `"ADTPro"`, `"ADT"` | ADTPro engine, host server | `adtpro/AdtEngine.cpp`, `adtpro/AdtHost.cpp` |
| `"W5100"`, `"SockResolve"`, `"NatDns"` | the three detached DNS lookups | `W5100NameResolver.cpp`, `SocketUtil.h`, `NatDns.cpp` |
| `"CLI"` | deferred actions, autoboot | `main.cpp` |
| `"Speediboot"`, `"AudioBoot"` | `pom2_adt` | `adtpro/pom2_adt.cpp` |
| none | reapers, guard hand-written (see the comment there) | `ChildProcess.cpp` |

Two `std::async` users carry no tag and catch everything themselves: the
block-image commits behind the block autosave (one per commit, in its lambda), and
the Disk Library's thumbnail loader (`disklibrary/DiskLibrary_ImGui.cpp`), where
`thumbnail::load` (`LibretroPreview.h`) gives an empty picture.

## Tests

- `thread_guard`: a regression kills the process rather than failing an assertion,
  so the throwing cases run in a **forked child** whose exit status the parent
  checks. Verified falsifiable: with the barrier removed from a copy of the header,
  the test exits 1 and reports `child died on signal 6`.
- `thread_refused` and `disk35_eject_pending`: `refuseThreadsForTest()` stands in
  for the system. The ROM fetch and the LaserWriter paths are not tested.
