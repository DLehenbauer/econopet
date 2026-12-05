// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <check.h>

#include "ieee/dos.h"

/** Number of drive slots (`0..1`) per virtual disk unit. */
#define DOS_CORPUS_DRIVES 2u

/** Pre-built disk-image seed templates cached once per drive model for instant cloning. */
typedef enum {
    /** Freshly formatted dual disks (`N0:BASEZERO,ID`, `N1:BASEONE,XY`). */
    DOS_CORPUS_CLEAN = 0,
    /** Near-full BAM disks with ~18 free sectors across outer, directory-adjacent, and upper zones. */
    DOS_CORPUS_NEAR_FULL,
    /** Multi-sector directory with >18 files, deleted holes, locked `<`, splat `*`, `$00`-track, and `$A0` names. */
    DOS_CORPUS_RICH_DIR,
    /** Pre-built REL files (`RS = 1`, `RS = 17`, `RS = 254` multi-SS, and 8250 multi-group super-side). */
    DOS_CORPUS_REL_COMPLEX,
    /** Full 17-sector directory with distinct closed files and a free extension sector. */
    DOS_CORPUS_LONG_DIR,
    /** Sparse multi-sector directory with one closed file and a validated BAM. */
    DOS_CORPUS_SPARSE_DIR,
    /** Full 14-sector directory with closed files and a validated BAM. */
    DOS_CORPUS_COPY_DIR,
    /** Number of cached seed corpus templates per model. */
    DOS_CORPUS_COUNT,
} dos_corpus_kind_t;

/** Find a directory entry by exact padded name on `image` and return a mutable pointer to its 30-byte slot. */
uint8_t* dos_corpus_find_dir_entry(uint8_t* image, diskimage_type_t type, uint8_t dir_trk, const char* name);

/** Return a cached read-only seed corpus image for `(model, corpus, drive)`, built lazily via C DOS. */
const uint8_t* dos_corpus_image(dos_model_t model, dos_corpus_kind_t corpus, unsigned int drive, uint32_t* size_out);

/** Construct the Check golden disk-image smoke suite verifying C DOS, 6502 ROM oracle, and VICE CRC-32 alignment. */
Suite* dos_golden_suite(void);
