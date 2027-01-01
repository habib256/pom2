# Document previews, export and BASIC listings, 1 January 2027

The same 100 named cases ran on macOS before and after the fixes. Forty-five
failed before correction and all passed afterwards. The numbers count cases.
Related failures share a correction where the same code handles several inputs.

| Area | IDs | Failed before | Failed after |
|---|---|---:|---:|
| AppleWorks Spreadsheet | 001–025 | 10 | 0 |
| AppleWorks Database and Business BASIC | 026–040 | 7 | 0 |
| Preview names, CSV and picture shaping | 041–065 | 12 | 0 |
| Applesoft text and tokens | 066–090 | 9 | 0 |
| BASIC detection in RAM and Integer BASIC | 091–100 | 7 | 0 |

## Reproduction

The [test source](../../tests/document_boundaries_test.cpp) constructs records,
pixel buffers and RAM contents in memory. Run the executable for a result per
case or select `document_boundaries` in CTest.

```sh
cmake --build build --target test_document_boundaries
./build/tests/test_document_boundaries
```

## Reproduced failures

Locations refer to corrected sources under `src/`. ClassicDocuments.cpp and
PreviewExport.cpp are in `src/diskcommander/`.

| Failed IDs | Location | Previous effect and correction |
|---|---|---|
| 013–014 | ClassicDocuments.cpp:191 | Twelve significant digits changed 1.0000000000000002 to 1 and rounded a 13-digit integer. Increase precision until the printed number reads back identically. |
| 006–008 | ClassicDocuments.cpp:246 | Relative references displayed zero, negative or oversized row numbers. Show `#REF` outside the one-based 16-bit row range. |
| 010 | ClassicDocuments.cpp:257 | A quote in a formula string terminated the displayed literal early. Double embedded quotes before CSV quoting. |
| 020, 028–029 | ClassicDocuments.cpp:161,292 | A skip past the last spreadsheet column or database field was accepted at record end. Validate the position after each skip. |
| 022 | ClassicDocuments.cpp:284 | A trailing empty sheet row vanished. Track the row even if it contains no cells. |
| 023–024 | ClassicDocuments.cpp:318 | Repeated fill characters inserted NUL or line breaks in exported text. Replace nonprinting fill characters with question marks. |
| 032–033 | ClassicDocuments.cpp:26 | A CRLF field break appeared twice, including with the high bits set. Consume the pair as one break. |
| 038 | ClassicDocuments.cpp:49 | A Business BASIC line sent ASCII DEL to the preview. Use the same placeholder as for other controls. |
| 039–040 | ClassicDocuments.cpp:332 | Reusing an output object mixed old records or error text into a new document. Publish a fresh preview for recognised types. |
| 042–047, 049–050 | PreviewExport.cpp:27 | Suggested output names retained reserved device names, illegal characters or dot components. Apply the shared host naming rules and use a fallback for dot components. |
| 061, 063–065 | PreviewExport.cpp:90 | A very small aspect overflowed rounding. Invalid dimensions kept a spurious height or threw while reserving storage. Clamp before rounding and clear invalid output. |
| 066–073, 076 | ApplesoftListing.cpp:124 | A modified program could lose raw letters, punctuation or whitespace when typed back without a warning. Report affected bytes outside literal regions. |
| 094–099 | ApplesoftListing.cpp:71, basiclisting/BasicListing.cpp:17 | Incomplete Applesoft data hid an Integer BASIC program or produced a false listing. Require a closing link for dialect detection and discard stale diagnostics. |
| 100 | IntegerBasicListing.cpp:137 | A line missing its final token appeared in the listing. Stop before that incomplete record. |

## Checks

The other 55 cases passed throughout, including valid relative references,
printable fills, CSV escaping, normal pixel shapes, literal text and BASIC
round trips. A zero-column skip stays a no-op. The synthetic picture tests
check row shaping and suggested names, without opening a native save dialog.

The 100 cases also passed under AddressSanitizer and UndefinedBehaviorSanitizer.
The targeted CTest run included `document_boundaries`, `applesoft_tokenizer`,
`integer_basic_listing`, `dos33_disk_fs`, `disk_archive`, `disk_file_preview`,
`disk_preview_formats` and `disk_preview_media`.
