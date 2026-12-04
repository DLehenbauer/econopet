// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#pragma once

#include <stdbool.h>
#include <stddef.h>

/** Disposable SD-card directory created before setup and removed during cleanup of media diagnostics. */
#define DIAG_SCRATCH_DIR "/tmp"

/**
 * Purge the entire /tmp scratch tree without recursion, including /tmp itself.
 * Returns false with error_out populated on failure.
 */
bool diag_scratch_purge(char* error_out, size_t error_size);

/**
 * Ensure /tmp exists as a directory on the mounted SD card.
 * Returns false with error_out populated on failure.
 */
bool diag_scratch_ensure_dir(char* error_out, size_t error_size);
