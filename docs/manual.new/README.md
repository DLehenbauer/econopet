# EconoPET Manual (Typst)

This directory contains the reusable 1981 Commodore-style Typst manual theme
and side-by-side replacement for the current MkDocs manual. One set of
target-neutral Typst prose compiles to both a printable PDF and a responsive
HTML site.

## Build

Run from the repository root:

```sh
./docs/manual.new/scripts/build.sh
```

To build a different entry-point file using the same theme, pass its path:

```sh
./docs/manual.new/scripts/build.sh docs/manual.new/my-manual.typ
```

Generated files are written to `docs/manual.new/dist/`.

## Preview

Serve the generated HTML manual locally with Caddy (default port `8080`):

```sh
./docs/manual.new/scripts/serve.sh
```

## Authoring a Manual

Create an entry file that imports `cbm-manual` from `theme/cbm.typ` and passes
metadata once (use `\n` in `title` to control cover line breaks):

```typst
#import "theme/cbm.typ": appendix, cbm-manual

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

Edit target-neutral prose in `content/`, reusable helpers in `components/`, and
PDF or HTML presentation in `theme/`. Typst HTML and bundle export are
experimental, so the build script enables `--features html,bundle` explicitly.

The existing MkDocs project in `docs/manual` remains the published manual until
this replacement is ready for cutover.
