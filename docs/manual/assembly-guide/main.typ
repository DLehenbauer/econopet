// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#import "../components/disclaimer.typ": econopet-disclaimer
#import "../theme/cbm.typ": cbm-manual
#import "content/chapter-1.typ": chapter-one

#let downloads-url = "https://dlehenbauer.github.io/econopet/downloads"
#let jlcpcb-gerber-filename = "econopet-rev-b-jlcpcb-gerber.zip"
#let jlcpcb-bom-filename = "econopet-rev-b-jlcpcb-bom.csv"
#let jlcpcb-cpl-filename = "econopet-rev-b-jlcpcb-cpl.csv"
#let mouser-bom-filename = "econopet-rev-b-mouser-bom.csv"
#let jlcpcb-gerber-url = downloads-url + "/" + jlcpcb-gerber-filename
#let jlcpcb-bom-url = downloads-url + "/" + jlcpcb-bom-filename
#let jlcpcb-cpl-url = downloads-url + "/" + jlcpcb-cpl-filename
#let mouser-bom-url = downloads-url + "/" + mouser-bom-filename

#show: cbm-manual.with(
  title: "EconoPET\n40/8096",
  subtitle: "Assembly Guide",
  description: "Guide to ordering, assembling, and initializing an EconoPET 40/8096 mainboard",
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
  pdf-filename: "econopet-assembly-guide.pdf",
  disclaimer: econopet-disclaimer(
    safety-url: "https://dlehenbauer.github.io/econopet/user-guide/#ch-1-safety",
  ),
)

#chapter-one(
  jlcpcb-gerber-filename,
  jlcpcb-gerber-url,
  jlcpcb-bom-filename,
  jlcpcb-bom-url,
  jlcpcb-cpl-filename,
  jlcpcb-cpl-url,
  mouser-bom-filename,
  mouser-bom-url,
)
