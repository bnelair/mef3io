# Unreleased

*Draft; not released yet.*

## Fixes

- **A session with non-UTF-8 metadata text opens again.** Some sessions
  converted from MEF 2 store bytes that are not valid UTF-8 in a section-2
  text field (seen: a 4-byte `channel_description` starting with `0xff` in
  every segment of a channel). `Reader()` raised `UnicodeDecodeError` while
  opening such a session, so no channel of it could be read, even with
  `strict=False`; `inspect()` and `Reader.records()` already decoded such text
  leniently. `Reader.info()` (and so `Reader.metadata`) now decodes every
  stored text field (`units_description`, `session_description`,
  `channel_description`, `reference_description`, `subject_name_1`,
  `subject_name_2`, `subject_id`, `recording_location`) with
  `errors="replace"`: each invalid byte becomes `U+FFFD`, in strict and
  lenient mode. Samples, times and every numeric field are unchanged.

## Upgrading

Nothing to do. A description that used to make the open fail is now returned
with `U+FFFD` in place of its invalid bytes; the bytes on disk are not
changed. `transform_session` and `merge_sessions` copy the original bytes, not
the replaced text; `anonymize_session` clears descriptions as before.
