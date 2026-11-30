// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "chips/m6502.h"

#include "ieee/dos_media.h"

/** Default 6502 clock-tick ceiling per synchronous subroutine or command run. */
#define ROM_ORACLE_MAX_CYCLES 20000000u

/** Number of shared controller job slots (`$1003..$1011`) and `BUFIND` pages. */
#define ROM_ORACLE_JOB_COUNT 15u

/** Byte capacity for the largest supported main-DOS ROM window (`$C000..$FFFF`). */
#define ROM_ORACLE_ROM_SIZE 16384u

/** Stopping reason for a bounded 6502 execution slice in the host ROM oracle. */
typedef enum {
    /** Execution fetched the caller's stop/return trap address (`RTS` completed). */
    ROM_ORACLE_RETURNED,
    /** Execution reached the main-DOS idle loop (`IDLE2` on 4040, `IDL1` on DOS 2.7). */
    ROM_ORACLE_IDLE,
    /** Execution consumed the full tick budget without reaching stop or idle. */
    ROM_ORACLE_BUDGET_EXHAUSTED,
} rom_oracle_result_t;

/** Pre-resolved 16-bit symbol addresses used on hot boot, job, and IEEE paths. */
typedef struct {
    /** Cold/warm DOS initialization entry (`DIAGOK` on 4040, `BEGIN` on DOS 2.7). */
    uint16_t boot_entry;
    /** Main command-dispatch loop entry (`IDLE` on 4040, `VIDLE` on DOS 2.7). */
    uint16_t idle_entry;
    /** Post-command idle loop label (`IDLE2` on 4040, `IDL1` on DOS 2.7). */
    uint16_t idle_loop;
    /** `tst2:PUT` listener byte handler. */
    uint16_t put;
    /** `tst4:GET` talker byte advancer. */
    uint16_t get;
    /** `tst2:FNDRCH` read-channel lookup routine. */
    uint16_t fndrch;
    /** `tst2:FNDWCH` write-channel lookup routine. */
    uint16_t fndwch;
    /** `close:CLOSE` secondary-address close routine. */
    uint16_t close;
    /** Zero-page `SA` secondary address variable. */
    uint16_t sa;
    /** Zero-page `ORGSA` original secondary command byte. */
    uint16_t orgsa;
    /** Zero-page `ADRSED` primary-addressed flag. */
    uint16_t adrsed;
    /** Zero-page `LSNACT` active-listener flag. */
    uint16_t lsnact;
    /** Zero-page `TLKACT` active-talker flag. */
    uint16_t tlkact;
    /** Zero-page `LINDX` logical channel index. */
    uint16_t lindx;
    /** Base address of the `CHNRDY` per-channel readiness table. */
    uint16_t chnrdy;
    /** Base address of the `CHNDAT` per-channel prepared-byte table. */
    uint16_t chndat;
    /** Zero-page `DATA` bus byte register. */
    uint16_t data;
    /** Zero-page `EOIFLG` latched EOI flag (`0x00` = EOI, `0x20` = non-EOI). */
    uint16_t eoiflg;
    /** `$4300`-page `CMDNUM` command index (`0` when unused on 4040 `ATNIRQ`). */
    uint16_t cmdnum;
    /** Base address of the `DSKID` two-drive disk-ID table. */
    uint16_t dskid;
    /** `$1000`-page `DOS` mode byte on DOS 2.7 (`0` on 4040). */
    uint16_t dos;
    /** `$1000`-page `NSIDES` side count (`1` or `2`) on DOS 2.7 (`0` on 4040). */
    uint16_t nsides;
} rom_oracle_addrs_t;

/** One ACME symbol name and 16-bit value parsed from a generated `.sym` file. */
typedef struct {
    /** Null-terminated assembly label name. */
    char name[32];
    /** Assembled 16-bit address or zero-page/constant value from ACME. */
    uint16_t address;
} rom_oracle_symbol_t;

/** Immutable per-family ROM image and ACME symbol table shared across runs. */
typedef struct rom_oracle_image_s rom_oracle_image_t;

/** Borrowed backing-image descriptor for one emulated drive mechanism (`0` or `1`). */
typedef struct {
    /** Caller-owned raw D64/D80/D82 sector storage, or `NULL` when unmounted. */
    uint8_t* bytes;
    /** Byte size of `bytes` (`0` when `bytes` is `NULL`). */
    size_t size;
    /** True when the simulated write-protect sensor blocks `WRITE` and `EXEC` jobs. */
    bool write_protected;
    /** Two-byte disk ID cached from the header sector on mount or `EXEC` format. */
    uint8_t id[2];
} rom_oracle_disk_t;

