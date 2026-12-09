// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

// State tracking the active chapter-page prefix (e.g. "1", "2", "3", "roman", or none).
#let page-prefix = state("page-prefix", none)

// Commodore brand palette sampled from the original 1981 manual cover.
#let cbm-blue = rgb("#172d74")
#let cbm-red = rgb("#be3938")
#let cbm-ink = rgb("#111111")

// Reusable typography and spacing tokens for the 1981 Commodore manual style.
#let cbm-style = (
  font: ("TeX Gyre Heros", "DejaVu Sans"),
  mono-font: "DejaVu Sans Mono",
  page-margin: (top: 0.9in, bottom: 0.9in, left: 1.2in, right: 1.2in),
  body-size: 10.2pt,
  body-stroke: 0.16pt,
  body-tracking: 0.015em,
  body-word-spacing: 106%,
  body-leading: 0.54em,
  par-spacing: 1.35em,
  footer-size: 9.5pt,
  cover-title-size: 36pt,
  cover-subtitle-size: 34pt,
  title-page-size: 35pt,
  title-page-subtitle-size: 30pt,
  title-meta-size: 11pt,
  chapter-num-size: 18pt,
  chapter-num-tracking: 0.05em,
  chapter-title-size: 18.5pt,
  chapter-title-tracking: 0.045em,
  h2-size: 14.5pt,
  h2-tracking: 0.055em,
  h3-size: 13.5pt,
  h3-tracking: 0.04em,
  toc-title-size: 18pt,
  toc-section-size: 15pt,
  toc-header-size: 11pt,
  toc-entry-size: 10.2pt,
  toc-dot-gap: 2.2pt,
  caption-size: 12pt,
  heading-below: 1.35em,
  disclaimer-below: 1.85em,
  list-item-indent: 0.25in,
  list-item-spacing: 0.48em,
  steps-spacing: 1.25em,
  rule-stroke: 0.85pt,
  box-stroke: 0.75pt,
)

// Formats the centered footer page number for the active manual section.
#let format-page-footer() = context {
  let prefix = page-prefix.get()
  let n = counter(page).get().first()
  if prefix == none {
    none
  } else if prefix == "roman" {
    align(center, text(size: cbm-style.footer-size, numbering("i", n)))
  } else {
    align(center, text(size: cbm-style.footer-size, prefix + "-" + str(n)))
  }
}

// Formats a target location's chapter-page label for TOC and list entries.
#let format-ref-page(loc) = {
  let prefix = page-prefix.at(loc)
  let n = counter(page).at(loc).first()
  if prefix == none {
    ""
  } else if prefix == "roman" {
    numbering("i", n)
  } else {
    prefix + "-" + str(n)
  }
}

// Applies the classic 1981 Commodore manual layout for paged PDF output.
#let pdf-manual(body) = {
  set document(
    title: "CBM Expansion Memory Board User's Guide",
    author: "Commodore Business Machines, Inc.",
  )
  set page(
    paper: "us-letter",
    margin: cbm-style.page-margin,
    footer: format-page-footer(),
    footer-descent: 0.35in,
  )
  set text(
    font: cbm-style.font,
    size: cbm-style.body-size,
    fill: cbm-ink,
    stroke: cbm-style.body-stroke + cbm-ink,
    tracking: cbm-style.body-tracking,
    spacing: cbm-style.body-word-spacing,
    lang: "en",
  )
  // Bold text already matches original ink weight without synthetic stroke gain.
  show strong: set text(stroke: none)
  set par(
    leading: cbm-style.body-leading,
    spacing: cbm-style.par-spacing,
    justify: false,
  )
  set enum(
    indent: cbm-style.list-item-indent,
    body-indent: 0.55em,
    spacing: cbm-style.list-item-spacing,
  )

  // Level 2 headings are bold uppercase major section titles with a blank line below.
  show heading.where(level: 2): it => {
    v(2.0em, weak: true)
    block(
      sticky: true,
      below: cbm-style.heading-below,
      text(
        size: cbm-style.h2-size,
        weight: 700,
        stroke: none,
        tracking: cbm-style.h2-tracking,
        upper(it.body),
      ),
    )
  }

  // Level 3 headings are bold title-case subsection titles with a blank line below.
  show heading.where(level: 3): it => {
    v(1.75em, weak: true)
    block(
      sticky: true,
      below: cbm-style.heading-below,
      text(
        size: cbm-style.h3-size,
        weight: 700,
        stroke: none,
        tracking: cbm-style.h3-tracking,
        it.body,
      ),
    )
  }

  show link: it => it

  body
}
