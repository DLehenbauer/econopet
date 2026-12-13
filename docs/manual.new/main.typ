// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#import "theme/cbm.typ": cbm-manual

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
  disclaimer: (
    title: "Disclaimer and Notices",
    body: [
      *No Warranty.* To the maximum extent permitted by applicable law, the
      EconoPET project (including its hardware designs, schematics, PCB files,
      bill of materials, gateware, firmware, software, documentation, and any
      resulting hardware) is provided *"AS IS"* and *"AS AVAILABLE,"* with all
      faults and without warranty of any kind, express, implied, or statutory,
      including without limitation any implied warranties of *merchantability*,
      *fitness for a particular purpose*, *non-infringement*, accuracy,
      completeness, or the absence of design or manufacturing defects.

      *Assumption of Risk and Limitation of Liability.* Sourcing parts,
      fabricating, assembling, modifying, installing, or operating this
      hardware involves inherent electrical, thermal, mechanical, and chemical
      hazards (including lethal mains and CRT voltages inside vintage
      computers). You assume all risk and sole responsibility for safe parts
      selection, assembly, testing, installation, and use (see
      #link(<ch-1-safety>)[Safety and Handling Guidelines]). To the maximum
      extent permitted by applicable law, in no event and under no legal theory
      (whether in contract, warranty, strict liability, product liability, or
      tort, including negligence) shall the authors, copyright affirmers, or
      contributors be liable for any direct, indirect, incidental, special,
      consequential, or exemplary damages, personal injury or death, fire,
      damage to host computers, CRT monitors, or peripherals, or loss of data,
      arising out of or relating to this project, even if advised of the
      possibility of such damages.

      *Independent Builders and Distributors.* Anyone who manufactures,
      modifies, sells, or distributes hardware based on this project does so
      solely on their own behalf and responsibility (not as an agent or
      representative of the authors) and is solely responsible for any
      warranties, support, safety warnings, or regulatory compliance
      obligations associated with that hardware, and shall hold the authors
      and contributors harmless from any claims arising from such manufacture
      or distribution.

      *Uncertified Subassembly and High-Risk Exclusion.* EconoPET is an
      experimental, hobbyist open-hardware subassembly, not a finished consumer
      product. It has not been tested or certified for electromagnetic
      compatibility, product safety, or environmental compliance by any
      regulatory body or standards organization (including FCC, CE, UKCA, UL,
      CSA, or RoHS). It is not designed, intended, or authorized for use in
      life-support, medical, industrial, safety-critical, or fail-safe
      applications where malfunction could reasonably result in personal
      injury, fire, or severe property damage.

      *Licensing, Trademarks, and Third-Party Material.* Original EconoPET
      contributions are dedicated to the public domain under CC0 1.0 Universal,
      which does not grant any patent or trademark rights. The CC0 dedication
      does not apply to third-party software, gateware, ROM images, CAD
      libraries, fonts, or other external material incorporated into or
      distributed with EconoPET, which remain subject to their respective
      licenses and notices (see
      #link("https://github.com/DLehenbauer/econopet/blob/main/NOTICE.md")[`NOTICE.md`]
      and the project source tree). All product names, logos, and brands
      mentioned in this document are the property of their respective owners
      and are used solely for identification and compatibility reference, with
      no endorsement, affiliation, or certification implied.    ],
  ),
)

#include "content/chapter-1.typ"
#include "content/chapter-2.typ"
#include "content/chapter-3.typ"
