"""MkDocs build hook for the user documentation.

Pages stay plain Markdown with repository-relative links so they browse as-is
on GitHub. A link that points out of ``docs/`` (for example to CONTRIBUTING.md,
CHANGELOG.md, or assets/gifs/) cannot be resolved inside the MkDocs site, so
this hook rewrites it to the matching file on GitHub. Links that leave the
repository or name a missing file are left alone, so the strict build fails.
"""

from __future__ import annotations

import posixpath
import re
from pathlib import Path
from urllib.parse import quote

LINK_RE = re.compile(r"(!?\[[^\]\n]*\]\(\s*)([^)\s]+)(?=[\s)])")
SCHEME_RE = re.compile(r"^[a-zA-Z][a-zA-Z0-9+.-]*:")
REPO_BRANCH = "master"


def _repo_url(markdown: str, page, config, files) -> str:
    source_dir = posixpath.dirname(page.file.src_uri)
    repo_root = Path(config["config_file_path"]).resolve().parent
    base = (config.get("repo_url") or "").rstrip("/")
    if not base:
        return markdown

    def rewrite(match: re.Match[str]) -> str:
        prefix, target = match.group(1), match.group(2)
        if SCHEME_RE.match(target) or target.startswith(("#", "/")):
            return match.group(0)
        path, sep, fragment = target.partition("#")
        if not path.startswith("../"):
            return match.group(0)
        repo_path = posixpath.normpath(posixpath.join("docs", source_dir, path))
        if repo_path.startswith("docs/"):
            return match.group(0)  # still inside docs/
        if repo_path.startswith("../") or repo_path == "..":
            return match.group(0)  # outside the repository; let validation fail
        if not (repo_root / repo_path).is_file():
            return match.group(0)  # missing target; let validation fail
        url = f"{base}/blob/{REPO_BRANCH}/{quote(repo_path, safe='/')}"
        if sep:
            url += f"#{fragment}"
        return f"{prefix}{url}"

    return LINK_RE.sub(rewrite, markdown)


def on_page_markdown(markdown, page, config, files):
    return _repo_url(markdown, page, config, files)
