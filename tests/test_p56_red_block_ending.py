"""Blocks whose last samples used to depend on the padding after them.

Checked against the legacy stack in both directions; the codec itself is
covered in core/tests/test_core.cpp.
"""
import numpy as np
import pytest

import mef3io

pytest.importorskip("mef_tools", reason="legacy oracle not installed (pip install mef3io[test])")
pytest.importorskip("pymef", reason="legacy oracle not installed")
from mef_tools.io import MefWriter  # noqa: E402
from pymef.mef_session import MefSession  # noqa: E402

START = 1_700_000_000_000_000
FS = 1000.0

CASES = {
    "one-byte-step": [-137, -155, -2888, -2934, -5328, -5361, -4512, -4530, -4568],
    "full-sample": [-4698, -2419, -2420, -2444, -2468, -415, -435, -459, -1520],
    "unreadable": [
        -1711, -1666, -1636, -1571, -1599, -1584, -1570, -1603, -1593, -1559, -1611, -1010,
        -1053, -987, -948, -891, -889, 811, 781, 739, 787, 794, 751, -204, -210, -230, -217,
        -190, -243, -281, -345, -416, -477, -460, -443, -477, -394, -357, -374, -339, -369,
        -286, -317, -290, -346, -362, -279,
    ],
}


@pytest.fixture(params=CASES.values(), ids=CASES.keys())
def samples(request):
    return np.array(request.param, dtype=np.int32)


def test_pymef_reads_what_mef3io_writes(tmp_path, samples):
    path = str(tmp_path / "ours.mefd")
    with mef3io.Writer(path, block_length=len(samples)) as w:
        w.write_int32("ch", samples, 1.0, START, FS)

    session = MefSession(path, "")
    try:
        got = session.read_ts_channels_sample("ch", [0, len(samples)])
    finally:
        session.close()
    np.testing.assert_array_equal(np.ravel(got), samples)


def test_mef3io_reads_what_the_legacy_stack_writes(tmp_path, samples):
    path = str(tmp_path / "legacy.mefd")
    writer = MefWriter(path, overwrite=True)
    writer.write_data(samples, "ch", START, FS, precision=0)
    del writer

    with mef3io.Reader(path) as r:
        got = r.read_raw("ch")["samples"]
    np.testing.assert_array_equal(got[: len(samples)], samples)
