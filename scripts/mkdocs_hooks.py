"""MkDocs hooks for the user docs site.

The Markdown under docs/ is the single source. Two things in it point outside
docs/ and MkDocs does not see them by itself:

- Demo GIFs under assets/gifs/. on_files adds them to the site so they serve
  from the project base path.
- Repo files such as ../CONTRIBUTING.md or ../scripts/AGENTS.md. on_page_markdown
  rewrites those links to their GitHub blob (or tree) URL on the default branch.

GitHub keeps the relative paths working. Only the built site gets the rewrite.
"""

from __future__ import annotations

import posixpath
import re
from pathlib import Path

from mkdocs.structure.files import File

REPO_URL = "https://github.com/striderZA/Tiny-RF-Simulator"
REPO_BRANCH = "master"
DOCS_DIR = "docs"
STAGED_DIR = "assets/gifs"
STAGED_SUFFIXES = {".gif", ".png", ".svg", ".jpg", ".jpeg"}

# Inline link or image target: ](target) or ](target "title"). Group 1 is the target.
LINK_RE = re.compile(r"\]\(([^)\s]+)((?:\s+\"[^\"]*\")?)\)")
FENCE_RE = re.compile(r"^\s*(```|~~~)")
EXTERNAL_RE = re.compile(r"^[a-zA-Z][a-zA-Z0-9+.-]*:")


def _repo_root(config) -> Path:
    return Path(config["config_file_path"]).parent


def on_files(files, config, **kwargs):
    repo = _repo_root(config)
    for path in sorted((repo / STAGED_DIR).iterdir()):
        if path.suffix.lower() in STAGED_SUFFIXES:
            rel = path.relative_to(repo).as_posix()
            files.append(File(rel, str(repo), config["site_dir"], config["use_directory_urls"]))
    return files


def _github_url(repo: Path, repo_rel: str, fragment: str) -> str:
    kind = "tree" if (repo / repo_rel).is_dir() else "blob"
    return f"{REPO_URL}/{kind}/{REPO_BRANCH}/{repo_rel}{fragment}"


def _site_root_prefix(page_url: str) -> str:
    """Relative path from a page's output URL back to the site root."""
    base = page_url if page_url.endswith("/") else posixpath.dirname(page_url)
    return posixpath.relpath(".", base or ".")


def _rewrite_target(target: str, page, repo: Path) -> str | None:
    """Return the replacement target, or None to leave it as written."""
    if target.startswith(("#", "/")) or EXTERNAL_RE.match(target):
        return None
    path, hash_sign, fragment = target.partition("#")
    page_src_uri = page.file.src_uri
    repo_rel = posixpath.normpath(posixpath.join(posixpath.dirname(f"{DOCS_DIR}/{page_src_uri}"), path))
    if repo_rel == DOCS_DIR or repo_rel.startswith(DOCS_DIR + "/"):
        return None
    if repo_rel.startswith(".."):
        raise ValueError(f"{page_src_uri}: link escapes the repository: {target}")
    if posixpath.dirname(repo_rel) == STAGED_DIR and posixpath.splitext(repo_rel)[1].lower() in STAGED_SUFFIXES:
        # MkDocs cannot resolve a link that climbs out of docs/, so emit the
        # output-relative path directly; the built-site validator checks it.
        return f"{_site_root_prefix(page.url)}/{repo_rel}{hash_sign}{fragment}"
    return _github_url(repo, repo_rel, hash_sign + fragment)


def on_page_markdown(markdown, page, config, files, **kwargs):
    repo = _repo_root(config)
    out = []
    in_fence = False
    for line in markdown.splitlines(keepends=True):
        if FENCE_RE.match(line):
            in_fence = not in_fence
            out.append(line)
            continue
        if in_fence:
            out.append(line)
            continue

        def repl(match: re.Match[str]) -> str:
            target, title = match.group(1), match.group(2)
            new = _rewrite_target(target, page, repo)
            if new is None:
                return match.group(0)
            return f"]({new}{title})"

        out.append(LINK_RE.sub(repl, line))
    return "".join(out)
