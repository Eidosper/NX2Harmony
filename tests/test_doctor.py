"""Environment checks: game-specific tools (Ocarina of Time's nxnative / zstd) are asked for only when that game is
actually in the player's library folder, not for every BOTW / TOTK player."""
from __future__ import annotations

import json
import struct
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

REPO = Path(__file__).resolve().parents[1]
if str(REPO) not in sys.path:
    sys.path.insert(0, str(REPO))

from nx2h import config, doctor  # noqa: E402

OOT = "0400486024DEC000"
TOTK = "0100F2C0115B6000"


def fake_nup(title: str) -> bytes:
    """A minimal NUP whose table of contents names one base title; scan only reads that header."""
    head = bytearray(0xB0)
    head[0:4] = b"NUP\x01"
    head[0x80:0x84] = b"TOC\x01"
    struct.pack_into("<I", head, 0x84, 1)
    record = struct.pack("<QIIIIBB", int(title, 16), 0, 0, 0, 0, 0, 0)
    return bytes(head) + record.ljust(0x40, b"\0") + b"\0" * (1 << 20)


class LibraryDetection(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        p = mock.patch.object(config, "LOCAL", self.root / "nx2h.local.json")
        p.start()
        self.addCleanup(p.stop)

    def test_no_library_or_no_matching_game(self):
        self.assertFalse(doctor._game_in_library(OOT))
        lib = self.root / "library"
        lib.mkdir()
        config.save_local(library=str(lib))
        self.assertFalse(doctor._game_in_library(OOT))

    def test_oot_is_detected_only_when_its_files_are_there(self):
        lib = self.root / "library"
        lib.mkdir()
        config.save_local(library=str(lib))
        (lib / f"OOT [{OOT}][v131072].nup").write_bytes(fake_nup(OOT))
        self.assertTrue(doctor._game_in_library(OOT))
        self.assertFalse(doctor._game_in_library(TOTK))


if __name__ == "__main__":
    unittest.main()