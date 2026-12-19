// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

// Minimal reusable design tokens for the 1981 Commodore manual style.
#let cbm-tokens = (
  // Brand and ink palette.
  blue: rgb("#172d74"),
  red: rgb("#be3938"),
  ink: rgb("#111111"),
  muted: rgb("#444444"),

  // Bundled typefaces.
  font: ("TeX Gyre Heros", "DejaVu Sans"),
  mono-font: ("TeX Gyre Cursor", "DejaVu Sans Mono"),

  // Page geometry and body rhythm.
  margin: (top: 0.9in, bottom: 0.9in, left: 1.2in, right: 1.2in),
  body-size: 10.2pt,
  body-leading: 0.54em,
  par-spacing: 1.35em,
  heading-tracking: 0.045em,

  // Four-step display and heading scale.
  display-size: 35pt,
  chapter-size: 18pt,
  h2-size: 14pt,
  h3-size: 13pt,

  // Rules, boxes, and TOC leaders.
  rule-stroke: 0.85pt,
  box-stroke: 0.75pt,
  toc-dot-gap: 2.2pt,
)
