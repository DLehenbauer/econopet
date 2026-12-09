// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#import "../components/manual.typ": (
  cover-page,
  title-page,
  toc-page,
  warranty-disclaimer,
)

#cover-page(
  title-lines: ("CBM Expansion", "Memory Board"),
  subtitle: "User's Guide",
  photo: "cbm-8032-cover.png",
  photo-alt: "Commodore CBM 8032 computer",
  logo: "commodore-logo.svg",
)

#title-page(
  title-lines: ("CBM Expansion", "Memory Board"),
  subtitle: "User's Guide",
  part-number: "Part Number 324008",
  date: "June 1981",
  publisher: "COMMODORE BUSINESS MACHINES, INC.",
  address-lines: ("3330 Scott Blvd.", "Santa Clara, Ca. 95051"),
)

#warranty-disclaimer[
  The computer program supplied in this manual is provided to you, their user,
  with no warranty of any kind. Although due care has been taken to ensure the
  correct operation of this program, no representation is made about its fitness
  for any particular use or about the accuracy of its results. Commodore
  Business Machines, Inc., its distributors, retailers, and agents thus assume
  no responsibility and accept no consequential, incidental, or other liability
  arising from the use of this program. Some states do not allow the exclusion
  or limitation or implied warranties or liability for incidental or
  consequential damages, so the above limitations may not apply to you.
]

#toc-page(
  contents: (
    (target: <ch-1>, title: "Chapter I: General Description", level: 0),
    (target: <ch-1-intro>, title: "Introduction", level: 1),
    (target: <ch-1-package>, title: "Package Contents", level: 1),
    (target: <ch-1-unpacking>, title: "Unpacking/Packing Instructions", level: 1),
    (target: <ch-1-docs>, title: "Related Documents", level: 1),
    (target: <ch-2>, title: "Chapter II: Installation", level: 0),
    (target: <ch-2-intro>, title: "Introduction", level: 1),
    (target: <ch-2-tools>, title: "Tools Required", level: 1),
    (target: <ch-2-procedure>, title: "Installation Procedure", level: 1),
    (target: <ch-3>, title: "Chapter III: Operation", level: 0),
    (target: <ch-3-intro>, title: "Introduction", level: 1),
    (target: <ch-3-mapping>, title: "Memory Mapping", level: 2),
    (target: <ch-3-programming>, title: "Programming the Expansion Memory Board", level: 1),
    (target: <ch-3-control-reg>, title: "Control Register", level: 2),
    (target: <ch-3-io>, title: "I/O Handling", level: 2),
    (target: <ch-3-interrupts>, title: "Interrupt Processing", level: 2),
    (target: <ch-3-handler>, title: "Interrupt Handler Program", level: 2),
  ),
  illustrations: (
    (target: <fig-1-1>, number: "1-1", title: "64-k Expansion Memory Board"),
    (target: <fig-2-1>, number: "2-1", title: "Expansion Memory Board Installation"),
    (target: <fig-3-1>, number: "3-1", title: "Expansion Memory Mapping"),
    (target: <fig-3-2>, number: "3-2", title: "Expansion Memory Control Register"),
  ),
  tables: (
    (target: <tbl-3-1>, number: "3-1", title: "Interrupt Handler Program"),
  ),
)
