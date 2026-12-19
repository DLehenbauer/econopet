# EconoPET Manual (Typst)

This directory contains the reusable 1981 Commodore-style Typst manual theme
and the assembly and user guides. The guides have separate entry points and
chapter content while compiling to printable PDFs and responsive HTML sites
with the same shared theme.

## Build

Run from the repository root:

```sh
./docs/manual/scripts/build.sh
```

The build produces:

- `dist/econopet-user-guide.pdf`
- `dist/econopet-assembly-guide.pdf`
- `dist/site/index.html`
- `dist/site/user-guide/index.html`
- `dist/site/assembly-guide/index.html`

Generated files are written to `docs/manual/dist/`. Entry-point metadata
under `user-guide/` and `assembly-guide/` selects each manual's chapter
content.

## Preview

Serve the generated HTML manual locally with Caddy (default port `8080`):

```sh
./docs/manual/scripts/serve.sh
```

Open `http://localhost:8080/` for links to both manuals.

## Authoring a Manual

Create an entry file that imports `cbm-manual` from `theme/cbm.typ` and passes
metadata once (use `\n` in `title` to control cover line breaks):

```typst
#import "../theme/cbm.typ": appendix, cbm-manual

#show: cbm-manual.with(
  title: "EconoPET\nMainboard",
  subtitle: "User's Guide",
  part-number: "Rev 2.0",
  date: "2026",
  publisher: "EconoPET Project",
)

#include "content/chapter-1.typ"

#show: appendix
#include "content/appendix-a.typ"
```

### Chapter Prose Conventions

- **Headings:** Use `=` for chapters (`Chapter I`, resets page numbering to
  `1-1` and figure/table counters automatically), `==` for uppercase major
  sections, `===` for title-case subsections, and `====` for minor headings.
  Reference chapters with `@ch-label` (renders as `Chapter II` or `Appendix A`).
- **Two list styles (tight vs. loose):** Write `+` or `-` items with **no blank
  lines** between them for compact, indented lists (package contents, tools,
  device lists). Add a **blank line** between items for flush-left,
  double-spaced lists (procedures, references). Indent `#note[...]` or
  continuation paragraphs under a `+` item to keep numbering automatic.
- **Callouts:** Import `note` and `warning` (or `callout`) from
  `components/manual.typ`.
- **Figures & tables:** Use native `#figure(image("/assets/images/..."), caption: [...]) <fig-id>`
  and `#figure(kind: table, caption: [...], table(columns: ..., table.header(...), ...)) <tbl-id>`.
  Use `table.header(...)` for header rows so PDF and HTML style headers
  consistently and PDF repeats headers across page breaks. Refer to them with
  `@fig-id` and `@tbl-id`. Images in subdirectories under `assets/images/` are
  copied automatically for HTML.
- **Term lists & code:** Use `/ Term: Description` for two-column summaries and
  backticks or fenced code blocks for `TeX Gyre Cursor` monospace text.

## Development

Edit target-neutral prose in each manual's `content/`, reusable helpers in
`components/`, and PDF or HTML presentation in `theme/`. Typst HTML and bundle
export are experimental, so the build script enables `--features html,bundle`
explicitly.

The site publishes the Rev. B assembly guide. The existing user manual and its
links remain unchanged.

## Disclaimer

Both manuals and the repository's `DISCLAIMER.txt` use
[`components/disclaimer.typ`](components/disclaimer.typ). The manual build
checks that the plain-text file is current. After editing the shared disclaimer,
regenerate it from the repository root:

```sh
uv run --no-project python docs/manual/scripts/disclaimer.py --write
```
