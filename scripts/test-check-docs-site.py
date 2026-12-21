#!/usr/bin/env python3
"""Offline self-test for scripts/check-docs-site.py.

Builds small fixture sites in a temp directory and runs the checker's CLI
against them: a clean site must pass, and each broken shape must fail.
"""

from __future__ import annotations

import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

CHECKER = Path(__file__).resolve().parent / "check-docs-site.py"

GOOD_INDEX = """<!doctype html><html><head>
<link rel="canonical" href="https://striderza.github.io/Tiny-RF-Simulator/">
</head><body>
<a href="install/">Install</a>
<a href="install/#setup">Setup</a>
<a href="#top">Top</a>
<a href="https://github.com/striderZA/Tiny-RF-Simulator">Repo</a>
<img src="assets/gifs/demo.gif">
<a id="top"></a>
</body></html>"""

GOOD_INSTALL = """<!doctype html><html><head>
<link rel="canonical" href="https://striderza.github.io/Tiny-RF-Simulator/install/">
</head><body>
<h2 id="setup">Setup</h2>
<a href="../">Home</a>
<a href="../assets/gifs/demo.gif">GIF</a>
</body></html>"""


class SiteCheckerTest(unittest.TestCase):
    def build(self, pages: dict[str, str], extra_files: tuple[str, ...] = ()) -> Path:
        root = Path(self._tmp.name) / "site"
        defaults = {"search/search_index.json": "{}", "404.html": "<html></html>"}
        files = {**defaults, **pages}
        for name, text in files.items():
            path = root / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text(text, encoding="utf-8")
        for name in extra_files:
            path = root / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(b"GIF89a")
        return root

    def run_checker(self, site: Path) -> subprocess.CompletedProcess[str]:
        return subprocess.run(
            [sys.executable, str(CHECKER), str(site)], capture_output=True, text=True, check=False
        )

    def setUp(self) -> None:
        self._tmp = tempfile.TemporaryDirectory()

    def tearDown(self) -> None:
        self._tmp.cleanup()

    def clean_pages(self) -> dict[str, str]:
        return {"index.html": GOOD_INDEX, "install/index.html": GOOD_INSTALL}

    def test_clean_site_passes(self) -> None:
        site = self.build(self.clean_pages(), extra_files=("assets/gifs/demo.gif",))
        result = self.run_checker(site)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn("docs site check: OK", result.stdout)

    def test_missing_target_fails(self) -> None:
        pages = self.clean_pages()
        pages["index.html"] = GOOD_INDEX.replace('href="install/"', 'href="missing/"')
        result = self.run_checker(self.build(pages, extra_files=("assets/gifs/demo.gif",)))
        self.assertEqual(result.returncode, 1)
        self.assertIn("missing target: missing/", result.stderr)

    def test_missing_directory_index_fails(self) -> None:
        # install/ is linked but no install/index.html is built.
        pages = {"index.html": GOOD_INDEX}
        result = self.run_checker(self.build(pages, extra_files=("assets/gifs/demo.gif",)))
        self.assertEqual(result.returncode, 1)
        self.assertIn("missing target: install/", result.stderr)

    def test_bad_anchor_fails(self) -> None:
        pages = self.clean_pages()
        pages["index.html"] = GOOD_INDEX.replace("install/#setup", "install/#nope")
        result = self.run_checker(self.build(pages, extra_files=("assets/gifs/demo.gif",)))
        self.assertEqual(result.returncode, 1)
        self.assertIn("no anchor #nope", result.stderr)

    def test_root_absolute_outside_base_fails(self) -> None:
        pages = self.clean_pages()
        pages["install/index.html"] = GOOD_INSTALL.replace('href="../"', 'href="/install/"')
        result = self.run_checker(self.build(pages, extra_files=("assets/gifs/demo.gif",)))
        self.assertEqual(result.returncode, 1)
        self.assertIn("outside base path /Tiny-RF-Simulator/", result.stderr)

    def test_root_absolute_under_base_passes(self) -> None:
        pages = self.clean_pages()
        pages["install/index.html"] = GOOD_INSTALL.replace('href="../"', 'href="/Tiny-RF-Simulator/"')
        result = self.run_checker(self.build(pages, extra_files=("assets/gifs/demo.gif",)))
        self.assertEqual(result.returncode, 0, result.stderr)

    def test_reference_escaping_site_fails(self) -> None:
        pages = self.clean_pages()
        pages["install/index.html"] = GOOD_INSTALL.replace('href="../"', 'href="../../"')
        result = self.run_checker(self.build(pages, extra_files=("assets/gifs/demo.gif",)))
        self.assertEqual(result.returncode, 1)
        self.assertIn("escapes the site", result.stderr)

    def test_missing_asset_fails(self) -> None:
        result = self.run_checker(self.build(self.clean_pages()))
        self.assertEqual(result.returncode, 1)
        self.assertIn("missing target: assets/gifs/demo.gif", result.stderr)

    def test_missing_search_index_fails(self) -> None:
        site = self.build(self.clean_pages(), extra_files=("assets/gifs/demo.gif",))
        (site / "search/search_index.json").unlink()
        result = self.run_checker(site)
        self.assertEqual(result.returncode, 1)
        self.assertIn("required file missing: search/search_index.json", result.stderr)

    def test_meta_refresh_redirect_target_checked(self) -> None:
        redirect = (
            '<!doctype html><html><head><meta http-equiv="refresh" '
            'content="0; url=../agent-mcp/"></head></html>'
        )
        pages = self.clean_pages() | {"agent/index.html": redirect}
        result = self.run_checker(self.build(pages, extra_files=("assets/gifs/demo.gif",)))
        self.assertEqual(result.returncode, 1)
        self.assertIn("missing target: ../agent-mcp/", result.stderr)


if __name__ == "__main__":
    unittest.main()
