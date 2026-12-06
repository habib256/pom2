# Input recording bug hunt — 2026-12-06

The review followed Record, Stop, Open, drag-and-drop playback, and the
automatic save paths through the input journal and the session loader.

| Defect | Evidence and correction |
|---|---|
| Opening a valid recording could end the one already running. | Reproduced through `playInputRecording`. The session load ended the active journal before the controller checked whether it could start playback. Reject the request before loading its file. |
| A recording with a valid session and no Start entry replaced the current machine before it was refused. | Confirmed by the ordering in `InputRecording.cpp` and `EmulationController_Input.cpp`. Validate the entries and initial levels before loading the session. Retain the cycle and fingerprint checks against the restored machine. |
| Two automatic saves could choose the same second and overwrite the first take. | Confirmed by the timestamp format and the replacing write in `saveInputRecording`. Automatic saves now publish a new file and retry with a suffix on a name collision. |

`input_recording` checks that an active take or playback survives another
playback request, the original bytes survive a filename collision, and a
missing Start or damaged initial levels leave the current cycle in place.
The existing replay tests cover older version-2 files without Wiring entries
and the retry after a failed write. These fixes retain version 2.
