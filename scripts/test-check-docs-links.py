#!/usr/bin/env python3
"""Offline self-test for the absolute-path guard in check-docs-links.py.

Line-level cases pin the guard's shapes and allowlist. End-to-end cases run
the gate in a throwaway git repository, so the tracked-file scope is covered
too. Needs only the Python standard library and git on PATH.
"""

from __future__ import annotations

import importlib.util
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

GATE = Path(__file__).resolve().with_name("check-docs-links.py")

_spec = importlib.util.spec_from_file_location("check_docs_links", GATE)
gate = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(gate)

# The line that leaked the maintainer's workspace path into assets/gifs/README.md.
LEAKED_LINE = (
    "at `E:/Jaco/Projects/rf-sim/gif-series` (`$GIF_SERIES` below). "
    "Only the finished GIFs and this"
)


class AbsolutePathLineTest(unittest.TestCase):
    def assertFlags(self, line: str, token: str) -> None:
        found = gate.absolute_paths_in_line(line)
        self.assertIn(token, found, f"expected {token!r} flagged in {line!r}")

    def assertPasses(self, line: str) -> None:
        found = gate.absolute_paths_in_line(line)
        self.assertEqual(found, [], f"expected no absolute path in {line!r}")

    def test_leaked_workspace_line_fails(self) -> None:
        self.assertFlags(LEAKED_LINE, "E:/Jaco/Projects/rf-sim/gif-series")

    def test_leaked_default_assignment_fails(self) -> None:
        self.assertFlags(
            "GIF_SERIES=${GIF_SERIES:-E:/Jaco/Projects/rf-sim/gif-series}",
            "E:/Jaco/Projects/rf-sim/gif-series",
        )

    def test_windows_user_profile_fails(self) -> None:
        self.assertFlags("open C:\\Users\\alice\\repo", "C:\\Users\\alice\\repo")

    def test_drive_letter_path_fails(self) -> None:
        self.assertFlags("build in D:\\games\\rf", "D:\\games\\rf")

    def test_posix_home_fails(self) -> None:
        self.assertFlags("clone to /home/alice/src", "/home/alice/src")

    def test_posix_root_after_whitespace_fails(self) -> None:
        self.assertFlags("mounted at /opt/x here", "/opt/x")

    def test_macos_home_fails(self) -> None:
        self.assertFlags("cd /Users/alice/src", "/Users/alice/src")

    def test_unc_share_fails(self) -> None:
        self.assertFlags("map \\\\fileserver\\share\\x", "\\\\fileserver\\share\\x")

    def test_sibling_relative_path_passes(self) -> None:
        self.assertPasses("at `../gif-series` (`$GIF_SERIES` below).")

    def test_allowlisted_windows_path_passes(self) -> None:
        self.assertPasses("copy the DLLs to C:\\Windows\\System32")

    def test_allowlisted_program_files_passes(self) -> None:
        self.assertPasses("installed under C:\\Program Files\\RF Simulator")

    def test_allowlisted_mingw_prefix_passes(self) -> None:
        self.assertPasses("sets it to a path such as `C:/mingw64`.")

    def test_allowlisted_posix_paths_pass(self) -> None:
        self.assertPasses("run /usr/bin/env python3 or /usr/local/bin/tool")
        self.assertPasses("read /etc/os-release and /tmp/out.log")

    def test_allowlist_matches_whole_path_component_only(self) -> None:
        self.assertFlags("scratch in /tmpdir/x", "/tmpdir/x")
        self.assertFlags("config in /etcetera/x", "/etcetera/x")

    def test_url_path_and_placeholder_pass(self) -> None:
        self.assertPasses("see https://example.com/home/alice for details")
        self.assertPasses("pass --dir \"<install-folder>\" and ~/notes")

    def test_mixed_line_reports_only_the_unlisted_path(self) -> None:
        found = gate.absolute_paths_in_line("C:\\Windows\\x and E:/Jaco/y")
        self.assertEqual(found, ["E:/Jaco/y"])


class TrackedMarkdownGateTest(unittest.TestCase):
    def setUp(self) -> None:
        self._tmp = tempfile.TemporaryDirectory()
        self.repo = Path(self._tmp.name)
        subprocess.run(["git", "init", "-q"], cwd=self.repo, check=True)
        self.write("docs/README.md", "# Docs\n")

    def tearDown(self) -> None:
        self._tmp.cleanup()

    def write(self, name: str, text: str) -> None:
        path = self.repo / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text, encoding="utf-8")

    def track(self, *names: str) -> None:
        subprocess.run(["git", "add", "--", *names], cwd=self.repo, check=True)

    def run_gate(self) -> subprocess.CompletedProcess[str]:
        return subprocess.run(
            [sys.executable, str(GATE), "docs"],
            cwd=self.repo,
            capture_output=True,
            text=True,
            encoding="utf-8",
        )

    def test_tracked_leak_fails_with_file_and_line(self) -> None:
        self.write("assets/gifs/README.md", "# Promo\n\n" + LEAKED_LINE + "\n")
        self.track("docs/README.md", "assets/gifs/README.md")
        result = self.run_gate()
        self.assertEqual(result.returncode, 1, result.stderr)
        self.assertIn("assets/gifs/README.md:3", result.stderr)
        self.assertIn("E:/Jaco/Projects/rf-sim/gif-series", result.stderr)

    def test_tracked_relative_path_passes(self) -> None:
        self.write(
            "assets/gifs/README.md",
            "Workspace: `../gif-series` relative to the repository root.\n",
        )
        self.track("docs/README.md", "assets/gifs/README.md")
        result = self.run_gate()
        self.assertEqual(result.returncode, 0, result.stderr)

    def test_untracked_markdown_is_not_scanned(self) -> None:
        self.write("notes/scratch.md", LEAKED_LINE + "\n")
        self.track("docs/README.md")
        result = self.run_gate()
        self.assertEqual(result.returncode, 0, result.stderr)

    def test_generated_openwiki_is_excluded(self) -> None:
        self.write("openwiki/build.md", LEAKED_LINE + "\n")
        self.track("docs/README.md", "openwiki/build.md")
        result = self.run_gate()
        self.assertEqual(result.returncode, 0, result.stderr)

    def test_leak_inside_fenced_code_block_fails(self) -> None:
        # The path guard reads every line, fenced or not: the leaked line was a shell command.
        self.write(
            "assets/gifs/README.md",
            "```bash\nGIF_SERIES=${GIF_SERIES:-E:/Jaco/Projects/rf-sim/gif-series}\n```\n",
        )
        self.track("docs/README.md", "assets/gifs/README.md")
        result = self.run_gate()
        self.assertEqual(result.returncode, 1, result.stderr)
        self.assertIn("assets/gifs/README.md:2", result.stderr)


if __name__ == "__main__":
    unittest.main()
