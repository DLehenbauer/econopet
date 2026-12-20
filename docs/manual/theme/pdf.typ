// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#import "common.typ": (
  chapter-heading-numbering,
  chapter-item-number,
  is-appendix,
  normalize-pdf-path,
  section-banner-at,
  section-prefix-at,
)
#import "tokens.typ": cbm-tokens

// Tracks the active page-number prefix: none (unnumbered), "roman", or chapter/appendix prefix.
#let page-prefix = state("page-prefix", none)

// Formats the centered footer page number for the active manual section.
#let format-page-footer() = context {
  let prefix = page-prefix.get()
  let n = counter(page).get().first()
  if prefix == none {
    none
  } else if prefix == "roman" {
    align(center, text(size: 9.5pt, numbering("i", n)))
  } else {
    align(center, text(size: 9.5pt, prefix + "-" + str(n)))
  }
}

// Formats a referenced element's chapter-page label (e.g. "1-1", "A-2") for outlines.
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

// Renders the shared top-right ruled title block for the cover and inner title page.
#let ruled-title-block(
  title-lines,
  subtitle,
  rule-color: cbm-tokens.ink,
  subtitle-color: cbm-tokens.ink,
  part-number: none,
) = layout(avail => {
  let widths = title-lines.map(l => measure(
    text(size: cbm-tokens.display-size, tracking: 0em, l),
  ).width)
  if subtitle != "" {
    widths.push(measure(
      text(size: cbm-tokens.display-size - 4pt, tracking: 0em, subtitle),
    ).width)
  }
  if part-number != none {
    widths.push(measure(text(size: 11pt, tracking: 0em, part-number)).width)
  }
  let rule-width = calc.min(avail.width, calc.max(..widths) + 8pt)

  align(right, block(width: rule-width, {
    set par(leading: 0.25em, spacing: 0pt)
    set text(tracking: 0em)
    line(length: 100%, stroke: cbm-tokens.rule-stroke + rule-color)
    v(9pt)
    block(
      above: 0pt,
      below: 6pt,
      text(
        size: cbm-tokens.display-size,
        weight: 400,
        fill: cbm-tokens.ink,
        top-edge: "cap-height",
        bottom-edge: "descender",
        title-lines.join(linebreak()),
      ),
    )
    line(length: 100%, stroke: cbm-tokens.rule-stroke + rule-color)
    if subtitle != "" {
      v(15pt)
      block(
        above: 0pt,
        below: 14pt,
        text(
          size: cbm-tokens.display-size - 4pt,
          weight: 400,
          fill: subtitle-color,
          top-edge: "cap-height",
          bottom-edge: "baseline",
          subtitle,
        ),
      )
      line(length: 100%, stroke: cbm-tokens.rule-stroke + rule-color)
    }
    if part-number != none {
      v(7.5pt)
      block(
        above: 0pt,
        below: 7.5pt,
        text(
          size: 11pt,
          top-edge: "cap-height",
          bottom-edge: "baseline",
          part-number,
        ),
      )
      line(length: 100%, stroke: cbm-tokens.rule-stroke + rule-color)
    }
  }))
})

// Renders the front cover page from document metadata.
#let pdf-cover(meta) = {
  page-prefix.update(none)
  v(-0.55in)
  ruled-title-block(
    meta.title-lines,
    meta.subtitle,
    rule-color: cbm-tokens.red,
    subtitle-color: cbm-tokens.blue,
    part-number: meta.part-number,
  )
  if meta.cover-photo != none {
    v(1fr)
    align(center, image(normalize-pdf-path(meta.cover-photo), width: 100%))
  }
  if meta.logo != none {
    v(1fr)
    align(center, image(normalize-pdf-path(meta.logo), width: 44%))
    v(0.2in)
  } else {
    if meta.cover-photo != none {
      // Keep the PCB photo near vertical center while anchoring the stripes at the bottom.
      v(1.65fr)
    } else {
      v(1fr)
    }
    pad(
      left: -cbm-tokens.margin.left,
      right: -cbm-tokens.margin.right,
      bottom: -0.35in,
      stack(
        spacing: 3.5pt,
        rect(width: 100%, height: 6.5pt, fill: cbm-tokens.blue, stroke: none),
        rect(width: 100%, height: 6.5pt, fill: cbm-tokens.red, stroke: none),
      ),
    )
  }
  pagebreak()
}

