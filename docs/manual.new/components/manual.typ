// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#import "../theme/pdf.typ": (
  cbm-blue,
  cbm-ink,
  cbm-red,
  cbm-style,
  format-ref-page,
  page-prefix,
)

// Inserts a page break in paged PDF output and is a no-op in HTML output.
#let pdf-pagebreak() = context {
  if target() == "paged" {
    pagebreak(weak: true)
  }
}

// Updates the chapter-page prefix and page counter for paged PDF output.
#let set-section-page(prefix, number: 1) = context {
  if target() == "paged" {
    page-prefix.update(prefix)
    counter(page).update(number)
  }
}

// Renders an image using native Typst layout in PDF and a static img tag in HTML.
#let manual-image(filename, alt: "", width: 100%, class: none) = context {
  if target() == "paged" {
    image("/assets/images/" + filename, width: width)
  } else {
    if class != none {
      html.img(src: "assets/images/" + filename, alt: alt, class: class)
    } else {
      html.img(src: "assets/images/" + filename, alt: alt)
    }
  }
}

// Renders the front cover matching the 1981 Commodore manual layout.
#let cover-page(
  title-lines: (),
  subtitle: "",
  photo: "",
  photo-alt: "",
  logo: "",
) = context {
  if target() == "paged" {
    page-prefix.update(none)
    // Auto-size the ruled block to the widest title line plus a small left overhang.
    let title-widths = title-lines.map(l => measure(
      text(size: cbm-style.cover-title-size, stroke: none, tracking: 0em, l),
    ).width)
    let rule-width = calc.max(..title-widths) + 8pt

    v(-0.55in)
    align(right, block(width: rule-width, {
      set par(leading: 0.25em, spacing: 0pt)
      set text(stroke: none, tracking: 0em)
      line(length: 100%, stroke: cbm-style.rule-stroke + cbm-red)
      v(9pt)
      block(
        above: 0pt,
        below: 6pt,
        text(
          size: cbm-style.cover-title-size,
          weight: 400,
          fill: cbm-ink,
          top-edge: "cap-height",
          bottom-edge: "descender",
          title-lines.join(linebreak()),
        ),
      )
      line(length: 100%, stroke: cbm-style.rule-stroke + cbm-red)
      v(15pt)
      block(
        above: 0pt,
        below: 14pt,
        text(
          size: cbm-style.cover-subtitle-size,
          weight: 400,
          fill: cbm-blue,
          top-edge: "cap-height",
          bottom-edge: "baseline",
          subtitle,
        ),
      )
      line(length: 100%, stroke: cbm-style.rule-stroke + cbm-red)
    }))

    v(1fr)
    align(center, image("/assets/images/" + photo, width: 78%))
    v(1fr)
    align(center, image("/assets/images/" + logo, width: 44%))
    v(0.2in)
    pagebreak()
  } else {
    html.section(class: "cover-hero", {
      html.div(class: "cover-title-block", {
        html.div(class: "cover-rule", "")
        html.h1(class: "cover-main-title", title-lines.join(" "))
        html.div(class: "cover-rule", "")
        html.p(class: "cover-subtitle", subtitle)
        html.div(class: "cover-rule", "")
      })
      manual-image(photo, alt: photo-alt, class: "cover-photo")
      manual-image(logo, alt: "Commodore", class: "cover-logo")
    })
  }
}

