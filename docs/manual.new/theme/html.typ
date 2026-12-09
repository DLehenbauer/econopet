// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

// Emits one self-contained responsive HTML page into the bundle output.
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
        html.a(href: "index.html", class: "manual-title", title)
        html.a(
          href: "downloads/manual.pdf",
          class: "download-link",
          "Download PDF",
        )
      })
      html.main(class: "manual-content", body)
      html.footer(class: "manual-footer", {
        "CBM Expansion Memory Board User's Guide (Part Number 324008, June 1981)"
      })
    })
  }))
}
