// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#import "common.typ": is-appendix
#import "html.typ": render-html
#import "pdf.typ": render-pdf
#import "tokens.typ": cbm-tokens

// Switches subsequent level-1 headings to lettered Appendices (Appendix A, A-1, Figure A-1).
#let appendix(body) = {
  is-appendix.update(true)
  counter(heading).update(0)
  set heading(supplement: [Appendix])
  body
}

// Renders a manual in the 1981 Commodore style as either a paged PDF or an HTML bundle.
// Pass document metadata once; use "\n" in title to control cover line breaks.
#let cbm-manual(
  title: "",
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
  title-logo: none,
  title-logo-alt: "",
  pdf-filename: "manual.pdf",
  disclaimer: none,
  body,
) = {
  assert.eq(type(title), str, message: "title must be a string")
  assert.eq(type(subtitle), str, message: "subtitle must be a string")

  let title-lines = title.split("\n")
  let flat-title = title-lines.join(" ")
  let full-title = if subtitle != "" { flat-title + " " + subtitle } else { flat-title }

  let meta = (
    title: flat-title,
    title-lines: title-lines,
    subtitle: subtitle,
    full-title: full-title,
    description: if description != none { description } else { full-title },
    part-number: part-number,
    date: date,
    publisher: publisher,
    address: address,
    back-address: if back-address != none { back-address } else { address },
    cover-photo: cover-photo,
    cover-photo-alt: cover-photo-alt,
    logo: logo,
    logo-alt: logo-alt,
    title-logo: title-logo,
    title-logo-alt: title-logo-alt,
    pdf-filename: pdf-filename,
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
