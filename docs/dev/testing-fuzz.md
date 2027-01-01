# Test build flags and parser fuzz smokes

Why tests keep their asserts, what `fuzz_disk_image` and `fuzz_snapshot` cover, and how to soak them under sanitizers.

Files: `tests/CMakeLists.txt`, `tests/fuzz_disk_image_test.cpp`, `tests/fuzz_snapshot_test.cpp`

## Asserts in tests

Tests inherit the parent's `-O3 -DNDEBUG`, which would strip `assert()`.
`tests/CMakeLists.txt` adds `-UNDEBUG`.

## Running the fuzzers

Both are bounded (~2.0 s and ~0.1 s), deterministic (fixed seed → a failure
reproduces exactly), and take `<seed> <iters>` for a longer soak. A plain build
only catches an outright crash: run them under sanitizers after touching any
loader.

```bash
cmake -B build_asan -DCMAKE_CXX_FLAGS="-fsanitize=address,undefined" \
      -DCMAKE_EXE_LINKER_FLAGS="-fsanitize=address,undefined"
cmake --build build_asan -j8 --target test_fuzz_disk_image test_fuzz_snapshot
(cd build_asan && ctest -R fuzz_)
```

## What they cover

A disk image and a snapshot are both "a file the user got from somewhere", and
each loader walks a structure driven by lengths and offsets that came out of that
file: the two widest untrusted-input surfaces.

`SnapshotReader` reads everything through an istream over a bounded streambuf, so
that layer cannot over-read by construction — its guards exist to stop unbounded
*allocation*, and the fuzzer cannot prove more there. The raw-pointer parser
downstream is `Memory::loadSnapshotState`, reached through the MEX section.

## Design rules

- **Seeds are synthesised, never read from `disks_5.4/` or `hdv/`.** Those
  folders track only a handful of the author's own disks; the rest come from the
  test-media archive, so a corpus-reading fuzzer would test whatever a given
  checkout happens to hold — nothing, on a fresh clone — and pass, the worst
  possible failure.
- **Seeds are valid containers, not noise.** Random bytes are rejected at the
  magic and never reach the walker. `fuzz_snapshot` prints its acceptance rate
  and asserts a floor on it, so a change that starts rejecting every mutant is
  visible.
- **Mutation is structure-aware.** The fields that matter are four bytes each in
  a 160–250 KB file, so blind byte-flips never land on one, even in hundreds of
  rounds. Both harnesses parse the container and aim at the numbers the loader
  trusts: WOZ chunk lengths, TMAP indices and the TRKS start/count/bit-count
  triple; snapshot section lengths and names.
- **The golden snapshot comes from a populated machine** (NSC, IWM, SmartPort
  hub, two Sony drives, a Disk II with media), and both doors are fuzzed. From a
  bare `Memory` every card section has length 0 and no mutation reaches its
  parser; `transactional = true` rejects any SLOT section outright, so the Disk
  II v4 and SmartPort v2 tails are reached only through the non-transactional
  door. A new section must be present in that machine: a fuzzer that never
  reaches the new code is a passing test that proves nothing. (This coverage is
  what exposed the IWM hang, docs/dev/storage-iwm.md § IWM (`IWMDevice`).)
- **Verify by sabotage**, the only evidence that matters for a fuzzer: removing
  `Disk35Image::loadBitstream`'s payload bounds check is caught as an ASan fault
  in `cellsFromPackedBits`; disabling `Memory::loadSnapshotState`'s `need()`
  length check is caught as a heap-buffer-overflow.