/**
 * In-process 6502 hardware model for Commodore 4040r2 and 8050/8250 MPI main DOS.
 *
 * Executes the main 6502 DOS ROM via `m6502.h` against hardware-mirrored 6532
 * RIOT RAM/ports and four 1 KiB shared SRAM banks while servicing `$1003..$1011`
 * controller jobs synchronously in C instead of running the 6504 controller CPU.
 */
typedef struct {
    /** Cycle-stepped NMOS 6502 CPU state (`bcd_disabled = false`). */
    m6502_t cpu;
    /** Active 64-bit `m6502.h` address, data, and control pin mask. */
    uint64_t pins;
    /** Selected peripheral profile (`DOS_MODEL_4040`, `DOS_MODEL_8050`, or `DOS_MODEL_8250`). */
    dos_model_t model;
    /** Device-address jumper offset `0..3` corresponding to IEEE devices `8..11`. */
    uint8_t unit_id;
    /** Combined 256-byte RAM of both 6532 RIOTs (`$0000..$00FF`, mirrored at `$0100..$01FF`). */
    uint8_t riot_ram[256];
    /** Output latches and DDRs for RIOT #1 (`$0200..$021F`) and RIOT #2 (`$0280..$029F`). */
    uint8_t riot_io[2][32];
    /** External IEEE-488 data bus input lines sampled at `IEEEDI` (`$0200`, `0xFF` = idle). */
    uint8_t ieeedi;
    /** Four 1 KiB shared SRAM banks at `$1000`, `$2000`, `$3000`, and `$4000` (mirrored `& 0x03FF`). */
    uint8_t sram[4][1024];
    /** Shared immutable ROM bytes, ACME symbol list, and pre-resolved core addresses. */
    const rom_oracle_image_t* image;
    /** Lowest 16-bit CPU address mapped to ROM (`$D000` on 4040, `$C000` on 8050/8250). */
    uint16_t rom_start;
    /** Drive 0 and drive 1 media bindings. */
    rom_oracle_disk_t disk[2];
    /** Nonzero controller error code injected on matching `forced_operation` jobs across retries. */
    uint8_t forced_result;
    /** Masked job opcode (`0x80` `READ`, etc.) targeted by `forced_result`. */
    uint8_t forced_operation;
    /** Total 6502 clock ticks executed since `rom_oracle_load` (preserved across `rom_oracle_boot`). */
    uint64_t cycles;
    /** Number of controller jobs intercepted since `rom_oracle_load`. */
    unsigned int job_count;
    /** Number of successful controller `WRITE` and `EXEC` mutations since `rom_oracle_load`. */
    unsigned int write_count;
    /** Remaining `$1000` handshake writes expected before re-enabling controller job interception after `JUMPC`. */
    uint8_t controller_reset_signals;
    /** Outcome of the most recent `rom_oracle_run` invocation. */
    rom_oracle_result_t last_result;
} rom_oracle_t;

/**
 * Bind `oracle` to the RM10-verified ROM chips and static symbol table for `model`.
 *
 * Reads from `ECONOPET_DRIVE_ROMS_DIR` when set, otherwise `ECONOPET_DRIVE_ROMS_DEFAULT_DIR`.
 * Verifies chip sizes and `DSKINT:RM10` checksums on first load per directory and
 * family, aborting via `vet()` on any missing, unreadable, or corrupted ROM chip.
 */
void rom_oracle_load(rom_oracle_t* oracle, dos_model_t model, uint8_t unit_id);

/** Return the 16-bit value of ACME label `name`, aborting via `vet()` if undefined. */
uint16_t rom_oracle_symbol(const rom_oracle_t* oracle, const char* name);

/** Read one byte through the model's hardware address decoder without side effects. */
uint8_t rom_oracle_read(const rom_oracle_t* oracle, uint16_t address);

/**
 * Write one byte through the model's hardware address decoder.
 *
 * Writes to ROM are ignored. Writes with bit 7 set to `JOBS` (`$1003..$1011`, or
 * any of its `$1400`/`$1800`/`$1C00` SRAM mirrors) synchronously execute the
 * modeled controller job unless the controller is parked in reset rendezvous.
 */
void rom_oracle_write(rom_oracle_t* oracle, uint16_t address, uint8_t value);

/**
 * Attach or detach caller-owned raw disk storage on `drive` (`0` or `1`).
 *
 * `bytes` remains owned by the caller and must stay valid while mounted. When
 * `bytes` is non-NULL, `size` must match the exact D64/D80/D82 container size for
 * `oracle->model`, and `disk[drive].id` is seeded from the image's BAM/header sector.
 */