// Renders the monochrome inner title page from document metadata.
#let pdf-title-page(meta) = {
  page-prefix.update(none)
  v(-0.4in)
  ruled-title-block(
    meta.title-lines,
    meta.subtitle,
    rule-color: cbm-tokens.ink,
    subtitle-color: cbm-tokens.ink,
    part-number: meta.part-number,
  )
  if meta.date != none {
    v(1.15fr)
    align(center, text(size: 11pt, meta.date))
  }
  if meta.title-logo != none or meta.publisher != none or meta.address.len() > 0 {
    v(1.45fr)
    align(center, {
      if meta.title-logo != none {
        image(normalize-pdf-path(meta.title-logo), height: 0.48in)
        v(0.65em)
      }
      set par(leading: 0.42em, spacing: 0pt)
      if meta.publisher != none {
        text(size: 11pt, weight: 700, upper(meta.publisher))
        linebreak()
      }
      if meta.address.len() > 0 {
        text(size: 10.5pt, meta.address.join(linebreak()))
      }
    })
  }
  v(0.25in)
  pagebreak()
}

// Renders the optional disclaimer page with Roman numbering (page ii).
#let pdf-disclaimer(meta) = {
  if meta.disclaimer != none {
    page-prefix.update("roman")
    counter(page).update(2)
    v(1fr)
    block(
      width: 100%,
      above: 0pt,
      below: 0pt,
      {
        block(
          width: 100%,
          above: 0pt,
          below: 1.85em,
          align(center, text(
            size: cbm-tokens.h2-size,
            weight: 700,
            tracking: cbm-tokens.heading-tracking,
            upper(meta.disclaimer.title),
          )),
        )
        block(width: 100%, above: 0pt, meta.disclaimer.body)
      },
    )
    v(1fr)
    pagebreak()
  }
}

// Renders a figure-kind list (Illustrations or Tables) when at least one entry exists.
#let figure-outline(title, col-label, kind) = context {
  if query(figure.where(kind: kind)).len() > 0 {
    v(1.9em)
    block(
      width: 100%,
      above: 0pt,
      below: 0.6em,
      align(center, text(
        size: cbm-tokens.h2-size,
        weight: 700,
        tracking: cbm-tokens.heading-tracking,
        title,
      )),
    )
    box(width: 0.75in, align(center, text(size: 10.5pt, weight: 700, col-label)))
    v(0.35em)
    show outline.entry: it => {
      let loc = it.element.location()
      let pg = format-ref-page(loc)
      let prefix = section-prefix-at(loc)
      let num = counter(figure.where(kind: kind)).at(loc).first()
      block(width: 100%, spacing: 0.42em, {
        box(width: 0.75in, align(center, link(loc, prefix + "-" + str(num))))
        h(0.3in)
        link(loc, it.element.caption.body)
        h(0.4em)
        box(width: 1fr, repeat(gap: cbm-tokens.toc-dot-gap, [.]))
        h(0.4em)
        link(loc, pg)
      })
    }
    outline(title: none, target: figure.where(kind: kind))
  }
}

// Renders auto-generated Table of Contents, Illustrations, and Tables (page iii).
#let pdf-outlines(meta) = {
  if meta.disclaimer == none {
    page-prefix.update("roman")
    counter(page).update(2)
  }

  // Table of Contents built from native headings (levels 1-3).
  block(
    width: 100%,
    above: 0pt,
    below: 0.9em,
    align(center, text(
      size: cbm-tokens.chapter-size,
      weight: 700,
      tracking: cbm-tokens.heading-tracking,
      "TABLE OF CONTENTS",
    )),
  )
  align(right, text(size: 10.5pt, weight: 700, "Page No."))
  v(0.5em)

  {
    show outline.entry: it => context {
      let loc = it.element.location()
      let target-loc = if it.level == 1 {
        let key = (
          kind: "section-start",
          appendix: is-appendix.at(loc),
          num: counter(heading).at(loc).first(),
        )
        let starts = query(metadata.where(value: key))
        if starts.len() > 0 { starts.first().location() } else { loc }
      } else {
        loc
      }
      let pg = format-ref-page(target-loc)
      let pad-left = if it.level == 1 { 0pt } else if it.level == 2 { 0.25in } else { 0.5in }
      let top-gap = if it.level == 1 { 1.15em } else { 0.42em }
      let label-text = if it.level == 1 {
        strong(section-banner-at(loc) + ": " + it.element.body)
      } else {
        it.element.body
      }
      v(top-gap, weak: true)
      block(width: 100%, spacing: 0pt, {
        h(pad-left)
        link(target-loc, label-text)
        h(0.4em)
        box(width: 1fr, repeat(gap: cbm-tokens.toc-dot-gap, [.]))
        h(0.4em)
        link(target-loc, pg)
      })
    }
    outline(title: none, depth: 3)
  }

  figure-outline("ILLUSTRATIONS", "Figure", image)
  figure-outline("TABLES", "Table", table)
}

