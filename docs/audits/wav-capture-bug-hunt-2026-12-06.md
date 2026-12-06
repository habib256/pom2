# WAV capture bug hunt — 2026-12-06

The review followed the buffer from `AudioDevice::mixSources` into the
capture ring and its WAV file. It examined a device rate change between UI
frames and a recording that crosses the host counter's integer boundary.

| Defect | Evidence and correction |
|---|---|
| The first buffers after a rate change could be written under the old WAV header. | Confirmed by the ordering in `AudioDevice::mixSources` and `MainWindow::pumpRecording`. The callback enqueued samples before the UI compared the device rate against the writer. The producer now stops accepting samples at the first mismatch. That decision remains in effect if the rate returns before the next drain. |
| A wrapped native-size producer cursor could leave the consumer unable to drain its pending frames. | Reproduced by seeding an empty ring just before the unsigned counter boundary. The original implementation accepted three frames and drained zero. The cursor now lives within two laps of the ring, with a circular distance calculation. |
| Two sessions recording during the same output-device change could overwrite each other's automatically saved WAVs. | Both used the same second-resolution filename and the overwriting publish path. The automatic path now claims a new filename atomically and tries a numbered suffix after a collision. |

`ay_music_export` checks the resulting PCM order across ring wraps, verifies
overflow counts, checks the rate transition and immediate return, verifies
that a filename collision preserves the previous take, and drives
the production mix path with an offline audio device. The device-rate case
uses synthetic buffers so the checks do not depend on host sound hardware.
The technical documentation also records where the capture taps the mix
relative to the audio inspector.
