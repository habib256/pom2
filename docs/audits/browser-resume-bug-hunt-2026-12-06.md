# Browser resume bug hunt — 2026-12-06

The review followed Automatic resume through page hide, linked visits,
fallback after a failed restore, and a failure to publish the repaired marker.

| Defect | Evidence and correction |
|---|---|
| An archive captured during page hide recorded the controller's temporary pause while the marker recorded the intended running mode. | Reproduced by saving a running checkpoint with the controller parked and decoding its RUNSTATE. The archive now receives the same intent as the marker. |
| An older archive restored in the mode of the failed newer one. A later write could also fill the slot still selected by the obsolete marker before it repaired the marker. | The fallback uses its archive's run state and commits its marker first. If that commit fails, retries repair it before writing another archive. |
| A linked visit forgot which archive the marker selected. An explicit retry could overwrite the selected archive before publishing the replacement. | Read the active index on the linked visit without loading the archive. Retry writes the inactive slot first. |

`browser_session_store` checks both run-state records, verifies the archive
retained on a linked retry, and injects a marker repair failure after a
successful fallback. The marker syntax is unchanged. IndexedDB durability
still depends on the browser's asynchronous flush.
