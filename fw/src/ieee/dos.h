// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "ieee/dos_media.h"

#ifdef __cplusplus
extern "C" {
#endif

/** Logical channel count (`0..5` file channels, `6` `CMDCHN`, `7` `ERRCHN`). */
#define DOS_CHANNEL_COUNT 8u

/** Number of file-allocatable logical channels (`0..5`, `LINUSE = $3F`). */
#define DOS_FILE_CHANNEL_COUNT 6u

/** Number of shared data/directory/side buffers in the `BUFUSE` pool (`0..11`). */
#define DOS_BUFFER_COUNT 12u

/** Maximum buffers owned by one file channel (`BUF0`, `BUF1`, `SS`). */
#define DOS_CHANNEL_BUFFER_COUNT 3u

/** Logical command-length limit (`CMDLEN = 58`). */
#define DOS_COMMAND_LIMIT 58u

/** Command receive limit before overflow (`59` in 4040r2 `tst2:87` and DOS 2.7). */
#define DOS_COMMAND_RECEIVE_CAPACITY (DOS_COMMAND_LIMIT + 1u)

/** Maximum parsed filename entries in `FILTBL` (`MXFILS = 5`). */
#define DOS_FILENAME_COUNT 5u

/** Unassigned buffer or `LINTAB` sentinel (`$FF`). */
#define DOS_UNUSED 0xffu

/** Maximum bytes previewed into the fabric TX FIFO in a single burst. */
#define DOS_STAGE_CAPACITY 64u

/** Maximum formatted status text length in `ERRBUF` (`$43DC..$43FF` = 36 bytes). */
#define DOS_STATUS_TEXT_MAX 36u

/** Status buffer capacity including trailing CR and NUL terminator. */
#define DOS_STATUS_LINE_CAPACITY (DOS_STATUS_TEXT_MAX + 1u + 1u)

/** Per-unit RAM ceiling (`4096 + 2 * 256 = 4608` bytes) keeping `units[4] <= 18 KiB`. */
#define DOS_UNIT_MAX_BYTES 4608u

/** Shared controller prefix at `$1000..$1002`, before `JOBS` at `$1003`. */
#define DOS_CONTROLLER_PREFIX_SIZE 3u

/** Decimal status codes formatted by `dos_status()`. */
typedef enum {
    DOS_STATUS_OK = 0,
    DOS_STATUS_FILES_SCRATCHED = 1,
    DOS_STATUS_READ_ERROR = 23,
    DOS_STATUS_WRITE_ERROR = 25,
    DOS_STATUS_WRITE_PROTECT = 26,
    DOS_STATUS_SYNTAX = 30,
    DOS_STATUS_INVALID_COMMAND = 31,
    DOS_STATUS_COMMAND_TOO_LONG = 32,
    DOS_STATUS_INVALID_NAME = 33,
    DOS_STATUS_NO_FILE = 34,
    DOS_STATUS_NO_RECORD = 50,
    DOS_STATUS_RECORD_OVERFLOW = 51,
    DOS_STATUS_FILE_TOO_LARGE = 52,
    DOS_STATUS_FILE_OPEN = 60,
    DOS_STATUS_NOT_FOUND = 62,
    DOS_STATUS_FILE_EXISTS = 63,
    DOS_STATUS_TYPE_MISMATCH = 64,
    DOS_STATUS_NO_BLOCK = 65,
    DOS_STATUS_ILLEGAL_TRACK_SECTOR = 66,
    DOS_STATUS_ILLEGAL_SYSTEM_TRACK_SECTOR = 67,
    DOS_STATUS_NO_CHANNEL = 70,
    DOS_STATUS_DIRECTORY_ERROR = 71,
    DOS_STATUS_DISK_FULL = 72,
    DOS_STATUS_POWER_ON = 73,
    DOS_STATUS_NOT_READY = 74,
} dos_status_code_t;

/** Retained logical talker source across FIFO staging and NRFD consumption. */
typedef struct {
    uint8_t channel;
    bool status;
} dos_source_t;

/** Read-only diagnostic snapshot of error-channel progress for transport logging. */
typedef struct {
    unsigned int position;
    unsigned int length;
} dos_status_progress_t;

/** Host continuation for ADDREL and NEWSS, kept separate from the native ROM tables. */
typedef struct {
    /** Current ADDREL and NEWSS continuation phases. */
    uint8_t phase, ss_phase;
    /** Data block's forward link and own coordinates retained while NEWSS yields. */
    uint8_t link_trk, link_sec, hdr_trk, hdr_sec;
    /** NEWSS peer-table position, remaining peer index, and new side-sector coordinates. */
    uint8_t ss_pos, ss_next, ss_trk, ss_sec;
} dos_rel_bulk_t;

/** Compact continuation state reserved for the bounded O(N)-sector outer loops. */
typedef struct {
    uint8_t kind;
    uint8_t phase;
    uint16_t visited[2];
    /** DELFIL progress and BAM hops retained across a budgeted map selection. */
    uint8_t chain_phase, map_hops;
    /** REL subroutine progress survives parking a COPY continuation in the union. */
    dos_rel_bulk_t rel;
    union {
        struct {
            uint8_t drive;
            uint8_t track;
            uint8_t sector;
            bool for_duplicate;
        } format;
        struct {
            uint8_t dst_drive;
            uint8_t track;
            uint8_t next_sector;
            uint8_t temp2;
            uint8_t buf_idx;
        } duplicate;
        struct {
            uint8_t saved[8];
            bool is_cpydtd;
        } copy;
        struct {
            uint8_t data_trk;
            uint8_t data_sec;
            uint8_t dir_buf;
            uint8_t saved_sa;
            uint8_t dir_index;
            uint8_t drive;
            uint8_t outer_sa;
        } chain;
        struct {
            uint8_t append_sa;
            uint8_t rel_caller;
            uint8_t rel_saved_data;
            uint8_t rel_saved_eoiflg;
            uint8_t addfil_caller;
            uint8_t addfil_sa;
            uint8_t addfil_lx;
            uint8_t addfil_trk;
            uint8_t addfil_sec;
            uint8_t addfil_type;
            bool need_srchst;
            /** Resume SRRE's directory reread before continuing SEARCH. */
            bool need_srre;
            bool rel_one_more;
            bool rel_finish_tail;
            bool is_cpydtd;
            bool copy_at_eof;
            uint8_t saved_cpydtd[8];
        } scan;
    } u;
} dos_bulk_t;

/**
 * Flat-RAM per-unit state mirroring Commodore 4040r2 and 8050/8250 MPI DOS tables.
 *
 * Uses zero channel unions and zero modal read cursors. `bufs[12]` (`BAM0`) hosts
 * 4040 `NAMBUF` at offset `$B4`, `bufs[14]` (`$4300`) hosts `CMDBUF`, `$433A..$433D`
 * boundary variables, DOS 2.7 `NAMBUF` (`$B8`), and `ERRBUF` (`$DC`), and `bufs[0..3]`
 * physically alias DOS 2.7 `VBAMS` (`$1D00..$20FF`).
 */
typedef struct {
    uint8_t bufs[15u][DISKIMAGE_SECTOR_SIZE];
    /** 8250 prefix bytes observed by malformed SSS group lookups across the `$13FF` mirror. */
    uint8_t controller_prefix[DOS_CONTROLLER_PREFIX_SIZE];
    uint8_t jobs[15u];
    uint8_t lstjob[15u];
    uint8_t hdr_id[15u][2];
    uint8_t hdr_ts[15u][2];

    uint8_t buftab[16u];
    uint8_t bufpage[16u];
    uint8_t lintab[19u];
    uint8_t buf0[DOS_CHANNEL_COUNT];
    uint8_t buf1[DOS_CHANNEL_COUNT];
    uint8_t ss[DOS_CHANNEL_COUNT];
    uint8_t filtyp[DOS_CHANNEL_COUNT];
    uint8_t chnrdy[DOS_CHANNEL_COUNT];
    uint8_t chndat[DOS_CHANNEL_COUNT];
    uint8_t lstchr[DOS_CHANNEL_COUNT];
    uint8_t nbkl[DOS_CHANNEL_COUNT];
    uint8_t nbkh[DOS_CHANNEL_COUNT];
    uint8_t nr[DOS_CHANNEL_COUNT];
    uint8_t rs[DOS_CHANNEL_COUNT];
    uint8_t dsec[DOS_CHANNEL_COUNT];
    uint8_t dind[DOS_CHANNEL_COUNT];
    uint8_t sssgrp[DOS_CHANNEL_COUNT];
    uint8_t ssstrk[DOS_CHANNEL_COUNT];
    uint8_t ssssec[DOS_CHANNEL_COUNT];

    uint8_t filtbl[DOS_FILENAME_COUNT + 1u];
    uint8_t filtrk[DOS_FILENAME_COUNT];
    uint8_t filsec[DOS_FILENAME_COUNT];
    uint8_t fildrv[DOS_FILENAME_COUNT];
    uint8_t fildat[DOS_FILENAME_COUNT];
    uint8_t pattyp[DOS_FILENAME_COUNT];
    uint8_t entsec[DOS_FILENAME_COUNT];
    uint8_t entind[DOS_FILENAME_COUNT];

    uint8_t numsec[7];
    uint8_t trknum[8];
    uint8_t bamtrk[5];
    uint8_t bamsec[5];

    uint16_t bufuse;
    uint16_t ndb[2];
    uint16_t usrjmp;
    uint8_t linuse;

    uint8_t dos_mode;
    uint8_t nsides;
    uint8_t switch_flag;
    uint8_t vernum;
    uint8_t dirtrk;
    uint8_t maxtrk;
    uint8_t mtrack;
    uint8_t bamsiz;
    uint8_t mapoff;
    uint8_t lotrk;
    uint8_t dsknam;
    uint8_t secinc;
    uint8_t revcnt;
    uint8_t nzones;
    uint8_t autofg;

    uint8_t lsnadr, tlkadr, lsnact, tlkact, adrsed;
    uint8_t drvnum, lstdrv, track, sector, lindx, sa, orgsa;
    uint8_t data, eoiflg, jobnum, jobrtn, cmd, lstsec, lbused;
    uint8_t cmdsiz, limit, char_reg;
    uint8_t f1cnt, f2cnt, f1ptr, f2ptr, patflg, image, drvcnt, drvflg, found;
    uint8_t ent_fnd, dirlst, dirsec, delsec, delind, lstbuf, index, filcnt;
    uint8_t typflg, mode, type, prgtrk, prgdrv, prgsec, wlindx, rlindx, erword;
    uint8_t rec, trkss, secss, recptr, ssnum, ssind, relptr, grpnum, r0, r1, r3, r5, t1, t2;
    uint16_t nbtemp;
    uint16_t dir_hops;

    uint8_t bmpnt_buf;
    uint8_t bmpnt_off;
    uint8_t dirbuf_buf;
    uint8_t dirbuf_off;

    uint8_t dskid[2][2];
    uint8_t mdirty[2];
    uint8_t wpsw[2];
    uint8_t nodrv[2];
    uint8_t rel_dir_bam_dirty;
    uint8_t dir_published;
    uint8_t unit_index;
    uint8_t status_len;

    dos_model_t model;
    dos_media_ref_t slot_ref[DOS_MEDIA_SLOTS_PER_UNIT];
    uint32_t media_id_gen[DOS_MEDIA_SLOTS_PER_UNIT];
    uint8_t media_id[DOS_MEDIA_SLOTS_PER_UNIT][2];
    uint32_t epoch;
    bool collecting;
    bool cmdwat;
    bool stalled;
    dos_bulk_t bulk;
} dos_unit_t;

#if defined(__cplusplus)
static_assert(sizeof(dos_unit_t) <= DOS_UNIT_MAX_BYTES,
              "dos_unit_t must stay <= 4608 bytes so units[4] fits within 18 KiB");
#else
_Static_assert(sizeof(dos_unit_t) <= DOS_UNIT_MAX_BYTES,
               "dos_unit_t must stay <= 4608 bytes so units[4] fits within 18 KiB");
#endif

/** Reset one native unit's resources and status without changing mounted media. */
void dos_reset(dos_unit_t* unit, dos_model_t model);

/** Apply a decoded secondary, OPEN, or CLOSE byte after transport synchronization. */
void dos_input_address(dos_unit_t* unit, dos_media_bank_t* media, dos_model_t model, uint8_t command, bool listening);

/** Accept one routed command/OPEN input byte and record EOI without dispatching. */
void dos_input_put(dos_unit_t* unit, uint8_t byte, bool eoi);

/** Route data or collect OPEN/command input on the addressed listener, returning handshake acceptance. */
bool dos_listen_put(dos_unit_t* unit, dos_media_bank_t* media, uint8_t byte, bool eoi);

/** Report whether an EOI-terminated command or OPEN record awaits dispatch. */
bool dos_input_ready(const dos_unit_t* unit);

/** Execute a completed OPEN or command request after affected FIFO copies are retired. */
void dos_input_dispatch(dos_unit_t* unit, dos_media_bank_t* media, unsigned int index);

/** Report runnable bounded O(N)-sector cooperative work slices. */
bool dos_work_pending(const dos_unit_t* unit);

/** Report whether `unit` has entered a modeled native ROM infinite loop (`NULBUF`, `CPYDTD`, `LK25`). */
bool dos_stalled(const dos_unit_t* unit);

/** Resolve a secondary and preview up to `capacity` bytes into `output`. */
unsigned int dos_output_stage(dos_unit_t* unit, dos_media_bank_t* media, uint8_t secondary, uint8_t* output,
                              unsigned int capacity, bool* eoi, dos_source_t* source);

/** Commit actual NRFD consumption against the source captured by `dos_output_stage`. */
void dos_output_get(dos_unit_t* unit, dos_media_bank_t* media, dos_model_t model, dos_source_t source,
                    unsigned int count);

/** Return retained status progress for transport diagnostics without exposing text. */
dos_status_progress_t dos_status_progress(const dos_unit_t* unit);

/** Start a direct, directory, ordinary-file, or REL OPEN on `secondary`. */
void dos_open(dos_unit_t* unit, dos_media_bank_t* media, unsigned int index, uint8_t secondary, const uint8_t* name,
              unsigned int length);

/** Advance one bounded (`<= 4` sector I/Os) cooperative work slice. */
void dos_work(dos_unit_t* unit, dos_media_bank_t* media);

/** Close `secondary` (`0..15`), returning false while `@:` `DELFIL` remains pending or on error. */
bool dos_close(dos_unit_t* unit, dos_media_bank_t* media, dos_model_t model, uint8_t secondary);

/** Finalize open writers and dirty REL BAM state before host unmount/reset, preserving state on failure. */
bool dos_finalize(dos_unit_t* unit, dos_media_bank_t* media);

/** Format a decimal `dos_status_code_t` at `(track, sector)` into `ERRBUF`. */
void dos_status(dos_unit_t* unit, dos_model_t model, dos_status_code_t code, uint8_t track, uint8_t sector);

/** Return the logical channel index (`0..5`) open on `secondary` (`0..14`), or `DOS_UNUSED`. */
uint8_t dos_find_channel(const dos_unit_t* unit, uint8_t secondary);

/** Preview up to `capacity` bytes on file channel `channel` (`0..5`) without mutating `*unit` or disk state. */
unsigned int dos_stage(dos_unit_t* unit, dos_media_bank_t* media, uint8_t channel, uint8_t* output,
                       unsigned int capacity, bool* eoi);

/** Commit `count` consumed FIFO bytes on file channel `channel` (`0..5`). */
void dos_get(dos_unit_t* unit, dos_media_bank_t* media, uint8_t channel, unsigned int count);

/** Preview up to `capacity` unread status bytes (including trailing CR + EOI) without advancing `ERRCHN`. */
unsigned int dos_status_stage(const dos_unit_t* unit, uint8_t* output, unsigned int capacity, bool* eoi);

/** Advance `ERRCHN` by `count` consumed bytes, resetting to `00, OK` upon CR consumption. */
void dos_status_get(dos_unit_t* unit, dos_model_t model, unsigned int count);

#ifdef __cplusplus
}
#endif
