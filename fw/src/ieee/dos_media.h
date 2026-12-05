// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "ieee/diskimage.h"

#ifdef __cplusplus
extern "C" {
#endif

/** Number of virtual IEEE dual-drive units managed by one media bank (`8..11`). */
#define DOS_MEDIA_UNIT_COUNT 4u

/** Number of independent drive slots (`0` and `1`) per virtual dual-drive unit. */
#define DOS_MEDIA_SLOTS_PER_UNIT 2u

/** Drive hardware and DOS ROM profile selected by mounted media geometry. */
typedef enum {
    /** No disk image is mounted in either slot of the unit. */
    DOS_MODEL_NONE,
    /** Commodore 4040 dual single-sided drive running DOS 2.0r2 (`D64`). */
    DOS_MODEL_4040,
    /** Commodore 8050 dual single-sided MPI drive running DOS 2.7 (`D80`). */
    DOS_MODEL_8050,
    /** Commodore 8250 dual double-sided MPI drive running DOS 2.7 (`D82`). */
    DOS_MODEL_8250,
} dos_model_t;

/** Map a `dos_model_t` (`4040`, `8050`, `8250`) to its raw `diskimage_type_t`, or `diskimage_type_none`. */
static inline diskimage_type_t dos_model_image_type(const dos_model_t model) {
    switch (model) {
    case DOS_MODEL_4040:
        return diskimage_type_d64;
    case DOS_MODEL_8050:
        return diskimage_type_d80;
    case DOS_MODEL_8250:
        return diskimage_type_d82;
    default:
        return diskimage_type_none;
    }
}

/** Host backing-storage outcomes (distinct from native DOS status numbers). */
typedef enum {
    /** Operation succeeded. */
    DOS_MEDIA_OK,
    /** Null pointer, out-of-bounds unit/slot, or malformed descriptor. */
    DOS_MEDIA_INVALID,
    /** Image size, reader callback, or type does not match a supported raw format. */
    DOS_MEDIA_UNSUPPORTED,
    /** Nonempty slots in the same unit have different disk-image formats. */
    DOS_MEDIA_MIXED_PAIR,
    /** Requested slot has no mounted image. */
    DOS_MEDIA_ABSENT,
    /** Reference token does not match the slot's current mount generation. */
    DOS_MEDIA_STALE,
    /** Track, sector, or BAM part index is outside the model's valid geometry. */
    DOS_MEDIA_RANGE,
    /** Write attempted on a mounted image with no write callback. */
    DOS_MEDIA_READ_ONLY,
    /** Backing read, write, or flush callback failed. */
    DOS_MEDIA_IO_ERROR,
    /** Bank mount-generation counter reached `UINT32_MAX` and cannot wrap safely. */
    DOS_MEDIA_ID_EXHAUSTED,
    /** Requested lifecycle operation cannot proceed while work remains active. */
    DOS_MEDIA_BUSY,
} dos_media_result_t;

/** Complete buffered host writes for `context` without closing the underlying handle. */
typedef bool (*dos_media_flush_fn)(void* context);

/**
 * Borrowed host-storage callbacks for one drive slot.
 *
 * The facade retains handle ownership on failure and closes retired handles only
 * after a binding change succeeds. A zero-initialized struct denotes an empty slot.
 */
typedef struct {
    /** Raw disk-image geometry and read/write callbacks (`type == diskimage_type_none` when empty). */
    diskimage_t image;
    /** Persistence callback required when `image.write != NULL` (`NULL` when read-only or empty). */
    dos_media_flush_fn flush;
} dos_media_io_t;

/** Per-slot binding, generation token, and unflushed-write state. */
typedef struct {
    /** Borrowed image callbacks and context for this slot. */
    dos_media_io_t io;
    /** Nonzero mount generation assigned when mounted, or `0` when empty. */
    uint32_t identity;
    /** True when a write was attempted since the last successful `flush`. */
    bool dirty;
} dos_media_slot_t;

/** Dual-slot media state and shared drive model for one IEEE unit. */
typedef struct {
    /** Drive `0` and drive `1` slot bindings. */
    dos_media_slot_t slots[DOS_MEDIA_SLOTS_PER_UNIT];
    /** Shared DOS hardware model derived from mounted slot format (`DOS_MODEL_NONE` when both empty). */
    dos_model_t model;
} dos_media_unit_t;

/**
 * Host media bank across all virtual IEEE drive units.
 *
 * Zero-initialize once per bank lifetime. Do not zero a live bank to reset DOS:
 * `generation` must survive unmounts so stale work cannot target remounted media.
 */
typedef struct {
    /** Per-unit slot bindings and selected drive models. */
    dos_media_unit_t units[DOS_MEDIA_UNIT_COUNT];
    /** Monotonically increasing mount-generation counter across all units. */
    uint32_t generation;
} dos_media_bank_t;

/** Generation-checked capability token identifying one mounted unit and slot. */
typedef struct {
    /** Nonzero bank generation captured when the reference was issued. */
    uint32_t identity;
    /** Target unit index (`0..DOS_MEDIA_UNIT_COUNT - 1`). */
    uint8_t unit;
    /** Target drive slot (`0` or `1`). */
    uint8_t slot;
} dos_media_ref_t;

/**
 * Validate exact raw sizes, writable flush support, and pair format agreement.
 * Performs no I/O and leaves `*model` unchanged on failure.
 */
dos_media_result_t dos_media_validate_pair(
    const dos_media_io_t pair[DOS_MEDIA_SLOTS_PER_UNIT], dos_model_t* model);

/**
 * Publish a complete slot pair after validation and flushing the previous pair.
 * The facade must first quiesce the unit and finalize its pending DOS work.
 * A successful change invalidates both slots' old references without affecting other units.
 */
dos_media_result_t dos_media_set_unit(dos_media_bank_t* bank, unsigned int unit,
    const dos_media_io_t pair[DOS_MEDIA_SLOTS_PER_UNIT]);

/**
 * Mount, replace, or remove (`media == NULL`) one slot using full unit-pair validation and flush rules.
 * A successful change invalidates old references for both slots of `unit`.
 */
dos_media_result_t dos_media_set_slot(dos_media_bank_t* bank, unsigned int unit,
    unsigned int slot, const dos_media_io_t* media);

/** Issue a generation-bound reference for `(unit, slot)`, leaving `*reference` unchanged on failure. */
dos_media_result_t dos_media_reference(const dos_media_bank_t* bank, unsigned int unit,
    unsigned int slot, dos_media_ref_t* reference);

/** Read one validated 256-byte sector. A failed storage callback may partially modify `output`. */
dos_media_result_t dos_media_read(dos_media_bank_t* bank, dos_media_ref_t reference,
    unsigned int track, unsigned int sector, uint8_t output[DISKIMAGE_SECTOR_SIZE]);

/**
 * Read one raw BAM sector by zero-based `part` (`0` on 4040, `0..1` on 8050, `0..3` on 8250).
 * Performs raw sector access without BAM validation, allocation, or repair.
 * Note that BAM track `38` on 8050/8250 is distinct from directory track `39`.
 */
dos_media_result_t dos_media_read_bam(dos_media_bank_t* bank, dos_media_ref_t reference,
    unsigned int part, uint8_t output[DISKIMAGE_SECTOR_SIZE]);

/**
 * Mark the slot dirty and write one validated 256-byte sector, retaining dirty state on failure.
 * Success indicates backing-callback completion rather than host flush or native DOS acknowledgement.
 */
dos_media_result_t dos_media_write(dos_media_bank_t* bank, dos_media_ref_t reference,
    unsigned int track, unsigned int sector, const uint8_t input[DISKIMAGE_SECTOR_SIZE]);

/** Flush dirty slots of `unit`, retaining dirty state on any slot whose flush fails. */
dos_media_result_t dos_media_flush_unit(dos_media_bank_t* bank, unsigned int unit);

/**
 * Flush every unit before detaching any media.
 * The facade must first finalize DOS work across all units. Failure retains all bindings and remaining dirty state.
 */
dos_media_result_t dos_media_unmount_all(dos_media_bank_t* bank);

#ifdef __cplusplus
}
#endif
