# Passport MIDI timing bug hunt — 2026-12-06

The review followed assembled Passport MIDI messages into the file recorder
and compared the saved delta times across three transitions.

| Reproduced defect | Fix |
|---|---|
| An ignored MIDI Clock message started the take and introduced a 960-tick lead-in before the first note. | Arm the time origin on the first message the file writer accepts. Use the same filter in the coordinator and writer. |
| Doubling the bus clock on the same card produced a 2880-tick note interval in place of 1920. | Rebase at the last observed bus tick when the rate changes. |
| An observed replug at the same address with a higher tick count produced a 960-tick interval in place of 2880. | Treat the new appearance after an absent frame as a replacement. |

`passport_midi` reads the three delta times from the generated file. The
earlier build emitted 960, 2880 and 960 ticks. The expected values are
0, 1920 and 2880 ticks. Rate transitions use the last UI observation as
their boundary. The test uses the null MIDI backend.
