# Corpus video capture (`pom2_corpus --video`)

How a corpus run is recorded frame by frame, and why no frame is skipped or doubled (UI-021).

Files: `src/pom2_corpus.cpp`, `src/Pom2Core.cpp`

- `Core::lastVideoFrameStart()` (= `Memory::videoPublishedFrameStart()`) changes
  once per finished frame. `pom2_corpus` polls it after each 4096-cycle `run()`
  slice — shorter than a frame, so none is skipped or doubled — and renders with
  `renderFrame()`: the frame the beam finished, in emulated time.
- Each frame gives `DIR/<title>/NNNNN.png` and a line `index hash` in
  `frames.txt`, the same 64-bit hash as a corpus check.
- At each `check` step the check's hash must equal the last frame recorded, or
  the title fails.
- With `ffmpeg` on the PATH: `DIR/<title>.mp4` at the exact rate
  (`cpuClockHz/cyclesPerFrame`), scaled nearest-neighbour to 560x384 so 280- and
  560-wide frames share one size.

Pinned by `corpus_video`.
