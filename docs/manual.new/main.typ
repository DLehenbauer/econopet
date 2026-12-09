// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#import "theme/html.typ": html-page
#import "theme/pdf.typ": pdf-manual

// Shared target-neutral manual content rendered to both PDF and HTML.
#let manual-content = {
  include "content/front-matter.typ"
  include "content/chapter-1.typ"
  include "content/chapter-2.typ"
  include "content/chapter-3.typ"
  include "content/back-matter.typ"
}

// Static image assets copied into the HTML bundle alongside manual.css.
#let bundle-images = (
  "cbm-8032-cover.png",
  "commodore-logo.svg",
  "expansion-memory-board.png",
  "expansion-board-installation.png",
  "expansion-memory-mapping.svg",
  "expansion-memory-control-register.svg",
)

// Static font assets copied into the HTML bundle for matching typography.
#let bundle-fonts = (
  "texgyreheros-regular.otf",
  "texgyreheros-bold.otf",
  "texgyreheros-italic.otf",
  "texgyreheros-bolditalic.otf",
)

#context if target() == "paged" {
  show: pdf-manual
  manual-content
} else if target() == "bundle" {
  html-page(
    title: "CBM Expansion Memory Board User's Guide",
    description: "Commodore CBM 8032 64K Expansion Memory Board User's Guide (Part Number 324008)",
    manual-content,
  )
  asset(
    "assets/manual.css",
    read("theme/manual.css", encoding: none),
  )
  for name in bundle-images {
    asset(
      "assets/images/" + name,
      read("assets/images/" + name, encoding: none),
    )
  }
  for name in bundle-fonts {
    asset(
      "assets/fonts/" + name,
      read("assets/fonts/" + name, encoding: none),
    )
  }
} else {
  panic("main.typ only supports PDF and bundle output")
}
