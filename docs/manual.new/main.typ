// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#import "theme/cbm.typ": cbm-manual

#show: cbm-manual.with(
  title: "CBM Expansion Memory Board",
  title-lines: ("CBM Expansion", "Memory Board"),
  subtitle: "User's Guide",
  description: "Commodore CBM 8032 64K Expansion Memory Board User's Guide (Part Number 324008)",
  part-number: "Part Number 324008",
  date: "June 1981",
  publisher: "Commodore Business Machines, Inc.",
  address: ("3330 Scott Blvd.", "Santa Clara, Ca. 95051"),
  back-address: ("3330 Scott Boulevard", "Santa Clara, California 95051"),
  cover-photo: "assets/images/cbm-8032-cover.png",
  cover-photo-alt: "Commodore CBM 8032 computer",
  logo: "assets/images/commodore-logo.svg",
  logo-alt: "Commodore",
  disclaimer: (
    title: "Warranty Disclaimer",
    body: [
      The computer program supplied in this manual is provided to you, their
      user, with no warranty of any kind. Although due care has been taken to
      ensure the correct operation of this program, no representation is made
      about its fitness for any particular use or about the accuracy of its
      results. Commodore Business Machines, Inc., its distributors, retailers,
      and agents thus assume no responsibility and accept no consequential,
      incidental, or other liability arising from the use of this program. Some
      states do not allow the exclusion or limitation or implied warranties or
      liability for incidental or consequential damages, so the above
      limitations may not apply to you.
    ],
  ),
)

#include "content/chapter-1.typ"
#include "content/chapter-2.typ"
#include "content/chapter-3.typ"
