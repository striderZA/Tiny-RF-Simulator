#!/usr/bin/env python3
"""Validate the built user docs site under its project base path.

Checks every generated HTML page in the site directory:

- every root-absolute link or asset (href, src, canonical, meta refresh) starts
  with the project base path (default /Tiny-RF-Simulator/), so the site works
  under the GitHub Pages project URL;
- every internal reference resolves to a built file, and a directory URL
  resolves to its index.html;
- every #fragment exists as an id or anchor name on its target page;
- the search index that the Material search box loads is present.

External links are not fetched. Usage: python scripts/check-docs-site.py <site-dir>
"""

from __future__ import annotations

import argparse
import posixpath
import sys
from html.parser import HTMLParser
from pathlib import Path
from urllib.parse import unquote, urlsplit

DEFAULT_BASE = "/Tiny-RF-Simulator/"
DEFAULT_ORIGIN = "https://striderza.github.io"
URL_ATTRS = {"a": "href", "link": "href", "img": "src", "script": "src", "source": "src", "iframe": "src"}
REQUIRED_FILES = ("search/search_index.json", "404.html")


class PageScan(HTMLParser):
    def __init__(self) -> None:
        super().__init__(convert_charrefs=True)
        self.refs: list[str] = []
        self.ids: set[str] = set()

    def handle_starttag(self, tag: str, attrs) -> None:
        values = dict(attrs)
        for name in ("id",) + (("name",) if tag == "a" else ()):
            if values.get(name):
                self.ids.add(values[name])
        attr = URL_ATTRS.get(tag)
        if attr and values.get(attr):
            self.refs.append(values[attr])
        if tag == "link" and values.get("rel") == "canonical" and values.get("href"):
            self.refs.append(values["href"])
        if tag == "meta" and (values.get("http-equiv") or "").lower() == "refresh":
            content = values.get("content") or ""
            if "url=" in content.lower():
                self.refs.append(content.split("url=", 1)[1].strip().strip("'\""))


def scan(path: Path) -> PageScan:
    parser = PageScan()
    parser.feed(path.read_text(encoding="utf-8"))
    parser.close()
    return parser


def resolve(site: Path, page: Path, ref: str, base: str, origin: str) -> tuple[Path | None, str, str | None]:
    """Map one reference to (target file, fragment, error). Target None means an external or skipped ref."""
    parts = urlsplit(ref)
    if parts.scheme in ("mailto", "tel", "data", "javascript"):
        return None, "", None
    if parts.scheme or parts.netloc:
        if parts.scheme not in ("http", "https"):
            return None, "", None
        if f"{parts.scheme}://{parts.netloc}" != origin:
            return None, "", None  # external: not fetched
        path_part = parts.path
        if not path_part.startswith(base):
            return None, "", f"absolute URL outside base path {base}: {ref}"
        return _site_path(site, "", path_part[len(base):], parts.fragment, ref)
    if parts.path.startswith("/"):
        if not parts.path.startswith(base):
            return None, "", f"root-absolute path outside base path {base}: {ref}"
        return _site_path(site, "", parts.path[len(base):], parts.fragment, ref)
    if not parts.path:
        return page, parts.fragment, None  # same page
    page_dir = posixpath.dirname(page.relative_to(site).as_posix())
    return _site_path(site, page_dir, parts.path, parts.fragment, ref)


def _site_path(site: Path, base_dir: str, raw_path: str, fragment: str, ref: str):
    """Resolve a site-relative path. A trailing slash (or "." / "..") names a directory URL."""
    raw = unquote(raw_path)
    is_dir = raw == "" or raw in (".", "..") or raw.endswith(("/", "/.", "/.."))
    rel = posixpath.normpath(posixpath.join(base_dir, raw)) if base_dir else posixpath.normpath(raw or ".")
    if rel == ".." or rel.startswith("../"):
        return None, "", f"reference escapes the site: {ref}"
    if rel == ".":
        rel = ""
    candidate = site / rel / "index.html" if is_dir else site / rel
    if not candidate.is_file():
        return None, "", f"missing target: {ref}"
    return candidate, fragment, None


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("site", type=Path, help="built site directory (mkdocs build output)")
    parser.add_argument("--base", default=DEFAULT_BASE, help="project base path, with leading and trailing slash")
    parser.add_argument("--origin", default=DEFAULT_ORIGIN, help="public origin of the Pages site")
    args = parser.parse_args()
    site = args.site.resolve()
    errors: list[str] = []

    pages = sorted(site.rglob("*.html"))
    if not pages:
        print(f"docs site check: no HTML pages under {site}", file=sys.stderr)
        return 1
    for name in REQUIRED_FILES:
        if not (site / name).is_file():
            errors.append(f"required file missing: {name}")

    scans: dict[Path, PageScan] = {}
    for page in pages:
        scans[page] = scan(page)

    checked = 0
    for page, data in scans.items():
        page_rel = page.relative_to(site).as_posix()
        for ref in data.refs:
            if not ref.strip():
                continue
            target, fragment, error = resolve(site, page, ref.strip(), args.base, args.origin)
            if error:
                errors.append(f"{page_rel}: {error}")
                continue
            if target is None:
                continue
            checked += 1
            if fragment:
                if target not in scans:
                    scans[target] = scan(target)
                if fragment not in scans[target].ids:
                    errors.append(f"{page_rel}: no anchor #{fragment} in {target.relative_to(site).as_posix()}")

    if errors:
        for line in errors:
            print(line, file=sys.stderr)
        print(f"docs site check: {len(errors)} problem(s) in {len(pages)} page(s)", file=sys.stderr)
        return 1
    print(f"docs site check: OK ({len(pages)} pages, {checked} internal references, all under {args.base})")
    return 0


if __name__ == "__main__":
    sys.exit(main())
