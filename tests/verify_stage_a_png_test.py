#!/usr/bin/env python3
"""阶段 A PNG 截图生成器的标准库单元测试。"""

from __future__ import annotations

import importlib.util
import os
import struct
import tempfile
import unittest
import zlib
from pathlib import Path


ROOT = Path(__file__).resolve().parent.parent
MODULE_PATH = ROOT / "scripts" / "verify_stage_a.py"
SPEC = importlib.util.spec_from_file_location("verify_stage_a", MODULE_PATH)
if SPEC is None or SPEC.loader is None:
    raise RuntimeError(f"cannot load {MODULE_PATH}")
VERIFY_STAGE_A = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(VERIFY_STAGE_A)


class StageAPngTest(unittest.TestCase):
    def test_workspace_path_is_independent_of_caller_cwd(self) -> None:
        original_cwd = Path.cwd()
        with tempfile.TemporaryDirectory() as directory:
            try:
                os.chdir(directory)
                resolved = VERIFY_STAGE_A.workspace_path(
                    "build/cmake/stage_a_status_diagnostic.ppm"
                )
            finally:
                os.chdir(original_cwd)

        self.assertEqual(
            resolved,
            ROOT / "build" / "cmake" / "stage_a_status_diagnostic.ppm",
        )
        self.assertTrue(resolved.is_absolute())

    def test_workspace_path_preserves_absolute_paths(self) -> None:
        absolute = ROOT / "build" / "custom-output.ppm"
        self.assertEqual(VERIFY_STAGE_A.workspace_path(absolute), absolute)

    def test_png_round_trip_preserves_rgb_pixels(self) -> None:
        width = 2
        height = 2
        pixels = bytes(
            [
                0xFF, 0x00, 0x00,
                0x00, 0xFF, 0x00,
                0x00, 0x00, 0xFF,
                0xFF, 0xFF, 0xFF,
            ]
        )
        with tempfile.TemporaryDirectory() as directory:
            output = Path(directory) / "frame.png"
            VERIFY_STAGE_A.write_and_verify_png(output, width, height, pixels)
            encoded = output.read_bytes()

        self.assertTrue(encoded.startswith(b"\x89PNG\r\n\x1a\n"))
        ihdr_length = struct.unpack(">I", encoded[8:12])[0]
        self.assertEqual(ihdr_length, 13)
        self.assertEqual(encoded[12:16], b"IHDR")
        self.assertEqual(
            struct.unpack(">IIBBBBB", encoded[16:29]),
            (width, height, 8, 2, 0, 0, 0),
        )

        offset = 8
        compressed = bytearray()
        while offset < len(encoded):
            length = struct.unpack(">I", encoded[offset:offset + 4])[0]
            chunk_type = encoded[offset + 4:offset + 8]
            payload = encoded[offset + 8:offset + 8 + length]
            if chunk_type == b"IDAT":
                compressed.extend(payload)
            offset += 12 + length
        self.assertEqual(
            zlib.decompress(bytes(compressed)),
            b"\x00" + pixels[:6] + b"\x00" + pixels[6:],
        )

    def test_rejects_wrong_rgb_size(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            output = Path(directory) / "frame.png"
            with self.assertRaisesRegex(RuntimeError, "RGB pixel size mismatch"):
                VERIFY_STAGE_A.write_and_verify_png(output, 2, 2, b"short")
            self.assertFalse(output.exists())


if __name__ == "__main__":
    unittest.main()
