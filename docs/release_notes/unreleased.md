# Unreleased

*Draft; not released yet.*

## Fixes

- **The last samples of a rare block no longer read back wrong.** In about one
  block in several million, the padding after a compressed block was decoded as
  data. The last sample or samples came back wrong, by one count up to hundreds
  of millions, or the read failed with `FormatError: RED keysample truncated`.
  The block CRC was valid, so the validator reported nothing. All earlier
  versions are affected, and so are meflib and pymef.
    - **Reading:** existing files now read correctly, also those written by
      pymef or `mef_tools`.
    - **Writing:** the affected blocks get two more bytes, so older mef3io
      versions and pymef read them correctly too. All other blocks are
      unchanged.

## Upgrading

Recordings do not need to be rewritten. Data that an earlier version decoded and
saved again (a trimmed, downsampled or converted copy) may hold a wrong value
that cannot be detected; make such copies again from the original.
