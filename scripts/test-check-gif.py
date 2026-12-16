#!/usr/bin/env python3
"""Offline self-test for the pixel-art GIF gate (check-gif.py).

Uses committed tiny GIF fixtures under scripts/fixtures/gif/:
  - valid-pass.gif            passes every gate check
  - off-palette-frame.gif     one deliberately off-palette magenta pixel in frame 2
  - mismatched-seam.gif       last frame differs from the first
  - mixed-60-70ms-delay.gif   alternating 60/70 ms delays (15 fps, not uniform 20 fps)

Requires Pillow and numpy, the same dependencies as the gate itself.
"""

from __future__ import annotations

import importlib.util
import json
import subprocess
import sys
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parent
GATE = HERE / "check-gif.py"
FIXTURES = HERE / "fixtures" / "gif"
PALETTE = FIXTURES / "palette.json"


def load_gate():
    spec = importlib.util.spec_from_file_location("check_gif", GATE)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


class GateFixtureTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls) -> None:
        cls.gate = load_gate()

    def assertOnlyFailure(self, result: dict, expected: str) -> None:
        failed = sorted(name for name, passed in result["checks"].items() if not passed)
        self.assertEqual(failed, [expected], f"unexpected failed checks: {failed}")
        self.assertFalse(result["ok"])

    def test_valid_fixture_passes(self) -> None:
        result = self.gate.check(FIXTURES / "valid-pass.gif", PALETTE, 8, 8, 0.15, 20.0)
        self.assertTrue(result["ok"], result)
        self.assertEqual(result["delay_ms"], [50])
        self.assertTrue(result["uniform_delay"])
        self.assertEqual(result["fps"], 20.0)
        self.assertEqual(result["duration_s"], 0.15)
        self.assertEqual(result["seam_max_diff"], 0)
        self.assertTrue(result["palette_exact"])

    def test_off_palette_frame_fails_exact_palette(self) -> None:
        result = self.gate.check(FIXTURES / "off-palette-frame.gif", PALETTE, 8, 8, 0.15, 20.0)
        self.assertFalse(result["palette_exact"])
        self.assertEqual(result["non_palette_colors"], ["#FF00FF"])
        self.assertOnlyFailure(result, "exact_palette")

    def test_mismatched_seam_fails_seam_identical(self) -> None:
        result = self.gate.check(FIXTURES / "mismatched-seam.gif", PALETTE, 8, 8, 0.15, 20.0)
        self.assertGreater(result["seam_max_diff"], 0)
        self.assertOnlyFailure(result, "seam_identical")

    def test_mixed_60_70ms_delay_fails_uniform_delay_and_fps(self) -> None:
        result = self.gate.check(FIXTURES / "mixed-60-70ms-delay.gif", PALETTE, 8, 8, 0.39, 20.0)
        self.assertEqual(result["delay_ms"], [60, 70])
        self.assertFalse(result["uniform_delay"])
        self.assertFalse(result["checks"]["fps"])
        self.assertTrue(result["checks"]["duration"])
        failed = sorted(name for name, passed in result["checks"].items() if not passed)
        self.assertEqual(failed, ["fps", "uniform_delay"])
        self.assertFalse(result["ok"])


class GateCliTest(unittest.TestCase):
    def run_gate(self, gif: str, duration: str) -> subprocess.CompletedProcess[str]:
        return subprocess.run(
            [
                sys.executable,
                str(GATE),
                str(FIXTURES / gif),
                str(PALETTE),
                "8",
                "8",
                duration,
                "20",
            ],
            capture_output=True,
            text=True,
            encoding="utf-8",
        )

    def test_cli_exits_zero_for_passing_fixture(self) -> None:
        proc = self.run_gate("valid-pass.gif", "0.15")
        self.assertEqual(proc.returncode, 0, proc.stderr)
        self.assertTrue(json.loads(proc.stdout)["ok"])

    def test_cli_exits_one_for_off_palette_fixture(self) -> None:
        proc = self.run_gate("off-palette-frame.gif", "0.15")
        self.assertEqual(proc.returncode, 1, proc.stderr)
        result = json.loads(proc.stdout)
        self.assertFalse(result["ok"])
        self.assertFalse(result["checks"]["exact_palette"])


if __name__ == "__main__":
    unittest.main()
