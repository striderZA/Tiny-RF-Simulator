# docs — AGENTS.md

## Purpose

User-facing documentation base: a flat folder of plain-Markdown pages browsed directly on GitHub and published as a MkDocs Material site on GitHub Pages. `docs/README.md` is the index; `docs/resources/` holds engineering references, shown in the site under Engineering references.

## Ownership

- `docs/*.md`: user pages, one topic per file, linked from `docs/README.md`.
- `docs/README.md`: the index. Every top-level page must be linked from it.
- `docs/resources/`: engineering references and design specs.
- `mkdocs.yml`, `requirements-docs.txt`, `.github/workflows/pages.yml`: the MkDocs Material site configuration, pinned dependencies, and GitHub Pages deploy.
- `scripts/check-docs-links.py`, `scripts/test-check-docs-links.py`, `.github/workflows/docs.yml`, and `scripts/mkdocs_hooks.py`: the link and absolute-path gate and the MkDocs link hook (owned by [scripts/AGENTS.md](../scripts/AGENTS.md)).

## Local Contracts

- Audience is the simulator user, not contributors. Build internals, architecture, and contribution rules live in `CONTRIBUTING.md` and `openwiki/`; link to them, never restate them.
- Every page is strictly vanilla Markdown: no YAML frontmatter, no generator-specific syntax (Material admonitions, `attr_list`, `superfences` tabs). Tables, fenced code blocks, ATX headings, and `mermaid` fences are fine; GitHub and the Material theme both render the diagrams. This keeps GitHub browsing unchanged.
- The site builds from `docs/` with MkDocs Material; `mkdocs.yml` lists every published page in `nav`, and `exclude_docs` keeps `docs/AGENTS.md` out of the site. GitHub heading slugs are reused through `pymdownx.slugs.slugify`, so `#anchor` links resolve on GitHub and in the built site.
- Pages link with relative `.md` paths only, within `docs/` or to repo files by `../` path. No required frontmatter, no nav files. `scripts/mkdocs_hooks.py` rewrites a link that leaves `docs/` for an existing repository file to its GitHub blob URL at build time; a link that leaves the repository or names a missing file is left for strict validation to reject.
- No tracked Markdown file, page or otherwise, may name a path on a person's machine. Write a path relative to the repository (for example `../gif-series`) or a `<placeholder>`. The gate rejects any drive-letter path, any POSIX root path at the start of a line or after whitespace, and any UNC path. Its allowlist of machine-wide locations lives in `scripts/check-docs-links.py`; extend it only for a machine-wide location, never a person's folder.
- Pages state behavior verified against the source, tests, or `CHANGELOG.md`. Check labels, menu paths, and behavior against the running app before merging, and cross-check the latest `CHANGELOG.md` section.
- A new page needs a link from `docs/README.md` and an entry in `mkdocs.yml` `nav` in the same change; both gates fail otherwise.

## Work Guidance

- Update the matching page in the same change as a user-visible behavior change (menus, panels, parameters, behavior, file formats, release-archive contents).
- Illustrate a user-facing flow with a fenced `mermaid` code block where a diagram beats prose. Keep it simple and readable in GitHub's light and dark themes, and lead into it with a short sentence so the page still works where the diagram does not render.
- Keep absorbed page voice: short imperative sentences, exact control labels in **bold**, real menu paths.

## Verification

- `python scripts/check-docs-links.py docs` must exit 0. It resolves relative link targets, checks `#anchor` fragments against GitHub heading slugs, requires every top-level page to be linked from `docs/README.md`, and fails on an absolute machine path in any tracked Markdown file (generated `openwiki/` excluded). `python scripts/test-check-docs-links.py` is its offline self-test.
- `mkdocs build --strict` (after `pip install -r requirements-docs.txt`; `NO_MKDOCS_2_WARNING=true` silences the Material banner) must build clean. Strict mode fails on omitted nav pages, missing or unrecognized links, and missing anchors; `.github/workflows/pages.yml` runs this build with the link gate and self-test before deploying to GitHub Pages.

## Child DOX Index

None. `docs/resources/` holds engineering references with no contract of their own.
