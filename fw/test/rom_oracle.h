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

/** Byte size of the 6504 controller RRIOT/MIOT ROM (`$FC00..$FFFF`, `901466-04` / `901869-01`). */
#define ROM_ORACLE_FDC_ROM_SIZE 1024u

/** Maximum plain GCR-decoded byte capacity of a single physical track revolution (`9,230` on D80/D82 zone 3). */
#define ROM_ORACLE_MAX_TRACK_BYTES 9600u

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
    /** Controller-error translation entry (`ERROR` on 4040, `JERROR` on DOS 2.7). */
    uint16_t error_entry;
    /** `CMDER3` unwind entry (`$D956` on 4040, `$F0AD` on DOS 2.7). */
    uint16_t cmder3;
    /** Start of job-retry routine (`TSTJOB` on 4040, `JTSTJB` on DOS 2.7). */
    uint16_t tstjob_start;
    /** Exclusive end of job-retry routine (`WATJOB` on 4040, `SETHDR` on DOS 2.7). */
    uint16_t tstjob_end;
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
    /** `$4300`-page `CMDNUM` command index. */
    uint16_t cmdnum;
    /** Base address of the `DSKID` two-drive disk-ID table. */
    uint16_t dskid;
    /** `$1000`-page `DOS` mode byte on DOS 2.7 (`0` on 4040). */
    uint16_t dos;
    /** `$1000`-page `NSIDES` side count (`1` or `2`) on DOS 2.7 (`0` on 4040). */
    uint16_t nsides;
    /** `$4300`-page `LINUSE` channel-allocation bitmask. */
    uint16_t linuse;
    /** `$4300`-page 16-bit `BUFUSE` buffer-allocation bitmask. */
    uint16_t bufuse;
    /** Base address of the 19-byte `LINTAB` secondary-address map. */
    uint16_t lintab;
    /** Base address of the 16-pair `BUFTAB` zero-page pointer table. */
    uint16_t buftab;
    /** Base address of the `BUF0` primary buffer table. */
    uint16_t buf0;
    /** Base address of the `BUF1` secondary buffer table. */
    uint16_t buf1;
    /** Base address of the `SS` side-sector buffer table. */
    uint16_t ss;
    /** Base address of the `FILTYP` channel file-type table. */
    uint16_t filtyp;
    /** Base address of the `LSTCHR` last-character offset table. */
    uint16_t lstchr;
    /** Base address of the `RECL`/`NBKL` table. */
    uint16_t recl;
    /** Base address of the `RECH`/`NBKH` table. */
    uint16_t rech;
    /** Base address of the `NR` next-record offset table. */
    uint16_t nr;
    /** Base address of the `RS` record-size table. */
    uint16_t rs;
    /** `$4300`-page `LSTDRV` last-selected drive variable. */
    uint16_t lstdrv;
    /** Zero-page `DRVNUM` active drive variable. */
    uint16_t drvnum;
    /** `$4300` base address of `CMDBUF`. */
    uint16_t cmdbuf;
    /** `$4300`-page `STRSIZ` filename-prefix length variable. */
    uint16_t strsiz;
    /** `$4300`-page `TEMPSA` saved secondary address variable. */
    uint16_t tempsa;
    /** `$43DC` base address of `ERRBUF`. */
    uint16_t errbuf;
    /** Base address of `NAMBUF` (`$41B4` on 4040, `$43B8` on DOS 2.7). */
    uint16_t nambuf;
    /** Zero-page `LSNADR` listener primary address (`$28 | unit`). */
    uint16_t lsnadr;
    /** Zero-page `TLKADR` talker primary address (`$48 | unit`). */
    uint16_t tlkadr;
    /** 4040 `$4300`-page `DIRENT` packed directory index table (`0` on DOS 2.7). */
    uint16_t dirent;
    /** DOS 2.7 `$4300`-page `MDIRTY` per-drive dirty-BAM table (`0` on 4040). */
    uint16_t mdirty;
    /** DOS 2.7 `$1000`-page `WPSW` write-protect/media-change table (`0` on 4040). */
    uint16_t wpsw;
    /** DOS 2.7 `$4300`-page `NODRV` drive-not-ready table (`0` on 4040). */
    uint16_t nodrv;
    /** DOS 2.7 `$4300`-page `NDBL` free-block low-byte table (`0` on 4040). */
    uint16_t ndbl;
    /** DOS 2.7 `$4300`-page `NDBH` free-block high-byte table (`0` on 4040). */
    uint16_t ndbh;
    /** DOS 2.7 `$4300`-page `DSEC` directory sector table (`0` on 4040). */
    uint16_t dsec;
    /** DOS 2.7 `$4300`-page `DIND` directory byte-offset table (`0` on 4040). */
    uint16_t dind;
    /** 8250 `$1000`-page `SSSGRP` resident super-side group table (`0` on 4040). */
    uint16_t sssgrp;
    /** 8250 `$1000`-page `SSSTRK` super-side track table (`0` on 4040). */
    uint16_t ssstrk;
    /** 8250 `$1000`-page `SSSSEC` super-side sector table (`0` on 4040). */
    uint16_t ssssec;
    /** DOS 2.7 `$1000`-page `TLGAP` inter-sector gap variable copied to `MAXGAP` (`$2075`, `0` on 4040). */
    uint16_t tlgap;
} rom_oracle_addrs_t;

