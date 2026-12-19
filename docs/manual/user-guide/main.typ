// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#import "../components/disclaimer.typ": econopet-disclaimer
#import "../theme/cbm.typ": cbm-manual

#show: cbm-manual.with(
  title: "EconoPET\n40/8096",
  subtitle: "User's Guide",
  description: "EconoPET 40/8096 Open Hardware Commodore PET/CBM Mainboard User's Guide",
  part-number: "Hardware Rev. B",
  date: datetime.today().display("[month repr:long] [year]"),
  publisher: "Open Source Hardware Project",
  address: (
    "CC0 1.0 Universal (Public Domain)",
    "https://github.com/DLehenbauer/econopet",
  ),
  back-address: (
    "CC0 1.0 Universal (Public Domain)",
    "https://dlehenbauer.github.io/econopet",
  ),
  cover-photo: "/assets/images/econopet-board.jpg",
  cover-photo-alt: "EconoPET 40/8096 open hardware Commodore PET/CBM mainboard",
  title-logo: "/assets/images/oshw-logo.svg",
  title-logo-alt: "Open Source Hardware logo",
  pdf-filename: "econopet-user-guide.pdf",
  disclaimer: econopet-disclaimer(),
)

#include "content/chapter-1.typ"
#include "content/chapter-2.typ"
