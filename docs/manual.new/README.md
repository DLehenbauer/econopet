# EconoPET Manual (Typst)

This directory contains the side-by-side Typst replacement for the current
MkDocs manual. The placeholder project builds a standalone PDF and a responsive
HTML site without changing the existing documentation build.

## Build

Run from the repository root:

```sh
./docs/manual.new/scripts/build.sh
```

Generated files are written to `docs/manual.new/dist/`.

## Preview

Serve the generated HTML manual locally with Caddy (default port `8080`):

```sh
./docs/manual.new/scripts/serve.sh
```

## Development

Edit target-neutral prose in `content/`, reusable helpers in `components/`, and
PDF or HTML presentation in `theme/`. The Typst entry point is `main.typ`.

Typst HTML and bundle export are experimental. The build script enables the
required `html` and `bundle` feature flags explicitly.

The existing MkDocs project in `docs/manual` remains the published manual until
this replacement is ready for cutover.
