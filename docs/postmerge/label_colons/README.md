# Form-label colons: dry-run listings per lane tip (2026-11-22)

`python scripts/remove_label_colons.py --show-excluded --root <tip>` on `src/` and `include/` of
each lane tip in the 0.10.0 integration bundle, for the integrator's review before the one
post-merge pass (owner rule 2026-11-19: form labels carry no trailing colon).

Each file lists `path:line: "before" -> "after"  [sink]` for every label the tool would change,
then `EXCLUDED path:line: "text" (reason)` for label-like strings it leaves alone (a sentence, a
multi-line prompt; a radio button would be marked "(review)"), then the count.

Regenerated 2026-11-22 (round 2) after the coordinator's ruling that an input-dialog prompt
(the label argument of `QInputDialog::getText`/`getItem`/`getInt`/`getDouble`) and a check box's
caption (QCheckBox constructor or setText) ending in a colon are label text under owner rule 12.
That turned the 19 "(review)" items of every tip into labels (16 prompts, 3 check boxes); no tip
has a review item left.

| Tip | Labels | Files | Excluded | Of the labels: prompts / check boxes |
|---|---|---|---|---|
| v094-integration | 214 | 20 | 2 | 16 / 3 |
| v094-webengine | 214 | 20 | 2 | 16 / 3 |
| v095-chat | 214 | 20 | 2 | 16 / 3 |
| v0100-flows | 214 | 20 | 2 | 16 / 3 |
| v094-l13-ui | 212 | 21 | 2 | 16 / 3 |
| v094-l14-ui-std | 212 | 21 | 2 | 16 / 3 |
| v094-l15-busy | 212 | 21 | 2 | 16 / 3 |
| v094-l4-ai | 211 | 20 | 2 | 16 / 3 |

The UI lanes (l13, l14, l15) move the "Target path:"/"File system:" rows into
`src/gui/location_picker.cpp` and add "If a name exists:" in `organizer_panel.cpp`; l4-ai lacks
three labels the integration line has. On the merged tree, rerun the tool rather than reusing a
listing: `--dry-run` to review, `--apply` to change, the pinned clang-format on the changed
files (a shorter label can let a wrapped call fit on one line: one in `wifi_manager_panel.cpp`),
then `scripts/check_label_colons.ps1 -UpdateBaseline` (which empties the baseline). Four test
sites compare a label's text with its colon and change with it (see branch `pm-colons-demo`):
`test_diagnostic_benchmark_panel.cpp` "Hottest disk:" and `test_partition_manager_panel.cpp`
"Status:", "Swap page size:", "Volume password:", "Recovery key:"; the last four are
absence/hidden checks that would otherwise pass vacuously.
