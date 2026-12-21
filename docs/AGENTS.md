# docs — AGENTS.md

## Purpose

User-facing documentation: a folder of plain-Markdown pages. The same pages are browsed on GitHub and built into the hosted user docs site (MkDocs Material, deployed to GitHub Pages). `docs/README.md` is the home page and index. `docs/resources/` holds engineering references, not user pages.

## Ownership

- `docs/*.md`: user pages, one topic per file, listed in the `nav:` of `mkdocs.yml` and linked from `docs/README.md`.
- `docs/README.md`: the home page and index. Every top-level page must be linked from it.
- `docs/resources/`: engineering references and design specs. Linked from the index and listed in the site nav under Engineering references.
- `docs/stylesheets/trs-pixel-lab.css` and `docs/javascripts/trs-pixel-lab.js`: the site theme (TRS Pixel Lab palette, Mermaid dark theme, GIF pause control). Plain CSS and JS, loaded by `extra_css` and `extra_javascript` in `mkdocs.yml`. They are not pages: keep them free of page content, and take colours from the palette in `assets/gifs/README.md`.
- `docs/AGENTS.md`: this contract. It is excluded from the site (`exclude_docs` in `mkdocs.yml`).
- Site build owned outside this folder: `mkdocs.yml` (config, nav, redirects), `requirements-docs.txt` (pinned toolchain), `scripts/mkdocs_hooks.py` (stages GIFs, rewrites repo-level links), `scripts/check-docs-site.py` (built-site check). Their rules are in [scripts/AGENTS.md](../scripts/AGENTS.md). The source gate `scripts/check-docs-links.py` and `.github/workflows/docs.yml` are owned there too.

## Local Contracts

- Audience is the simulator user, not contributors. Build internals, architecture, and contribution rules live in `CONTRIBUTING.md` and `openwiki/`; link to them, never restate them.
- Every page is strictly vanilla Markdown: no YAML frontmatter and no generator syntax (Material admonitions, `attr_list`, `superfences` tabs). Tables, fenced code blocks, ATX headings, and fenced `mermaid` blocks are fine. The generator is configured only in `mkdocs.yml`, never in a page.
- Navigation lives in the `nav:` list in `mkdocs.yml`, not in pages. A new page needs its `nav:` entry and a link from `docs/README.md` in the same change; the source gate fails without the link.
- Links are relative. `.md` paths resolve within `docs/`. A path that leaves `docs/` (for example `../CONTRIBUTING.md`, `../scripts/AGENTS.md`, `../assets/gifs/*.gif`) is rewritten on the site by `scripts/mkdocs_hooks.py`: repo files become GitHub `blob`/`tree` URLs on `master`; GIFs are copied into the site.
- Public URLs are contracts. Preserved: `/`, `install/`, `tutorial/`, `amplifier/`. The old `agent/` page is now `agent-mcp.md` and redirects through `redirect_maps` in `mkdocs.yml`. Moving or renaming a page requires a `redirect_maps` entry.
- Heading anchors use GitHub slugs on both GitHub and the site (`toc` `slugify` in `mkdocs.yml` is `pymdownx.slugs.slugify(case: lower)`). The source gate checks the same slugs.
- No tracked Markdown file, page or otherwise, may name a path on a person's machine. Write a path relative to the repository (for example `../gif-series`) or a `<placeholder>`. The gate rejects any drive-letter path, any POSIX root path at the start of a line or after whitespace, and any UNC path. Its allowlist of machine-wide locations lives in `scripts/check-docs-links.py`; extend it only for a machine-wide location, never a person's folder.
- Mermaid is rendered by Material, not by the site scripts. Theme diagrams only through the `--md-mermaid-*` variables in `docs/stylesheets/trs-pixel-lab.css`. `docs/javascripts/trs-pixel-lab.js` must not call `mermaid.initialize` or `mermaid.run`: Material draws each diagram in a closed shadow root, and overriding `startOnLoad` stops it rendering. Verify diagrams with an element screenshot of `div.mermaid`.
- Pages state behavior verified against the source, tests, or `CHANGELOG.md`. Check labels, menu paths, and behavior against the running app before merging, and cross-check the latest `CHANGELOG.md` section.

## Work Guidance

- Update the matching page in the same change as a user-visible behavior change (menus, panels, parameters, behavior, file formats, release-archive contents).
- Illustrate a user-facing flow with a fenced `mermaid` code block where a diagram beats prose. Keep it simple and readable in GitHub's light and dark themes, and lead into it with a short sentence so the page still works where the diagram does not render.
- Keep absorbed page voice: short imperative sentences, exact control labels in **bold**, real menu paths.
- Preview a change with `mkdocs serve` (commands in [CONTRIBUTING.md](../CONTRIBUTING.md#user-documentation)).

## Verification

- `python scripts/check-docs-links.py docs` must exit 0: relative link targets resolve, `#anchor` fragments match GitHub heading slugs, every top-level page is linked from `docs/README.md`, and no tracked Markdown names an absolute machine path. Offline self-test: `python scripts/test-check-docs-links.py`.
- `mkdocs build --strict` must succeed, then `python scripts/check-docs-site.py site` must exit 0. This checks the built HTML under the project base path `Tiny-RF-Simulator/`: root-absolute links and assets, internal targets, anchors, redirects, and the search index. Offline self-test: `python scripts/test-check-docs-site.py`.

## Child DOX Index

None. `docs/resources/` holds engineering references with no contract of their own.
