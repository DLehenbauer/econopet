// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#import "../components/manual.typ": callout

= EconoPET Manual

Open hardware mainboard for Commodore PET/CBM computers.

#callout(kind: "note")[
  This is a placeholder for the new Typst manual. The current user manual and
  assembly guide remain published from the existing MkDocs project.
]

== About this build

This document is compiled from one set of Typst content into:

- a standalone PDF
- a responsive HTML site

The scaffold separates manual content from reusable components and
output-specific themes. Chapter migration will follow in later work.

== Build verification

#table(
  columns: (auto, 1fr),
  table.header([Output], [Purpose]),
  [PDF], [Printable and downloadable copy],
  [HTML], [Responsive manual for desktop and phone],
)
