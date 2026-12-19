// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#import "manual.typ": note

// Gives the shared microSD preparation steps, ending with card insertion.
#let microsd-initialization() = [
  The EconoPET uses a microSD card to configure the system at power-on and
  reset. To prepare a microSD card follow these steps:

  + Download and unzip the firmware archive from the
    #link("https://github.com/DLehenbauer/econopet/releases/latest")[latest EconoPET release on GitHub].

  + Format the microSD card with the FAT32 or exFAT filesystem. If you have
    trouble formatting the card, use the
    #link("https://www.sdcard.org/downloads/")[SD Memory Card Formatter] tool
    from the SD Association.

  + Copy the unzipped contents of the firmware archive to the root of the
    microSD card, then insert the card into the EconoPET.

  Always use a freshly prepared microSD card for each firmware update. The
  EconoPET modifies the card contents after firmware installation to avoid
  unnecessary upgrade attempts when resetting the system.

  For best compatibility, use a recently manufactured microSD card with a
  capacity of at least 8 GB but less than 1 TB.
]
