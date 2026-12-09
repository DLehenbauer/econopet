// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#import "components/manual.typ": html-page, pdf-manual

// Renders the shared placeholder as either a paged PDF or an HTML bundle.
#let manual-content = include "content/placeholder.typ"

#context if target() == "paged" {
  show: pdf-manual
  manual-content
} else if target() == "bundle" {
  html-page(
    title: "EconoPET Manual",
    description: "EconoPET user manual and assembly guide",
    manual-content,
  )
  asset(
    "assets/manual.css",
    read("theme/manual.css", encoding: none),
  )
} else {
  panic("main.typ only supports PDF and bundle output")
}
