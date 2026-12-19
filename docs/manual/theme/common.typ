// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

// Tracks whether the document has entered the appendix section.
#let is-appendix = state("is-appendix", false)

// Normalizes a user-supplied asset path for Typst root-relative PDF image lookups.
#let normalize-pdf-path(src) = {
  if type(src) != str {
    return src
  }
  let clean = src
  while clean.starts-with("../") {
    clean = clean.slice(3)
  }
  if clean.starts-with("/") {
    clean
  } else {
    "/" + clean
  }
}

// Normalizes a user-supplied asset path for HTML src attributes relative to index.html.
#let normalize-html-path(src) = {
  if type(src) != str {
    return src
  }
  let clean = src
  while clean.starts-with("../") {
    clean = clean.slice(3)
  }
  if clean.starts-with("/") {
    clean.slice(1)
  } else {
    clean
  }
}

// Links to a bundled asset locally in HTML and to its published URL in PDF.
#let site-asset-link(path, site-url, body) = context {
  link(
    if target() == "html" {
      normalize-html-path(path)
    } else {
      site-url + "/" + normalize-html-path(path)
    },
    body,
  )
}

// Formats the active chapter or appendix prefix ("1", "2", or "A", "B") at a location.
#let section-prefix-at(loc) = {
  let num = counter(heading).at(loc).first()
  if is-appendix.at(loc) {
    numbering("A", num)
  } else {
    str(num)
  }
}

// Formats the level-1 chapter or appendix label ("Chapter I" or "Appendix A") at a location.
#let section-banner-at(loc) = {
  let num = counter(heading).at(loc).first()
  if is-appendix.at(loc) {
    "Appendix " + numbering("A", num)
  } else {
    "Chapter " + numbering("I", num)
  }
}

// Computes chapter- or appendix-scoped figure and table numbering ("1-1", "A-1").
#let chapter-item-number(n) = {
  let ch = counter(heading).get().first()
  let prefix = if is-appendix.get() { numbering("A", ch) } else { str(ch) }
  prefix + "-" + str(n)
}

// Numbers level-1 chapters with Roman numerals (or letters in appendices); subsections stay unnumbered.
#let chapter-heading-numbering(..nums) = {
  let arr = nums.pos()
  if arr.len() == 1 {
    if is-appendix.get() {
      numbering("A", arr.first())
    } else {
      numbering("I", arr.first())
    }
  }
}
