# ProDOS folder sync and archive boundaries, 1 January 2027

One hundred new checks ran on macOS with synthetic files and mount records.
Forty-one checks failed on the original code. Several exercise different
inputs for the same fault. All 100 pass with the changes.

| Area | Case IDs | Failures before | Failures after |
|---|---|---:|---:|
| Mount history and directory keys | 001–025 | 13 | 0 |
| Host names and metadata tags | 026–040 | 5 | 0 |
| Squeeze trees and run lengths | 041–060 | 8 | 0 |
| Binary II archives | 061–075 | 4 | 0 |
| AppleSingle and catalog display | 076–100 | 11 | 0 |

## Reproduction

The [cases](../../tests/archive_boundary_cases.h) reuse the independent
Squeeze and Binary II fixture writers in [disk_archive_test.cpp](../../tests/disk_archive_test.cpp).
The executable prints an ID and result for each check. CTest registers the
same run as `archive_boundaries`.

```sh
cmake --build build --target test_disk_archive
./build/tests/test_disk_archive --boundaries
```

## Reproduced failures

Locations refer to the corrected source under `src/`. Invalid sync history
was injected directly into the in-memory set. No corrupt record was observed
during ordinary mounting. Similarly the extreme collision test preloads a set
of occupied names, without creating ten thousand files on the host.

| Failed IDs | Location | Previous behaviour and correction |
|---|---|---|
| 007 | ProDOSHostNameMap.cpp:153 | An unknown state became a known zero hash. Remove the old entry without inserting a replacement. |
| 010–013, 015–016 | ProDOSHostNameMap.cpp:129 | Invalid hash text threw an exception or converted a prefix, sign or padded value. Require sixteen complete hexadecimal digits. |
| 014, 017 | ProDOSHostNameMap.cpp:135 | An unknown lock marker was interpreted as unlocked and one dash hid a partial hash. Check both encodings exactly. |
| 018–020 | ProDOSHostNameMap.cpp:139 | A saved leaf containing a NUL, directory component or parent marker was trusted. Ignore the invalid record. |
| 022 | ProDOSHostNameMap.cpp:106 | A POSIX folder containing a literal backslash shared its key with a nested folder. Normalise backslashes only on Windows. |
| 031 | ProDOSHostNameMap.cpp:190 | After 10,000 collisions the first occupied spelling was returned. Search successive suffixes until one is free. Files and folders share the search. |
| 032–035 | HostFileTag.cpp:216 | Empty names, dot components and embedded NULs passed the automatic output-name check. Reject those names. |
| 044, 046 | Squeeze.cpp:151 | Successful empty and nonempty thread reads kept an earlier diagnostic. Clear it on entry. |
| 052–056 | Squeeze.cpp:49 | Cycles, unreachable branches and shared internal nodes passed when the first bit selected a valid leaf. Visit every internal node exactly once before decoding. |
| 059 | Squeeze.cpp:70 | A run fitting the declared length but exceeding the caller's budget blamed the thread length. Report the tighter bound. |
| 062–063 | BinaryII.cpp:71,109 | Inconsistent counts silently lost a declared or trailing member. Check the countdown and look for another header at the next block boundary. Treat 255 as a possible saturated count. |
| 068 | BinaryII.cpp:92 | A squeezed one-byte file failed a one-byte budget because its encoded stream was larger. Decode directly from the archive and charge expanded bytes. |
| 070 | BinaryII.cpp:89 | A sparse member with Squeeze magic was expanded despite its unsupported packing. Preserve its stored bytes. |
| 076 | AppleSingle.cpp:215 | A successful decode retained a previous error. Clear it on success. |
| 086–087 | AppleSingle.cpp:145, diskcommander/ArchiveCatalog.cpp:290 | A two-byte fork opened on a one-byte budget and replaced the prior catalog. Enforce the budget while checking descriptors, before copying data. |
| 092–094 | diskcommander/ArchiveCatalog.cpp:66 | A valid multibyte character let newline, DEL or NUL through to the displayed name. Apply the same control replacement to every encoding. |
| 095–099 | diskcommander/ArchiveCatalog.cpp:66 | Overlong encodings, surrogates and out-of-range code points reached the catalog. Use the shared UTF-8 sequence validator and existing legacy fallback. |

The other 59 checks passed throughout. They include exact output limits,
valid metadata tags, distinct forks, compressed runs, high-byte fields and
Mac Roman or UTF-8 names. The Windows branch of the path test was not run.
