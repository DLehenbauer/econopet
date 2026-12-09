// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

// Applies the shared paged layout for the downloadable manual.
#let pdf-manual(body) = {
  set document(
    title: "EconoPET Manual",
    author: "Daniel Lehenbauer and contributors",
  )
  set page(
    paper: "us-letter",
    margin: (x: 0.8in, y: 0.75in),
  )
  set text(
    size: 10.5pt,
    fill: rgb("#20262e"),
  )
  set heading(numbering: "1.")
  show heading.where(level: 1): set text(
    size: 25pt,
    weight: 700,
    fill: rgb("#1f4f6b"),
  )
  show heading.where(level: 2): set text(
    size: 16pt,
    fill: rgb("#1f4f6b"),
  )
  show link: set text(fill: rgb("#146c94"))

  body
}

// Emits one self-contained page into the HTML bundle.
#let html-page(title: none, description: none, body) = {
  assert.eq(type(title), str, message: "title must be a string")
  assert.eq(type(description), str, message: "description must be a string")

  document("index.html", title: title, html.html({
    html.head({
      html.meta(charset: "utf-8")
      html.meta(
        name: "viewport",
        content: "width=device-width, initial-scale=1",
      )
      html.meta(name: "description", content: description)
      html.meta(name: "color-scheme", content: "light dark")
      html.link(href: "assets/manual.css", rel: "stylesheet")
      html.title(title)
    })
    html.body({
      html.header(class: "manual-header", {
        html.a(href: "index.html", class: "manual-title", "EconoPET")
        html.a(
          href: "downloads/manual.pdf",
          class: "download-link",
          "Download PDF",
        )
      })
      html.main(class: "manual-content", body)
      html.footer(class: "manual-footer", {
        "EconoPET user manual and assembly guide"
      })
    })
  }))
}

// Renders a semantic note with target-appropriate HTML markup.
#let callout(kind: "note", body) = context {
  assert(kind in ("note", "warning", "tip"), message: "unknown callout kind")

  if target() == "paged" {
    let accent = if kind == "warning" {
      rgb("#9a3412")
    } else if kind == "tip" {
      rgb("#2f6b3d")
    } else {
      rgb("#1f6a8a")
    }

    block(
      width: 100%,
      inset: 12pt,
      fill: accent.lighten(88%),
      stroke: (left: 3pt + accent),
      radius: 2pt,
      {
        strong(upper(kind))
        linebreak()
        body
      },
    )
  } else {
    html.aside(class: "callout callout-" + kind, {
      html.strong(upper(kind))
      body
    })
  }
}
