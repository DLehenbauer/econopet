// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#pragma once

#include <stdbool.h>
#include <stddef.h>

/** Root SD-card directory reserved for diagnostic assets and scratch storage. */
#define DIAG_SCRATCH_ROOT_DIR "/test"

/** Disposable SD-card tree purged before setup and during cleanup of media diagnostics. */
#define DIAG_SCRATCH_TMP_DIR "/test/tmp"

/**
 * Purge the entire /test/tmp scratch tree without recursion while preserving
 * other /test assets. Returns false with error_out populated on failure.
 */
bool diag_scratch_purge(char* error_out, size_t error_size);

/**
 * Ensure both /test and /test/tmp exist as directories on the mounted SD card.
 * Returns false with error_out populated on failure.
 */
bool diag_scratch_ensure_dirs(char* error_out, size_t error_size);