// Renders the back cover with lower-right logo and publisher address.
#let pdf-back-cover(meta) = {
  if meta.logo != none or meta.publisher != none {
    pagebreak()
    page-prefix.update(none)
    v(1fr)
    align(right, block(width: 46%, {
      if meta.logo != none {
        align(left, image(normalize-pdf-path(meta.logo), width: 80%))
        v(0.45em)
      }
      pad(left: 0.42in, {
        set par(leading: 0.35em)
        text(size: 8.5pt, fill: cbm-tokens.muted, {
          if meta.publisher != none {
            meta.publisher
            linebreak()
          }
          meta.back-address.join(linebreak())
        })
      })
    }))
    v(0.35in)
  }
}

// Applies the 1981 Commodore manual layout for paged PDF output.
#let render-pdf(meta, body) = {
  set document(
    title: meta.full-title,
    author: if meta.publisher != none { meta.publisher } else { "" },
  )
  set page(
    paper: "us-letter",
    margin: cbm-tokens.margin,
    footer: format-page-footer(),
    footer-descent: 0.35in,
  )
  set text(
    font: cbm-tokens.font,
    size: cbm-tokens.body-size,
    fill: cbm-tokens.ink,
    tracking: 0.012em,
    lang: "en",
  )
  set par(
    leading: cbm-tokens.body-leading,
    spacing: cbm-tokens.par-spacing,
    justify: false,
  )

  // Tight vs loose list styles apply uniformly to numbered (+) and bulleted (-) lists.
  show enum.where(tight: true): set enum(
    indent: 0.25in,
    body-indent: 0.55em,
    spacing: 0.48em,
  )
  show enum.where(tight: false): set enum(
    indent: 0pt,
    body-indent: 0.55em,
    spacing: 1.25em,
  )
  show list.where(tight: true): set list(
    indent: 0.25in,
    body-indent: 0.55em,
    spacing: 0.48em,
  )
  show list.where(tight: false): set list(
    indent: 0pt,
    body-indent: 0.55em,
    spacing: 1.25em,
  )

  // Native term lists (/ Term: description) adapt column width to term length.
  show terms: it => {
    v(cbm-tokens.par-spacing, weak: true)
    pad(left: 0.4in, grid(
      columns: (auto, 1fr),
      column-gutter: 0.25in,
      row-gutter: 0.95em,
      ..it.children.map(item => (item.term, item.description)).flatten(),
    ))
    v(0.6em, weak: true)
  }

  // Both inline and block code use the bundled Roboto Mono typeface.
  show raw: set text(font: cbm-tokens.mono-font, tracking: 0em)
  // Counter Typst's 0.8em raw scaling and retain a compact inline width.
  show raw.where(block: false): set text(
    size: 1em / 0.8,
    tracking: -0.045em,
  )
  show raw.where(block: true): it => align(left, block(
    width: 100%,
    text(size: 8.5pt, {
      set par(leading: 0.44em)
      it
    }),
  ))

  // Clean horizontal-rule styling for native data tables; style headers only when table.header() is used.
  set table(
    inset: (x: 6pt, y: 4.5pt),
    align: left,
    stroke: (x, y) => (
      top: if y == 0 { 0.4pt + luma(180) } else { none },
      bottom: 0.4pt + luma(180),
    ),
  )
  show table.header: set text(weight: 700)
  show table: it => {
    if it.children.any(c => c.func() == table.header) {
      set table(stroke: (x, y) => (
        top: if y == 0 { cbm-tokens.rule-stroke + cbm-tokens.ink } else { none },
        bottom: if y == 0 { cbm-tokens.rule-stroke + cbm-tokens.ink } else { 0.4pt + luma(180) },
      ))
      it
    } else {
      it
    }
  }

  // Render semantic callout figures as classic Commodore rectangular framed boxes.
  show figure.where(kind: "callout"): it => {
    v(1.1em, weak: true)
    align(center, block(
      width: 86%,
      inset: (x: 14pt, top: 7.5pt, bottom: 9pt),
      stroke: cbm-tokens.box-stroke + cbm-tokens.ink,
      breakable: false,
      {
        // Cap-height/baseline edges keep top and bottom padding visually symmetric.
        set text(top-edge: "cap-height", bottom-edge: "baseline")
        block(
          width: 100%,
          above: 0pt,
          below: 4pt,
          align(center, text(
            size: cbm-tokens.body-size,
            weight: 700,
            tracking: cbm-tokens.heading-tracking,
            upper(it.supplement),
          )),
        )
        align(left, it.body)
      },
    ))
    v(1.1em, weak: true)
  }

  // Number chapters with Roman numerals (or letters in appendices); subsections stay unnumbered.
  set heading(numbering: chapter-heading-numbering, supplement: [Chapter])

  // Level 1 headings start a new chapter/appendix page, reset counters, and draw the banner.
  show heading.where(level: 1): it => {
    pagebreak(weak: true)
    counter(figure.where(kind: image)).update(0)
    counter(figure.where(kind: table)).update(0)
    context {
      let loc = here()
      let prefix = section-prefix-at(loc)
      page-prefix.update(prefix)
    }
    counter(page).update(1)
    context metadata((
      kind: "section-start",
      appendix: is-appendix.get(),
      num: counter(heading).get().first(),
    ))
    block(width: 100%, above: 0.05in, below: 28pt, {
      set par(spacing: 0pt)
      block(
        width: 100%,
        above: 0pt,
        below: 22pt,
        align(center, text(
          size: cbm-tokens.chapter-size,
          weight: 700,
          tracking: cbm-tokens.heading-tracking,
          context section-banner-at(here()),
        )),
      )
      align(center, text(
        size: cbm-tokens.chapter-size,
        weight: 700,
        tracking: cbm-tokens.heading-tracking,
        upper(it.body),
      ))
    })
  }

  // Level 2 headings are bold uppercase major sections with a blank line below.
  show heading.where(level: 2): it => {
    v(2.0em, weak: true)
    block(
      sticky: true,
      below: 1.35em,
      text(
        size: cbm-tokens.h2-size,
        weight: 700,
        tracking: cbm-tokens.heading-tracking,
        upper(it.body),
      ),
    )
  }

  // Level 3 headings are bold title-case subsections with a blank line below.
  show heading.where(level: 3): it => {
    v(1.75em, weak: true)
    block(
      sticky: true,
      below: 1.35em,
      text(
        size: cbm-tokens.h3-size,
        weight: 700,
        tracking: cbm-tokens.heading-tracking,
        it.body,
      ),
    )
  }

  // Level 4 headings are compact bold minor headings.
  show heading.where(level: 4): it => {
    v(1.3em, weak: true)
    block(
      sticky: true,
      below: 0.7em,
      text(size: cbm-tokens.body-size + 0.8pt, weight: 700, it.body),
    )
  }

  // Chapter-scoped figure and table numbering ("Figure 1-1.", "Table 3-1.").
  set figure(numbering: chapter-item-number)
  set figure.caption(separator: ". ")
  show figure.caption: set text(size: 11.5pt, weight: 700)
  show figure.where(kind: image): set figure(gap: 1.1em)
  show figure.where(kind: table): set figure.caption(position: top)
  show figure.where(kind: table): set block(breakable: true)

  pdf-cover(meta)
  pdf-title-page(meta)
  pdf-disclaimer(meta)
  pdf-outlines(meta)
  body
  pdf-back-cover(meta)
}