/** Per-image formatter/diagnostic residue provenance preserved across unit resets until remount/unmount. */
typedef struct {
    /** True when at least one 6504-uploaded buffer page contributed to sectors written onto this disk image. */
    bool active;
    /** Per-offset (`0..255`) 256-value bitset of real 6504 residue bytes written onto this disk image. */
    uint8_t allowed[256][32];
} rom_oracle_tail_prov_t;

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
    /** Number of `READ`/`WVERFY` jobs to allow before injecting `fail_read_count` checksum errors. */
    unsigned int fail_read_after;
    /** Remaining transient `ORACLE_CHECKSUM` (`5`) errors to inject on `READ`/`WVERFY` jobs. */
    unsigned int fail_read_count;
    /** Number of `WRITE` jobs to allow before injecting `fail_write_count` verify errors. */
    unsigned int fail_write_after;
    /** Remaining transient `ORACLE_VERIFY_ERROR` (`7`) errors to inject on `WRITE` jobs. */
    unsigned int fail_write_count;
} rom_oracle_disk_t;

/**
 * Dual-CPU 6502 + 6504 hardware model for Commodore 4040r2 and 8050/8250 MPI drives.
 *
 * Executes both the main 6502 DOS ROM (`901468-14/-15/-16` or `901887-01` + `901888-01`)
 * and the 6504 disk-controller ROM (`901466-04` or `901869-01`, plus uploaded SRAM
 * formatter and initialization payloads) via `m6502.h` over shared 4x1 KiB SRAM,
 * 6532 RIOTs, 6522 VIA, 6530 RRIOT/MIOT, stepper phases, and rotational track buffers.
 */