// Renders the monochrome inner title page with 4-rule header and centered publication info.
#let title-page(
  title-lines: (),
  subtitle: "",
  part-number: "",
  date: "",
  publisher: "",
  address-lines: (),
) = context {
  if target() == "paged" {
    page-prefix.update(none)
    let title-widths = title-lines.map(l => measure(
      text(size: cbm-style.title-page-size, stroke: none, tracking: 0em, l),
    ).width)
    let rule-width = calc.max(..title-widths) + 8pt

    v(-0.4in)
    align(right, block(width: rule-width, {
      set par(leading: 0.25em, spacing: 0pt)
      set text(stroke: none, tracking: 0em)
      line(length: 100%, stroke: cbm-style.rule-stroke + cbm-ink)
      v(9pt)
      block(
        above: 0pt,
        below: 6pt,
        text(
          size: cbm-style.title-page-size,
          weight: 400,
          fill: cbm-ink,
          top-edge: "cap-height",
          bottom-edge: "descender",
          title-lines.join(linebreak()),
        ),
      )
      line(length: 100%, stroke: cbm-style.rule-stroke + cbm-ink)
      v(15pt)
      block(
        above: 0pt,
        below: 14pt,
        text(
          size: cbm-style.title-page-subtitle-size,
          weight: 400,
          fill: cbm-ink,
          top-edge: "cap-height",
          bottom-edge: "baseline",
          subtitle,
        ),
      )
      line(length: 100%, stroke: cbm-style.rule-stroke + cbm-ink)
      v(7.5pt)
      block(
        above: 0pt,
        below: 7.5pt,
        text(
          size: cbm-style.title-meta-size,
          top-edge: "cap-height",
          bottom-edge: "baseline",
          part-number,
        ),
      )
      line(length: 100%, stroke: cbm-style.rule-stroke + cbm-ink)
    }))

    v(1.15fr)
    align(center, text(size: cbm-style.title-meta-size, date))

    v(1.45fr)
    align(center, {
      set par(leading: 0.42em, spacing: 0pt)
      text(size: cbm-style.title-meta-size, weight: 700, stroke: none, publisher)
      linebreak()
      text(size: cbm-style.title-meta-size - 0.5pt, address-lines.join(linebreak()))
    })
    v(0.25in)
    pagebreak()
  } else {
    html.section(class: "publication-info", {
      html.div({
        html.p(strong(title-lines.join(" ") + " - " + subtitle))
        html.p(part-number)
        html.p(date)
      })
      html.div({
        html.p(strong(publisher))
        for line in address-lines {
          html.p(line)
        }
      })
    })
  }
}

// Renders the warranty disclaimer page (page ii in the original manual).
#let warranty-disclaimer(title: "WARRANTY DISCLAIMER", body) = context {
  if target() == "paged" {
    page-prefix.update("roman")
    counter(page).update(2)
    v(1.25in)
    block(
      width: 100%,
      above: 0pt,
      below: cbm-style.disclaimer-below,
      align(center, text(
        size: cbm-style.h2-size,
        weight: 700,
        stroke: none,
        tracking: cbm-style.h2-tracking,
        title,
      )),
    )
    block(width: 100%, above: 0pt, body)
    pagebreak()
  } else {
    html.section(class: "disclaimer", {
      html.h2(class: "disclaimer-heading", title)
      body
    })
  }
}

// Renders one dotted-leader TOC entry in PDF or a linked list item in HTML.
#let toc-entry(label-target, title, level: 0) = context {
  if target() == "paged" {
    let locs = query(label-target)
    let pg = if locs.len() > 0 { format-ref-page(locs.first().location()) } else { "" }
    let pad-left = if level == 0 { 0pt } else if level == 1 { 0.25in } else { 0.5in }
    let top-gap = if level == 0 { 1.25em } else { 0.45em }
    let styled-title = if level == 0 { strong(title) } else { title }
    v(top-gap, weak: true)
    block(width: 100%, spacing: 0pt, text(size: cbm-style.toc-entry-size, {
      h(pad-left)
      link(label-target, styled-title)
      h(0.4em)
      box(width: 1fr, repeat(gap: cbm-style.toc-dot-gap, [.]))
      h(0.4em)
      link(label-target, pg)
    }))
  } else {
    let cls = if level == 0 {
      "toc-item toc-item-chapter"
    } else if level == 1 {
      "toc-item toc-item-sub"
    } else {
      "toc-item toc-item-sub2"
    }
    html.li(class: cls, link(label-target, title))
  }
}

// Renders one dotted-leader entry in the Illustrations or Tables list.
#let list-entry(label-target, number, title) = context {
  if target() == "paged" {
    let locs = query(label-target)
    let pg = if locs.len() > 0 { format-ref-page(locs.first().location()) } else { "" }
    block(width: 100%, spacing: 0.45em, text(size: cbm-style.toc-entry-size, {
      box(width: 0.75in, align(center, link(label-target, number)))
      h(0.3in)
      link(label-target, title)
      h(0.4em)
      box(width: 1fr, repeat(gap: cbm-style.toc-dot-gap, [.]))
      h(0.4em)
      link(label-target, pg)
    }))
  } else {
    html.li(class: "toc-item", link(label-target, number + " " + title))
  }
}

