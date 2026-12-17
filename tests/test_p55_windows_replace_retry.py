"""P55: a write waits out another program that holds the file it replaces.

A virus scanner, the search indexer or a cloud-sync client opens a file that
was just written, for a moment. While it does, Windows refuses to rename over
it, and an append replaces the channel's `.tmet` every time: such a write
failed with "cannot replace ...: Access is denied." now and then on users'
machines, never in CI. The C++ suite pins the retry, its budget and the errors
it leaves alone (core/tests/test_durability.cpp); this pins it through the
Writer. Other systems rename over an open file, so there is nothing to wait for.
"""
from __future__ import annotations

import sys
import threading
import time

import numpy as np
import pytest

import mef3io

pytestmark = pytest.mark.skipif(
    sys.platform != "win32", reason="only Windows refuses a rename over an open file"
)

START = 1_600_000_000_000_000
FS = 1000.0


def test_an_append_waits_out_a_program_holding_the_tmet(tmp_path):
    path = tmp_path / "s.mefd"
    a = np.arange(5000, dtype=np.int32)
    b = np.arange(5000, 10_000, dtype=np.int32)
    with mef3io.Writer(str(path), overwrite=True) as w:
        w.write_int32("c", a, 0.1, START, FS)
        (tmet,) = path.glob("c.timd/*.segd/*.tmet")
        held = open(tmet, "rb")  # Python's open() does not share delete: the rename is refused
        let_go = threading.Timer(0.3, held.close)
        let_go.start()
        try:
            t0 = time.monotonic()
            w.write_int32("c", b, 0.1, START + 5_000_000, FS)  # appends: replaces the .tmet
            took = time.monotonic() - t0
        finally:
            let_go.cancel()
            let_go.join()
            held.close()
    assert took >= 0.25  # refused first, so the hold was real; published once let go
    with mef3io.Reader(str(path)) as r:
        x = r.read("c", START, START + 10_000_000)
    np.testing.assert_allclose(x, np.concatenate([a, b]) * 0.1)