typedef struct {
    /** Cycle-stepped main DOS NMOS 6502 CPU state (`bcd_disabled = false`). */
    m6502_t cpu;
    /** Active 64-bit `m6502.h` pin mask for the main 6502 CPU. */
    uint64_t pins;
    /** Cycle-stepped disk-controller 6504 CPU state (`bcd_disabled = false`). */
    m6502_t fdc_cpu;
    /** Active 64-bit `m6502.h` pin mask for the 6504 controller CPU. */
    uint64_t fdc_pins;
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
    /** Four 1 KiB shared SRAM banks at `$1000`, `$2000`, `$3000`, and `$4000` (`$0400..$13FF` on 6504). */
    uint8_t sram[4][1024];
    /** 64-byte 6530 RRIOT/MIOT private RAM (`$0000..$003F` and stack `$0100..$013F` on 6504). */
    uint8_t fdc_ram[64];
    /** 6522 VIA registers (`$0040..$004F` on 6504) driving stepper phases, motors, GCR mode, and T1. */
    uint8_t via_orb;
    uint8_t via_ddrb;
    uint8_t via_ora;
    uint8_t via_ddra;
    uint8_t via_pa_in;
    uint8_t via_acr;
    uint8_t via_pcr;
    uint8_t via_ifr;
    uint8_t via_ier;
    uint8_t via_t1ll;
    uint8_t via_t1lh;
    uint16_t via_t1c;
    bool via_t1_armed;
    /** 6530 RRIOT/MIOT registers (`$0080..$008F` on 6504) driving GCR write data, zone, side, WP, and `/IRQ`. */
    uint8_t rriot_ora;
    uint8_t rriot_ddra;
    uint8_t rriot_orb;
    uint8_t rriot_ddrb;
    uint32_t rriot_timer_cycles;
    uint8_t rriot_timer_shift;
    bool rriot_irq_enabled;
    bool rriot_irq_flag;
    /** Physical head position per drive (`2..70` half-tracks on 4040, `1..77` cylinders on 8050/8250). */
    uint8_t head_step_pos[2];
    /** Last 2-bit stepper coil phase (`0..3`) observed per drive on `VIA PB`. */
    uint8_t last_stepper_phase[2];
    /** Remaining optical WP-sensor transition stages (`2 -> 1 -> 0`) for physical media insert/eject. */
    uint8_t wp_pulse_stage[2];
    /** Pending media/WP sensor transitions deferred while main DOS is mid-bus-frame (`0` = none, `1` = WP, `2` = sleeve). */
    uint8_t pending_wpsw[2];
    /** Monotonic per-drive mount generation used to invalidate the cached rotational track buffer. */
    uint32_t disk_mount_gen[2];
    /** Per-drive (`0..1`) rotational plain-GCR byte ring buffers, sync marks, and write-gate bitmaps. */
    uint8_t trk_data[2][ROM_ORACLE_MAX_TRACK_BYTES];
    uint8_t trk_sync[2][ROM_ORACLE_MAX_TRACK_BYTES / 8u];
    uint8_t trk_written[2][ROM_ORACLE_MAX_TRACK_BYTES / 8u];
    uint16_t trk_len[2];
    uint16_t trk_pos[2];
    uint16_t trk_subticks[2];
    uint8_t trk_logical[2];
    uint8_t trk_zone[2];
    uint32_t trk_mount_gen[2];
    bool trk_valid[2];
    bool trk_has_writes[2];
    bool fdc_on_sync;
    /** Shared immutable ROM bytes, ACME symbol list, and pre-resolved core addresses. */
    const rom_oracle_image_t* image;
    /** Lowest 16-bit CPU address mapped to ROM (`$D000` on 4040, `$C000` on 8050/8250). */
    uint16_t rom_start;
    /** Drive 0 and drive 1 media bindings. */
    rom_oracle_disk_t disk[2];
    /** Per-job (`0..14`) latched fault returned across `TSTJOB`/`JTSTJB`/`RECOV` retries of the same job. */
    uint8_t latched_job_fault[ROM_ORACLE_JOB_COUNT];
    /** Active job index (`0..14`, or `0xFF`) and header coordinates for platter read-checksum fault injection. */
    uint8_t active_fdc_job;
    uint8_t active_fdc_op;
    uint8_t last_hdr_ring[6];
    uint8_t last_hdr_trk;
    uint8_t last_hdr_sec;
    uint16_t fault_read_idx;
    uint8_t fault_read_xor;
    /** Per-sector write tracking and bad-spot fault map during uploaded 6504 `FORMAT` (`EXEC` `$E0`). */
    bool fmt_sector_counted[155][32];
    bool fmt_sector_failed[155][32];
    /** Bitmask and exact 256-byte snapshots of `bufs[0..3]` holding uploaded 6504 `FORMAT` or `CNTLRI` code/scratch. */
    uint8_t page_is_6504_upload;
    uint8_t upload_snapshot[4][256];
    /** Nonzero controller error code injected on matching `forced_operation` jobs across retries. */
    uint8_t forced_result;
    /** Masked job opcode (`0x80` `READ`, etc.) targeted by `forced_operation`. */
    uint8_t forced_operation;
    /** Total main-6502 clock ticks executed since `rom_oracle_load` (preserved across `rom_oracle_boot`). */
    uint64_t cycles;
    /** Total 6504 controller clock ticks executed since `rom_oracle_load`. */
    uint64_t fdc_cycles;
    /** Number of controller jobs executed since `rom_oracle_load`. */
    unsigned int job_count;
    /** Last executed controller job metadata for distinguishing forward read progress from cyclic stalls. */
    uint8_t last_job_op;
    uint8_t last_job_drive;
    uint8_t last_job_trk;
    uint8_t last_job_sec;
    uint8_t last_job_status;
    /** Number of successful controller `WRITE` and `EXEC` mutations since `rom_oracle_load`. */
    unsigned int write_count;
    /** Outcome of the most recent `rom_oracle_run` invocation. */
    rom_oracle_result_t last_result;
} rom_oracle_t;

/** Pulse the 6504 optical write-protect sensor (`sleeve_pass` = disk insert/eject, else WP-tab toggle) on `drive`. */
void rom_oracle_notify_media_event(rom_oracle_t* oracle, unsigned int drive, bool sleeve_pass, bool run_idle_loop);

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

/** Return the pre-resolved hot-symbol address table for `oracle`'s loaded ROM family. */
const rom_oracle_addrs_t* rom_oracle_addrs(const rom_oracle_t* oracle);

/** Return a read-only pointer to the 256-byte SRAM page backing `BUFIND[buf_index]` (`0..14`). */
const uint8_t* rom_oracle_buf_ptr(const rom_oracle_t* oracle, unsigned int buf_index);

/** Return true if `value` equals the ROM formatter residue byte at `(buf_index, offset)`. */
bool rom_oracle_is_fmt_residue_byte(const rom_oracle_t* oracle, unsigned int buf_index, uint8_t offset, uint8_t value);

/** Record `oracle`'s active formatter/diagnostic buffer provenance into `*prov` when a sector is written. */
void rom_oracle_record_tail_prov(const rom_oracle_t* oracle, rom_oracle_tail_prov_t* prov);

/** Return true if `value` matches recorded formatter/diagnostic residue provenance `prov` at `offset`. */
bool rom_oracle_matches_tail_prov(const rom_oracle_t* oracle, const rom_oracle_tail_prov_t* prov, uint8_t offset,
                                  uint8_t value);

/** Latch `WPSW[drive] = 1` on a quiescent DOS 2.7 oracle and execute one `IDL1..IDL9` `CLDCHN` pass. */
void rom_oracle_step_idle_wpsw(rom_oracle_t* oracle, unsigned int drive);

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