// Renders the Table of Contents, Illustrations, and Tables page (page iii).
#let toc-page(contents: (), illustrations: (), tables: ()) = context {
  if target() == "paged" {
    align(center, text(
      size: cbm-style.toc-title-size,
      weight: 700,
      stroke: none,
      tracking: 0.03em,
      "TABLE OF CONTENTS",
    ))
    v(1.1em)
    align(right, text(size: cbm-style.toc-header-size, weight: 700, stroke: none, "Page No."))
    v(0.6em)
    for item in contents {
      toc-entry(item.target, item.title, level: item.level)
    }

    v(2.0em)
    align(center, text(
      size: cbm-style.toc-section-size,
      weight: 700,
      stroke: none,
      tracking: 0.03em,
      "ILLUSTRATIONS",
    ))
    v(0.7em)
    box(width: 0.75in, align(center, text(size: cbm-style.toc-header-size, weight: 700, stroke: none, "Figure")))
    v(0.4em)
    for item in illustrations {
      list-entry(item.target, item.number, item.title)
    }

    v(2.0em)
    align(center, text(
      size: cbm-style.toc-section-size,
      weight: 700,
      stroke: none,
      tracking: 0.03em,
      "TABLES",
    ))
    v(0.7em)
    box(width: 0.75in, align(center, text(size: cbm-style.toc-header-size, weight: 700, stroke: none, "Table")))
    v(0.4em)
    for item in tables {
      list-entry(item.target, item.number, item.title)
    }
    pagebreak()
  } else {
    html.nav(class: "toc-section", {
      html.h2(class: "toc-heading", "TABLE OF CONTENTS")
      html.ul(class: "toc-list", {
        for item in contents {
          toc-entry(item.target, item.title, level: item.level)
        }
      })
      html.h3(class: "toc-heading", "ILLUSTRATIONS")
      html.ul(class: "toc-list", {
        for item in illustrations {
          list-entry(item.target, "Figure " + item.number + ".", item.title)
        }
      })
      html.h3(class: "toc-heading", "TABLES")
      html.ul(class: "toc-list", {
        for item in tables {
          list-entry(item.target, "Table " + item.number + ".", item.title)
        }
      })
    })
  }
}

// Renders a centered chapter banner ("Chapter I" / "GENERAL DESCRIPTION") with a label.
#let chapter-header(roman, title, id: none) = context {
  let content = if target() == "paged" {
    block(width: 100%, above: 0.05in, below: 28pt, {
      set par(spacing: 0pt)
      block(
        width: 100%,
        above: 0pt,
        below: 24pt,
        align(center, text(
          size: cbm-style.chapter-num-size,
          weight: 700,
          stroke: none,
          tracking: cbm-style.chapter-num-tracking,
          "Chapter " + roman,
        )),
      )
      align(center, text(
        size: cbm-style.chapter-title-size,
        weight: 700,
        stroke: none,
        tracking: cbm-style.chapter-title-tracking,
        upper(title),
      ))
    })
  } else {
    html.header(class: "chapter-header", {
      html.p(class: "chapter-number", "Chapter " + roman)
      html.h1(class: "chapter-title", upper(title))
    })
  }

  if id != none {
    [#content #label(id)]
  } else {
    content
  }
}

// Renders a compact, indented numbered list for enumerating items (contents, tools, devices).
#let item-list(..items) = context {
  let entries = items.pos()
  if target() == "paged" {
    set enum(
      indent: cbm-style.list-item-indent,
      body-indent: 0.55em,
      spacing: cbm-style.list-item-spacing,
    )
    enum(..entries)
  } else {
    html.ol(class: "item-list", {
      for entry in entries {
        html.li(entry)
      }
    })
  }
}

// Renders a flush-left, double-spaced numbered list for procedures and multi-line items.
#let steps(start: 1, ..items) = context {
  let entries = items.pos()
  if target() == "paged" {
    set enum(
      indent: 0pt,
      body-indent: 0.55em,
      spacing: cbm-style.steps-spacing,
    )
    enum(start: start, ..entries)
  } else {
    html.ol(class: "steps-list", start: start, {
      for entry in entries {
        html.li(entry)
      }
    })
  }
}

