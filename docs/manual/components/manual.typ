// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

// Emits a target-neutral semantic callout rendered by the active PDF or HTML theme.
#let callout(kind: "note", body) = {
  assert(kind in ("note", "warning"), message: "unknown callout kind")
  figure(kind: "callout", supplement: kind, numbering: none, outlined: false, body)
}

// Shorthand for a framed NOTE callout.
#let note(body) = callout(kind: "note", body)

// Shorthand for a framed WARNING callout.
#let warning(body) = callout(kind: "warning", body)