void rom_oracle_mount(rom_oracle_t* oracle, unsigned int drive, uint8_t* bytes, size_t size, bool write_protected);

/**
 * Cold-initialize RIOT/SRAM state and run main-DOS startup (`DIAGOK` or `BEGIN`) to idle.
 *
 * Preserves bound ROM/symbol tables, `unit_id`, mounted `disk` bindings, and
 * cumulative counters while clearing drive RAM and seeding controller mode bytes.
 */
rom_oracle_result_t rom_oracle_boot(rom_oracle_t* oracle);

/**
 * Prefetch the instruction at `entry` and step the 6502 for up to `budget` clock ticks.
 *
 * Stops before executing the instruction at `stop` (`ROM_ORACLE_RETURNED`) or the
 * model's idle loop label `IDLE2`/`IDL1` (`ROM_ORACLE_IDLE`), recording the outcome
 * in `oracle->last_result`.
 */
rom_oracle_result_t rom_oracle_run(rom_oracle_t* oracle, uint16_t entry, uint16_t stop, unsigned int budget);

/** Push a synthetic `JSR` return frame and invoke pre-resolved ROM address `entry`. */
rom_oracle_result_t rom_oracle_call_addr(rom_oracle_t* oracle, uint16_t entry);

/** Push a synthetic `JSR` return frame and invoke ROM label `name`. */
rom_oracle_result_t rom_oracle_call(rom_oracle_t* oracle, const char* name);

/**
 * Address the drive as an IEEE-488 listener with secondary command `command`.
 *
 * `command` must be `0x60 | sa` (`SECOND 0..15`) or `0xF0 | sa` (`OPEN 0..15`),
 * modeling `ieee:ATNIRQ` (`DCDE40` + `DCDE70`) without sending data or `UNLISTEN`.
 */
void rom_oracle_listen(rom_oracle_t* oracle, uint8_t command);

/**
 * Deliver one byte to the currently addressed listener (`ieee:LSN10..LSN40`).
 *
 * Routes data channels (`SA 0..14`), command channel (`SA 15`), `OPEN` names
 * (`ORGSA = $F0 | sa`), and unopened `SA 1` `SAVE` sink (`LSN25`, which accepts
 * and discards bytes). Aborts via `vet()` if `PUT` exhausts the cycle budget.
 */
bool rom_oracle_listen_put(rom_oracle_t* oracle, uint8_t byte, bool eoi);

/**
 * Execute `UNLISTEN` (`$3F`) and step `IDLE`/`VIDLE` (`ieee:ATN50..ATN70`).
 *
 * Dispatches `PARSXQ` only when a prior EOI byte incremented `CMDWAT`, returning
 * `ROM_ORACLE_IDLE` on completion or `ROM_ORACLE_BUDGET_EXHAUSTED` on a ROM hang.
 */
rom_oracle_result_t rom_oracle_unlisten(rom_oracle_t* oracle);

/** Address the drive as an IEEE-488 talker on `secondary` (`0..15`, `ieee:DCDE60..DCDE70`). */
void rom_oracle_talk(rom_oracle_t* oracle, uint8_t secondary);

/**
 * Latch one prepared byte and EOI flag from the currently addressed talker and advance `GET`.
 *
 * Returns `false` when `FNDRCH` or `CHNRDY` reports the channel is not ready to
 * talk. Aborts via `vet()` if `FNDRCH` or `GET` exhausts `ROM_ORACLE_MAX_CYCLES`.
 */
bool rom_oracle_talk_get(rom_oracle_t* oracle, uint8_t* byte, bool* eoi);

/** Convenience wrapper that addresses `OPEN`/`SECOND 15`, streams `bytes` with final EOI, and `UNLISTEN`s. */
rom_oracle_result_t rom_oracle_command(rom_oracle_t* oracle, uint8_t secondary, bool open, const uint8_t* bytes,
                                       size_t length);

/** Convenience wrapper that addresses `SECOND secondary` (`0..14`) and sends one `LISTEN` byte. */
bool rom_oracle_put(rom_oracle_t* oracle, uint8_t secondary, uint8_t byte, bool eoi);

/** Convenience wrapper that addresses `TALK` `SECOND secondary` (`0..15`) and consumes one byte. */
bool rom_oracle_get(rom_oracle_t* oracle, uint8_t secondary, uint8_t* byte, bool* eoi);

/** Execute ROM `CLOSE` (`ORGSA = 0xE0 | secondary`) for `secondary` (`0..15`). */
rom_oracle_result_t rom_oracle_close(rom_oracle_t* oracle, uint8_t secondary);