// Renders a classic Commodore rectangular framed WARNING or NOTE callout.
#let callout(kind: "note", body) = context {
  assert(kind in ("note", "warning"), message: "unknown callout kind")

  if target() == "paged" {
    v(1.1em, weak: true)
    align(center, block(
      width: 86%,
      inset: (x: 14pt, top: 7.5pt, bottom: 9.0pt),
      stroke: cbm-style.box-stroke + cbm-ink,
      breakable: false,
      {
        // Cap-height/baseline edges keep top and bottom padding visually symmetric.
        set text(top-edge: "cap-height", bottom-edge: "baseline")
        block(
          width: 100%,
          above: 0pt,
          below: 4pt,
          align(center, text(
            size: cbm-style.body-size,
            weight: 700,
            stroke: none,
            tracking: 0.04em,
            upper(kind),
          )),
        )
        align(left, body)
      },
    ))
    v(1.1em, weak: true)
  } else {
    html.aside(class: "callout callout-" + kind, {
      html.strong(class: "callout-title", upper(kind))
      body
    })
  }
}

// Renders a numbered manual figure with centered bold caption and optional label.
#let manual-figure(
  number,
  title,
  filename,
  alt: "",
  id: none,
  width: 88%,
  full-page: false,
) = context {
  let caption-text = "Figure " + number + ". " + title

  let fig = if target() == "paged" {
    if full-page {
      v(0.2in)
    } else {
      v(1.1em, weak: true)
    }
    block(width: 100%, breakable: false, {
      align(center, image("/assets/images/" + filename, width: width))
      v(1.1em)
      align(center, text(size: cbm-style.caption-size, weight: 700, stroke: none, caption-text))
    })
    if full-page {
      v(1fr)
    } else {
      v(1.1em, weak: true)
    }
  } else {
    html.figure(class: "manual-figure", {
      manual-image(filename, alt: alt)
      html.figcaption(caption-text)
    })
  }

  if id != none {
    [#fig #label(id)]
  } else {
    fig
  }
}

// Renders the Chapter 1 manual organization overview list with a blank line above.
#let chapter-overview(items) = context {
  if target() == "paged" {
    v(cbm-style.par-spacing, weak: true)
    pad(left: 0.4in, grid(
      columns: (0.9in, 1fr),
      column-gutter: 0.25in,
      row-gutter: 1.0em,
      ..items.map(it => (it.at(0), it.at(1))).flatten(),
    ))
    v(0.6em, weak: true)
  } else {
    html.table(class: "chapter-overview", {
      for it in items {
        html.tr({
          html.td(it.at(0))
          html.td(it.at(1))
        })
      }
    })
  }
}

// Renders a 6502 assembly program table (Table 3-1 and its continuation).
#let asm-listing(title, code, id: none) = context {
  let content = if target() == "paged" {
    block(width: 100%, {
      align(center, text(size: cbm-style.caption-size, weight: 700, stroke: none, title))
      v(0.95em)
      text(font: cbm-style.mono-font, size: 8.5pt, stroke: none, tracking: 0em, {
        set par(leading: 0.44em)
        raw(code, block: true)
      })
    })
  } else {
    html.section(class: "asm-table-block", {
      html.h3(class: "asm-table-title", title)
      html.pre(class: "asm-listing", html.code(code))
    })
  }

  if id != none {
    [#content #label(id)]
  } else {
    content
  }
}

// Renders the back cover with lower-right Commodore logo and Santa Clara address.
#let back-cover(logo: "", publisher: "", address-lines: ()) = context {
  if target() == "paged" {
    pagebreak()
    page-prefix.update(none)
    v(1fr)
    align(right, block(width: 46%, {
      align(left, image("/assets/images/" + logo, width: 80%))
      v(0.45em)
      pad(left: 0.42in, {
        set par(leading: 0.35em)
        text(size: 8.5pt, fill: rgb("#444444"), {
          publisher
          linebreak()
          address-lines.join(linebreak())
        })
      })
    }))
    v(0.35in)
  } else {
    html.section(class: "back-cover", {
      manual-image(logo, alt: "Commodore", class: "cover-logo")
      html.p(class: "back-cover-address", {
        publisher
        html.br()
        address-lines.join(html.br())
      })
    })
  }
}

