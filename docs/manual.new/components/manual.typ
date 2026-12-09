// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#import "../theme/tokens.typ": cbm-tokens

// Renders a classic Commodore rectangular framed WARNING or NOTE callout.
#let callout(kind: "note", body) = context {
  assert(kind in ("note", "warning"), message: "unknown callout kind")

  if target() == "paged" {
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
            upper(kind),
          )),
        )
        align(left, body)
      },
    ))
    v(1.1em, weak: true)
  } else {
    html.aside(class: "callout callout-" + kind, {
      html.div(class: "callout-title", upper(kind))
      html.div(class: "callout-body", body)
    })
  }
}

