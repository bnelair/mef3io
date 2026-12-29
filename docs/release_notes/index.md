# Release notes

What changed in each version of mef3io, and what an upgrade asks of you.
Newest first.

| Version | Released | Main changes |
|---|---|---|
| [Unreleased](unreleased.md) | — | the last samples of a rare block (about 1 in several million) no longer read back wrong or fail with `RED keysample truncated`; existing files read correctly without a rewrite |
| [2.4.2](2.4.2.md) | 2026-12-17 | Windows: a write waits up to 10 s for another program (virus scanner, indexer, sync client) that holds the file it replaces, instead of failing with "Access is denied" |
| [2.4.1](2.4.1.md) | 2026-12-17 | a session with non-UTF-8 metadata text (e.g. converted from MEF 2) opens again: `Reader.info()` decodes stored text with `errors="replace"` |
| [2.4.0](2.4.0.md) | 2026-11-18 | `remove_annotations` (take a stored annotation back, crash-safely; `write_annotations` still only appends), readers raise `edit-interrupted` during an interrupted edit, validator check `records.interrupted-edit`; opt-in `Reader(open_files=)` keeps data files open between calls (`release_files()`); `time_range` reads less: about 59% fewer file requests |
| [2.3.0](2.3.0.md) | 2026-11-07 | windowed merge no longer drops a source's window when a segment header time is stale (#184; affected `merge_sessions(time_ranges=)` of 2.2.0), much cheaper checks of a short window on network drives, merge warns on mixed units (`MixedUnitsWarning`, validator `units.mixed`), `MixedFactorsWarning` for channels `mef_tools` reads as zeros |
| [2.2.0](2.2.0.md) | 2026-11-04 | one-call merge pipeline (per-source time ranges, anonymize, `n_threads`), `records="drop"` for copies, far fewer file opens on network drives, Windows non-Latin paths, merge fix in Linux wheels |
| [2.1.1](2.1.1.md) | 2026-10-31 | annotations in password-protected sessions are never plaintext (#167), validator check `records.encryption` |
| [2.1.0](2.1.0.md) | — | multi-channel writes (`write_int32_many`, `write_many`), opt-in `Writer(flush="close")` |
| [2.0.1](2.0.1.md) | 2026-10-26 | `write_annotations` only ever appends (never replaces stored annotations), recovery of interrupted annotation appends, recover/repair always keep a backup |
| [2.0.0](2.0.0.md) | 2026-10-26 | breaking: one `n_threads` per object and a parallel open, `durability=` replaced by `flush()` / `wait_for_disk`; multi-channel reads, per-segment conversion factors, `anonymize_session` keeps times by default, `precision="step"`, clamped out-of-range samples, recovery for every crash state |
| [1.6.0](1.6.0.md) | 2026-10-22 | `MultiReader`: several recordings read as one |
| [1.5.1](1.5.1.md) | 2026-10-21 | `Reader.block_envelope`: per-block min/max from the block index alone, for viewers |
| [1.5.0](1.5.0.md) | 2026-10-20 | `transform_session` (modified copies), cut with `time_range=`, `merge_sessions`, `rename_session` and name checks, safer anonymized text, a read starting half a sample off the grid no longer returns a NaN (#129) |
| [1.4.0](1.4.0.md) | 2026-10-16 | `anonymize_session` and `anonymize.check`: de-identified copies with every date moved; opening a session no longer freezes other Python threads; one `Reader` shared safely between threads; warnings carry the path as data (`MefWarning`); `inspect()` reports legacy password matches and channel descriptions |
| [1.3.0](1.3.0.md) | 2026-10-16 | `inspect()`, cancelling and progress, encrypted data blocks from other writers decoded correctly, safer `extract_session(overwrite=True)` |
| [1.2.0](1.2.0.md) | 2026-10-15 | lenient reading (`strict=False`), records at every level, provenance stamp, faster snapshot cache, recording-time-offset fixes |
| [1.1.4](1.1.4.md) | 2026-09-21 | Windows: `durability="full"` appends and non-ASCII paths |
| [1.1.3](1.1.3.md) | 2026-09-21 | validator, repair and recovery; appends that cost only the new data; buffer-size declarations fixed |
| [1.1.2](1.1.2.md) | 2026-08-05 | overlapping blocks decoded correctly in parallel; padded metadata files accepted |
| [1.1.1](1.1.1.md) | 2026-07-07 | single-file `.mefd.tar` sessions |
| [1.1.0](1.1.0.md) | 2026-07-04 | subject and acquisition metadata |
| [1.0.1](1.0.1.md) | 2026-07-04 | documentation only |
| [1.0.0](1.0.0.md) | 2026-07-04 | one MATLAB bundle for all platforms |
| [0.3.0](0.3.0.md) | 2026-07-03 | first release on PyPI |
| [0.2.0](0.2.0.md) | 2026-07-03 | first feature set (not published to PyPI) |
