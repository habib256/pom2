# Music and audio capture: VGM / YM / WAV

What the AY register capture and the WAV recorder guarantee, and what they do not record (AUDIO-013).

Files: `src/AyMusicExport.{h,cpp}`, `src/WavRecorder.{h,cpp}`, `src/AudioDevice.cpp`, `src/MainWindow*.cpp` (`saveAudioTakesAtQuit`)

## VGM and YM

- **The VGM is exact by construction.** `MockingboardCard::queueAyEvent` is the one place every AY store and /RESET passes, already stamped with `busNow_`. `startAyCapture` copies the two register banks as the initial state and appends each event under the card's `mtx`.
- `busNow_` counts BUS ticks (the stock clock, never an accelerator: `SlotBusClock.h`), so the capture's clock is `busClock_.busHz()` and a write lands on sample `floor((cycle - start) * 44100 / busHz)`.
- VGM 1.71 ([B] vgmrips specification): `$A0 aa dd`, bit 7 of `aa` = the second chip, bit 30 of the `$74` clock = dual chip; a /RESET becomes fourteen zero stores. The file names the part (`$78` = 2, [D] libvgm `ayintf.h` @ c5c03a2c `AYTYPE_AY8913`) when both sockets are voiced as 8913s.
- **YM5 is lossy by design**: one chip, one frame a step, R13 = `$FF` when unwritten, registers masked to their bits so YM5's effect flags stay off; R7 is written with its six mixer bits only, as Leonard's YM6 frame table asks. It holds the capture's FIRST AY, from the GUI and from `--ym` alike, and the Save .ym buttons and the status line say so. The VGM keeps both.
- **The Phasor is not recorded**: four AYs, VGM holds two.

## WAV

- Captures the emulator mix after master gain and clipping, before the audio inspector's audition signal. `AudioDevice::mixSources` passes the buffer and its rate to an `AudioCaptureRing`: single producer, single consumer, allocated once, counts the frames dropped when full. Its positions wrap after twice the capacity, independent of host integer width.
- The producer stops admitting frames when their rate differs from the WAV header, even if the device returns to the original rate before the next GUI frame. The GUI drains the original-rate prefix outside `stateMutex` and closes it under a timestamped name; an automatic save adds a numbered suffix if that name is taken.
- `WavFileWriter` streams to a temporary sibling and publishes on close. A take stops at the most a RIFF header can name (`kMaxDataBytes`, 4 GiB, 6 h 12 min of 48 kHz stereo): the rest is dropped and the close says so.

## A take nobody stopped

Saved at quit in the user data folder, the WAV and the AY capture alike (`MainWindow::saveAudioTakesAtQuit`), as the `.mid` ones are: under a free numbered name, never over a file. The AY capture and the `.mid` share `pom2::writeNewFileUnderFreeName` (`AtomicFileReplace.h`) and fall back to the system's temporary folder when the user data folder refuses them.

## Headless

In `pom2_headless --wav` the device is **Offline** and the tool mixes after each frame exactly the samples the emulated cycles owe, so two runs give the same file (`headless_audio_capture_repeatable`, with `tests/testport/tune.bin`).

Tests: `ay_music_export` (card render, VGM part byte, the RIFF limit), `headless_audio_capture_repeatable`.
