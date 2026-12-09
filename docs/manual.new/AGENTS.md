# EconoPET Manual Agent Instructions

The Typst files in this directory are the future source of truth for both the
printable PDF and the responsive HTML manual. The original Word and Markdown
documents are migration inputs, not build inputs and not ongoing sources of
truth.

Keep chapter prose independent of its output target. Put differences between
PDF and HTML in `theme/`.

## Layout

```text
main.typ          Build entry point for PDF and HTML bundle output
content/          Manual chapters and target-neutral prose
components/       Reusable semantic components
theme/            PDF layout, HTML document shell, and responsive CSS
assets/           Images, fonts, downloads, and other static files
scripts/          Build and validation tools
dist/             Generated output (ignored)
```

Do not create a `src/` directory unless there is a concrete need beyond grouping
the source files already separated by these directories.

## Content Rules

- Write prose in `content/`.
- Put reusable presentation logic in `components/`.
- Keep PDF-only and HTML-only behavior in `theme/`.
- Store media in a descriptive subdirectory under `assets/`.
- Use descriptive asset filenames instead of names inherited from Word exports.
- Use links and labels for cross-references. Do not duplicate prose for PDF and
  HTML.
- Keep the manual useful on a phone without relying on fixed page widths in the
  HTML theme.

## Build

Run:

```sh
./docs/manual.new/scripts/build.sh
```

The build produces:

- `dist/manual.pdf`
- `dist/site/index.html`
- `dist/site/assets/manual.css`
- `dist/site/downloads/manual.pdf`

The build must remain independent of `site/mkdocs.yml` and the existing root
`site` target until the migration is ready for cutover.

## Typst

HTML and bundle export are experimental Typst features. Keep the required
feature flags in the build script and isolate HTML-specific code in `theme/`.

Preserve a successful PDF build as the baseline even while HTML-specific
features are under development. Re-run the build script after changing `.typ`,
CSS, or asset references.

## Repository Conventions

- Follow the repository's plain ASCII convention.
- Include the SPDX CC0-1.0 header in source files.
- Document each Typst function or helper with a concise purpose.
- Do not edit generated `dist/` content by hand.
