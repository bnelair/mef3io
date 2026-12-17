# Unreleased

*Draft; not released yet.*

## Fixes

- **Windows: a write no longer fails when another program holds a file for a
  moment.** Every append replaces the channel's `.tmet` by renaming a new one
  over it, and Windows refuses that rename while another program has either
  file open. Virus scanners, the search indexer and cloud-sync or backup
  clients do that briefly after a file is written, so an append failed now and
  then with `IoError: cannot replace ...: Access is denied.` The rename is now
  tried again, with growing waits, for up to 10 seconds; recovery and
  annotation edits, which publish files the same way, get the same retry. Any
  other error still fails at once. Only Windows changes.

## Upgrading

Nothing to do. A file held for longer than 10 seconds still makes the write
fail, now 10 seconds later (per file) and with `(still refused after N ms)` at
the end of the message, which still starts with `cannot replace`. A read-only
file still fails at once.
