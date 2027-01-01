# Adversarial regression tests, 1 January 2027, round 2

Each of the 45 cases below failed before its fix. The C++ tests use local
fixtures. The archive tests inspect extracted bytes and playlist contents.
Line numbers refer to the corrected source.

## Host text and file names

Run `host_text_edges`. Related tests include `ai_control_json`,
`ai_control_server_smoke`, `disk_archive` and `utf8_paths`.

| # | Location under src | Reproduction and correction |
|---|---|---|
| 1 | AiControlJson.h:307 | A quoted "true" enabled a flag. Require a boolean literal. |
| 2 | AiControlJson.h:211 | The second field of a nested object shadowed an outer path. Skip nested values including their quoted strings. |
| 3 | AiControlJson.h:83 | `na%6De=A%26B%3Dc` missed the name lookup. Decode both parts after splitting. |
| 4 | AiControlJson.h:356 | `00XX` replaced the caller's bytes with a partial result. Commit after both digits of every byte decode. |
| 5 | AiControlJson.h:197 | An unterminated string returned its prefix. Require a closing quote. |
| 6 | AiControlJson.h:189 | An unknown escape silently lost its backslash. Reject invalid escapes. |
| 7 | AiControlJson.h:332 | `12 xyz` supplied 12. Check the delimiter before assigning the integer. |
| 8 | AiControlJson.h:193 | A raw newline passed inside quotes. Require escapes for control bytes. |
| 9 | BugReportUrl.h:92 | The last fact disappeared at the exact byte limit. Check the actual line length. |
| 10 | BugReportUrl.h:93 | A truncation note overflowed a tight limit. Include it only when it fits. |
| 11 | BugReportUrl.h:81 | A 9000-character machine description bypassed the URL budget. Limit the header at a UTF-8 boundary. |
| 12 | GuestNameText.h:59 | CONOUT$.txt survived conversion. Prefix console aliases with an underscore. |
| 13 | GuestNameText.h:56 | LPT².txt survived conversion. Recognise superscript device digits. |
| 14 | GuestNameText.h:60 | A final dot or space could disappear on Windows. Replace the last offending character. |

## Libretro options, profiles and frontend copies

Run `libretro_core_options`, `libretro_machine_profile`, `libretro_pad_profiles`
and `libretro_content_vfs`.

| # | Location under libretro | Reproduction and correction |
|---|---|---|
| 15 | core_options.cpp:368 | A comma-decimal locale changed the handling of 12.5%. Parse with a fixed decimal point. |
| 16 | core_options.cpp:376 | An embedded NUL hid trailing junk in a percentage. Consume the full view. |
| 17 | core_options.cpp:445 | Switching from built-in //c mouse to //e mouse card left the model hidden. Cache the two states separately. |
| 18 | core_options.cpp:459 | A //c offered a MIDI slot card. Hide the option for a slotless model. |
| 19 | machine_profile.cpp:182,206 | Bytes after a short WOZ INFO chunk selected hardware or sector mode. Check the declared length for each field. |
| 20 | machine_profile.cpp:155 | Spaces around a machine list separator lost a model. Trim each token. |
| 21 | machine_profile.cpp:125 | A title after a CR-terminated subtitle was missed. Recognise CR boundaries. |
| 22 | pad_profiles.cpp:87 | Shifted punctuation such as + was unavailable. Map the character to its US key while preserving ASCII. |
| 23 | pad_profiles.cpp:138 | `a=joy` produced an inert action. Reserve joy for D-pad directions. |
| 24 | content_vfs.cpp:181 | A label with an empty path produced a local playlist. Reject it before copying. |
| 25 | content_vfs.cpp:190 | A comment-only playlist returned a usable-looking path. Require a disk row. |

## Debugger imports

Run `debug_import_edges`, `debugger` and `acme_report`.

| # | Location under src | Reproduction and correction |
|---|---|---|
| 26 | Cc65DebugInfo.h:239 | An unresolved scope promoted a label to global. Skip it unless the dump omits all scopes and references root 0. |
| 27 | Cc65DebugInfo.h:113 | A second val attribute replaced the first. Ignore the ambiguous record. |
| 28 | Cc65DebugInfo.h:168 | A parent ID ending in x removed ownership. Require a complete representable reference. |
| 29 | Cc65DebugInfo.h:213 | An empty label became outer::. Require a name before adding scope prefixes. |
| 30 | Cc65DebugInfo.h:203 | A span list ending in +bad still owned its first span. Validate the entire list. |
| 31 | DebuggerSourceMap.h:65 | A comment-only reload erased a working map. Require at least one entry before replacing it. |
| 32 | DebuggerSourceMap.h:58 | main:BFFF-C000 and aux0a15:BFFF-E000 crossed inaccessible memory. Validate each physical piece. |
| 33 | AcmeReport.h:478 | A NUL in a source banner generated an unreadable map. Reject that filename. |
| 34 | AcmeReport.h:465 | Indented banners passed detection but failed conversion. Accept banner indentation while preserving listing columns. |
| 35 | AcmeReport.h:464 | A CR-only listing lost all rows. Use the shared line reader. |

## Archive extraction and playlists

Run `libretro_archive_content`. The tests build small ZIPs with stored entries.

| # | Location in libretro/archive_content.cpp | Reproduction and correction |
|---|---|---|
| 36 | 660 | A CR-only playlist reverted to alphabetical order. Read CR, LF and CRLF. |
| 37 | 675 | 1024 blank lines dropped the next disk. Count mapped disks up to 256 within the member byte limit. |
| 38 | 569 | An empty disk prevented loading a valid sibling. Omit the empty member and report it. |
| 39 | 674 | A missing disk silently shortened the list. Report skipped rows. |
| 40 | 442 | GaMe.dsk matched one of two case variants arbitrarily. Prefer exact spelling and require a unique fallback. |
| 41 | 672 | Decomposed Café missed a composed member. Compare composed names for fallback. |
| 42 | 662 | A NUL in one label invalidated the rewritten list. Drop that row and its pending label. |
| 43 | 442 | A UTF-8 playlist missed a CP437 member. Use the same decoding for lookup and extraction. |
| 44 | 667 | A pathless row transferred its EXTINF label to the next disk. Clear the pending label. |
| 45 | 175 | An unchanged archive reused a zero-byte cache file. Restore it from the nonempty member while retaining nonempty single-link copies. |
