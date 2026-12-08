// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Reflected CRC-32/ISO-HDLC (IEEE 802.3 / zlib) polynomial. */
#define CRC32_POLYNOMIAL 0xedb88320u

/** Initial accumulator value for streaming `crc32_update()` calls. */
#define CRC32_INIT UINT32_MAX

/** Advance a running CRC-32 accumulator `crc` over `len` bytes of `data`. */
static inline uint32_t crc32_update(uint32_t crc, const uint8_t* const data, const size_t len) {
    for (size_t i = 0u; i < len; ++i) {
        crc ^= data[i];
        // Subtracting the low bit from zero selects the polynomial without a branch.
        for (unsigned int bit = 0u; bit < 8u; ++bit) {
            crc = (crc >> 1u) ^ ((0u - (crc & 1u)) & CRC32_POLYNOMIAL);
        }
    }
    return crc;
}

/** Finalize a running CRC-32 accumulator produced by `crc32_update()`. */
static inline uint32_t crc32_final(const uint32_t crc) {
    return crc ^ UINT32_MAX;
}

/** Compute the finalized IEEE 802.3 CRC-32 over `len` bytes of `data`. */
static inline uint32_t crc32_compute(const uint8_t* const data, const size_t len) {
    return crc32_final(crc32_update(CRC32_INIT, data, len));
}

#ifdef __cplusplus
}
#endif
