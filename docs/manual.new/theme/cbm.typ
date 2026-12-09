// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#import "html.typ": render-html
#import "pdf.typ": render-pdf
#import "tokens.typ": cbm-tokens

// Renders a manual in the 1981 Commodore style as either a paged PDF or an HTML bundle.
// Pass document metadata once; all PDF and HTML chrome is generated from this dictionary.
#let cbm-manual(
  title: "",
  title-lines: none,
  subtitle: "",
  description: none,
  part-number: none,
  date: none,
  publisher: none,
  address: (),
  back-address: none,
  cover-photo: none,
  cover-photo-alt: "",
  logo: none,
  logo-alt: "",
  disclaimer: none,
  body,
) = {
  assert.eq(type(title), str, message: "title must be a string")
  assert.eq(type(subtitle), str, message: "subtitle must be a string")

  let meta = (
    title: title,
    title-lines: if title-lines != none { title-lines } else { (title,) },
    subtitle: subtitle,
    description: if description != none { description } else { title + " " + subtitle },
    part-number: part-number,
    date: date,
    publisher: publisher,
    address: address,
    back-address: if back-address != none { back-address } else { address },
    cover-photo: cover-photo,
    cover-photo-alt: cover-photo-alt,
    logo: logo,
    logo-alt: logo-alt,
    disclaimer: disclaimer,
  )

  context if target() == "paged" {
    render-pdf(meta, body)
  } else if target() == "bundle" {
    render-html(meta, body)
  } else {
    panic("cbm-manual only supports paged PDF and bundle HTML output")
  }
}
