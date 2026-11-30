// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#pragma once

#include <setjmp.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "ieee/dos.h"
#include "ieee/dos_media.h"

/** Number of native 256-byte drive buffer pages (`0..11` pool, `12..13` BAM, `14` `$4300`). */
#define DOS_PAGE_COUNT 15u

/** Ignored SRAM address bits `A11:A10` in each four-page bank. */
#define DOS_SRAM_MIRROR_MASK 0x0c00u

/** MPI 8050/8250 controller `$1000` (`TICK`) ready value written by `CNTLRI` (`901887-01` `$059A`). */
#define DOS_CONTROLLER_TICK 0x03u

/** MPI 8050/8250 controller `$1001` (`DELAY`) value written by `CNTLRI` (`901887-01` `$055A`). */
#define DOS_CONTROLLER_DELAY 0x0eu

/** MPI 8050/8250 controller `$1002` (`CUTMT`) value written by `CNTLRI` (`901887-01` `$055F`). */
#define DOS_CONTROLLER_CUTMT 0x2du

/** Number of shared data/directory/side buffers in the `BUFUSE` pool (`0..11`). */
#define DOS_POOL_BUFFER_COUNT 12u

/** Buffer index for drive 0 cached BAM (`$4100`). */
#define DOS_BAM0_BUF 12u

/** Buffer index for drive 1 cached BAM (`$4200`). */
#define DOS_BAM1_BUF 13u

/** Buffer index for `$4300` command, scratch, DOS 2.7 `NAMBUF`, and `ERRBUF` RAM. */
#define DOS_CMD_BUF 14u

/** Virtual `BUFTAB` slot index (`15`) for the error-channel byte pointer (`CB+2`). */
#define DOS_ERR_PTR_SLOT 15u

/** Number of `BUFTAB` low-byte pointer slots (`0..13` buffers, `14` `CMDBUF`, `15` `ERRBUF`). */
#define DOS_BUFTAB_COUNT 16u

/** Logical channel count (`0..5` file channels, `6` `CMDCHN`, `7` `ERRCHN`). */
#define DOS_MXCHNS 8u

/** Number of file-allocatable logical channels (`0..5`, `LINUSE = $3F`). */
#define DOS_FILE_CHANNELS 6u

/** Logical channel index reserved for the command channel (`CMDCHN = 6`). */
#define DOS_CMDCHN 6u

/** Logical channel index reserved for the error-status channel (`ERRCHN = 7`). */
#define DOS_ERRCHN 7u

/** Maximum secondary address index in `LINTAB` (`0..18`). */
#define DOS_MAXSA 18u

/** IEEE command/status secondary address (`15`). */
#define DOS_CMDSA 15u

/** Internal `LINTAB` slot for the error-status reader (`16`). */
#define DOS_ERRSA 16u

/** Internal read secondary address (`17`). */
#define DOS_IRSA 17u

/** Internal write secondary address (`18`). */
#define DOS_IWSA 18u

/** Maximum parsed filename entries in `FILTBL` (`MXFILS = 5`). */
#define DOS_MXFILS 5u

/** Logical command-length limit (`CMDLEN = 58`). */
#define DOS_CMDLEN 58u

/** Command receive limit before overflow (`59` in 4040r2 `tst2:87` and DOS 2.7). */
#define DOS_CMD_CAPACITY 59u

/** Offset of 4040 `NAMBUF` inside `BAM0` (`$41B4 - $4100 = 180`). */
#define DOS_NAMBUF_4040_OFFSET 0xb4u

/** Offset of DOS 2.7 `NAMBUF` inside `$4300` (`$43B8 - $4300 = 184`). */
#define DOS_NAMBUF_8250_OFFSET 0xb8u

/** Offset of `ERRBUF` inside `$4300` (`$43DC - $4300 = 220`). */
#define DOS_ERRBUF_OFFSET 0xdcu

/** Byte size of `NAMBUF` directory display workspace (`NBSIZ = 27`). */
#define DOS_NBSIZ 27u

/** Initial `BUFUSE` mask reserving indices `12..15` (`$F000`). */
#define DOS_BUFUSE_INIT 0xf000u

/** Initial `LINUSE` mask marking logical channels `0..5` free (`$3F`). */
#define DOS_LINUSE_INIT 0x3fu

/** Soft logical sector-I/O yield threshold checked at outer O(N)-sector loop boundaries. */
#define DOS_SLICE_SECTORS 16u

/** Maximum linked BAM sector hops per `SETMAP` lookup (`<= 4` BAM sectors on 8250). */
#define DOS_MAX_BAM_HOPS 4u

/** Controller sector-read job opcode (`equate:READ = $80`). */
#define DOS_JOB_READ 0x80u

/** Controller sector-write job opcode (`equate:WRITE = $90`). */
#define DOS_JOB_WRITE 0x90u

/** Controller sector write-verify job opcode (`equate:WVERFY = $A0`). */
#define DOS_JOB_WVERFY 0xa0u

/** Controller header-seek job opcode (`equate:SEEK = $B0`). */
#define DOS_JOB_SEEK 0xb0u

/** Controller DOS 2.7 sector-seek job opcode (`DOS_8250/equate:SECSEK = $B8`). */
#define DOS_JOB_SECSEK 0xb8u

/** Controller head-restore bump job opcode (`equate:BUMP = $C0`). */
#define DOS_JOB_BUMP 0xc0u

/** Controller jump-to-buffer job opcode (`equate:JUMPC = $D0`). */
#define DOS_JOB_JUMPC 0xd0u

/** Controller seek-and-execute buffer job opcode (`equate:EXEC = $E0`). */
#define DOS_JOB_EXEC 0xe0u

/** Controller completion code for no error (`1`). */
#define DOS_CTL_OK 1u

/** Controller completion code for missing block header (`2` -> `20,READ ERROR`). */
#define DOS_CTL_NO_HEADER 2u

/** Controller completion code for missing sync mark (`3` -> `21,READ ERROR`). */
#define DOS_CTL_NO_SYNC 3u

/** Controller completion code for missing data block (`4` -> `22,READ ERROR`). */
#define DOS_CTL_NO_DATA 4u

/** Controller completion code for data checksum error (`5` -> `23,READ ERROR`). */
#define DOS_CTL_CHECKSUM 5u

/** Controller completion code for write-verify mismatch (`7` -> `25,WRITE ERROR`). */
#define DOS_CTL_VERIFY 7u

/** Controller completion code for write-protected medium (`8` -> `26,WRITE PROTECT ON`). */
#define DOS_CTL_WRITE_PROTECT 8u

/** Controller completion code for header checksum error (`9` -> `27,READ ERROR`). */
#define DOS_CTL_HEADER_CHECKSUM 9u

/** Controller completion code for disk ID mismatch (`11` -> `29,DISK ID MISMATCH`). */
#define DOS_CTL_ID_MISMATCH 11u

/** Controller completion code for DOS 2.7 format speed error (`12` -> `75,FORMAT SPEED ERROR`). */
#define DOS_CTL_FORMAT_SPEED 12u

/** Controller completion code for GCR byte decoding error (`16` -> `24,READ ERROR`). */
#define DOS_CTL_DECODE 16u

/** Channel not ready (`i_odef:NOTRDY = $00`). */
#define DOS_NOTRDY 0x00u

/** Channel ready to accept listener bytes (`i_odef:RDYLST = $01`). */
#define DOS_RDYLST 0x01u

/** Non-EOI indicator bit in `CHNRDY` and `EOIFLG` (`i_odef:EOISND = $08`, `0` when asserting EOI). */
#define DOS_EOISND 0x08u

/** Channel ready to talk on IEEE bus (`i_odef:TALKER = $80`). */
#define DOS_TALKER 0x80u

/** Sequential talker ready to send final byte with EOI (`i_odef:EOIOUT = $80`). */
#define DOS_EOIOUT 0x80u

/** Sequential talker ready to send non-final byte without EOI (`i_odef:RDYTLK = $88`). */
#define DOS_RDYTLK 0x88u

/** Direct or REL channel ready for both talk (no EOI) and listen (`i_odef:RNDRDY = $89`). */
#define DOS_RNDRDY 0x89u

/** Direct or REL channel ready to talk with EOI (`i_odef:RNDEOI = $81`). */
#define DOS_RNDEOI 0x81u

/** Deleted file type code (`equate:DELTYP = 0`). */
#define DOS_DELTYP 0u

/** Sequential (`SEQ`) file type code (`equate:SEQTYP = 1`). */
#define DOS_SEQTYP 1u

/** Program (`PRG`) file type code (`equate:PRGTYP = 2`). */
#define DOS_PRGTYP 2u

/** User (`USR`) file type code (`equate:USRTYP = 3`). */
#define DOS_USRTYP 3u

/** Relative (`REL`) file type code (`equate:RELTYP = 4`). */
#define DOS_RELTYP 4u

/** Direct-access (`#`) buffer channel type code (`equate:DIRTYP = 7`). */
#define DOS_DIRTYP 7u

/** `FILTYP` record-overflow flag bit (`equate:OVRFLO = $20`). */
#define DOS_OVRFLO 0x20u

/** 4040 `FILTYP` REL read-in-progress flag bit (`DOS_4040/equate:GETFLG = $40`). */
#define DOS_GETFLG 0x40u

/** DOS 2.7 `FILTYP` dirty-REL-file flag bit (`DOS_8250/equate:DYFILE = $40`). */
#define DOS_DYFILE 0x40u

/** `FILTYP` last-record / EOF flag bit (`equate:LRF = $80`). */
#define DOS_LRF 0x80u

/** Read access mode (`equate:RDMODE = 0`). */
#define DOS_RDMODE 0u

/** Write access mode (`equate:WTMODE = 1`). */
#define DOS_WTMODE 1u

/** Append access mode (`equate:APMODE = 2`). */
#define DOS_APMODE 2u

/** Modify (`M`) access mode (`equate:MDMODE = 3`). */
#define DOS_MDMODE 3u

/** Native BCD status `$00` (`00, OK`). */
#define DOS_ERR_OK 0x00u

/** Native BCD status `$01` (`01,FILES SCRATCHED`). */
#define DOS_ERR_SCRATCHED 0x01u

/** Native BCD status `$30` (`30,SYNTAX ERROR`). */
#define DOS_ERR_BADSYN 0x30u

/** Native BCD status `$31` (`31,SYNTAX ERROR`, invalid command). */
#define DOS_ERR_BADCMD 0x31u

/** Native BCD status `$32` (`32,SYNTAX ERROR`, command > 58 bytes). */
#define DOS_ERR_LONGLN 0x32u

/** Native BCD status `$33` (`33,SYNTAX ERROR`, invalid filename/pattern). */
#define DOS_ERR_BADFN 0x33u

/** Native BCD status `$34` (`34,SYNTAX ERROR`, missing filename). */
#define DOS_ERR_NOFILE 0x34u

/** Native DOS 2.7 BCD status `$39` (`39, FILE NOT FOUND`, `UTLODR`). */
#define DOS_ERR_NOCFIL 0x39u

/** Native BCD status `$50` (`50, RECORD NOT PRESENT`). */
#define DOS_ERR_NOREC 0x50u

/** Native BCD status `$51` (`51,OVERFLOW IN RECORD`). */
#define DOS_ERR_RECOVF 0x51u

/** Native BCD status `$52` (`52, FILE TOO LARGE`). */
#define DOS_ERR_BIGFIL 0x52u

/** Native BCD status `$60` (`60, WRITE FILE OPEN`). */
#define DOS_ERR_FILOPN 0x60u

/** Native BCD status `$61` (`61, FILE NOT OPEN`). */
#define DOS_ERR_FILNOP 0x61u

/** Native BCD status `$62` (`62, FILE NOT FOUND`). */
#define DOS_ERR_FLNTFD 0x62u

/** Native BCD status `$63` (`63, FILE EXISTS`). */
#define DOS_ERR_FLEXST 0x63u

/** Native BCD status `$64` (`64, FILE TYPE MISMATCH`). */
#define DOS_ERR_MISTYP 0x64u

/** Native BCD status `$65` (`65,NO BLOCK`). */
#define DOS_ERR_NOBLK 0x65u

/** Native BCD status `$66` (`66,ILLEGAL TRACK OR SECTOR`). */
#define DOS_ERR_BADTS 0x66u

/** Native BCD status `$67` (`67,ILLEGAL TRACK OR SECTOR`, system track/sector). */
#define DOS_ERR_SYSTS 0x67u

/** Native BCD status `$70` (`70,NO CHANNEL`). */
#define DOS_ERR_NOCHNL 0x70u

/** Native BCD status `$71` (`71,DIR ERROR`). */
#define DOS_ERR_DIRERR 0x71u

/** Native BCD status `$72` (`72, DISK FULL`). */
#define DOS_ERR_DSKFUL 0x72u

/** Native BCD status `$73` (`73,CBM DOS V2` / `73,CBM DOS V2.7`). */
#define DOS_ERR_CBMVER 0x73u

/** Native DOS 2.7 BCD status `$74` (`74,DRIVE NOT READY`). */
#define DOS_ERR_NODRIV 0x74u

/** Native DOS 2.7 BCD status `$75` (`75,FORMAT SPEED ERROR`). */
#define DOS_ERR_FMTERR 0x75u

/** Carriage return (`$0D`). */
#define DOS_CR 0x0du

/** Tagged continuation kind for the 5 bounded O(N)-sector outer loops. */
typedef enum {
    /** No multi-slice O(N)-sector operation is active. */
    DOS_BULK_NONE = 0,
    /** `NEW` full-disk sector erase continuation. */
    DOS_BULK_FORMAT,
    /** `DUPLICATE` track/group copy continuation. */
    DOS_BULK_DUPLICATE,
    /** `COPY` / `COPYALL` file-stream copy continuation. */
    DOS_BULK_COPY,
    /** `SCRATCH`, `VALIDATE`, or `@:` `DELFIL` sector-chain continuation. */
    DOS_BULK_CHAIN,
    /** Multi-sector directory scan, `APPEND` walk, or `ADDREL` growth continuation. */
    DOS_BULK_GROW_OR_SCAN,
} dos_bulk_kind_t;

/** Sub-phase tags for `DOS_BULK_GROW_OR_SCAN` resumable directory scans and `APPEND`. */
typedef enum {
    /** `OPEN ...,A` sequential end-of-file walk (`open:APPEND`). */
    DOS_SCAN_APPEND_OPEN = 0,
    /** Self-concatenating `COPY` (`C:A=A,B`) `APPEND` walk (`rename:COP05`). */
    DOS_SCAN_APPEND_CONCAT,
    /** Initial `FFST` directory lookup during `OPEN` (`open:OP20..OP40`). */
    DOS_SCAN_OPEN_FFST,
    /** Initial `FFST` directory lookup during `LOAD "$"` (`open:LOADIR`). */
    DOS_SCAN_LOADIR_FFST,
    /** Two-name `LOOKUP` scan during `RENAME` (`rename:RENAME`). */
    DOS_SCAN_RENAME_LOOKUP,
    /** Initial `FFST` pattern scan during `SCRATCH` (`scrtch:SCRTCH`). */
    DOS_SCAN_SCRATCH_FFST,
    /** Subsequent `FFRE` pattern scan during `SCRATCH` (`scrtch:SC25`). */
    DOS_SCAN_SCRATCH_FFRE,
    /** Multi-file `LOOKUP` scan during named `COPY` (`rename:COPY`). */
    DOS_SCAN_COPY_LOOKUP,
    /** Initial `FFST` source scan during disk-to-disk `COPYALL` (`copyall:MOVLP2`). */
    DOS_SCAN_CPYDTD_FFST,
    /** Per-file destination `LOOKUP` during `COPYALL` (`copyall:EXLP2`). */
    DOS_SCAN_CPYDTD_LOOKUP,
    /** Subsequent `FFRE` source scan during `COPYALL` (`copyall:EXLP1`). */
    DOS_SCAN_CPYDTD_FFRE,
    /** Initial `SRCHST` directory scan during `VALIDATE` (`verdir:VERDIR`). */
    DOS_SCAN_VALIDATE_SRCHST,
    /** Subsequent `SRRE` directory scan during `VALIDATE` (`verdir:VD20`). */
    DOS_SCAN_VALIDATE_SRRE,
    /** Multi-block REL file extension (`addrel:ADDREL` / `rename:CYEXT`). */
    DOS_SCAN_ADDREL,
    /** Free-slot directory scan when creating a new file entry (`addfil:ADDFIL`). */
    DOS_SCAN_ADDFIL,
} dos_scan_phase_t;

/** Caller resume context when `ADDFIL` yields across `DOS_SLICE_SECTORS`. */
typedef enum {
    /** Resume `OPWRIT -> OPFIN` after `ADDFIL` completes (`open:OPWRIT`). */
    DOS_ADDFIL_OPEN = 0,
    /** Resume named `COPY` (`CY10`) after `ADDFIL` completes (`rename:CY`). */
    DOS_ADDFIL_COPY = 1,
    /** Resume `COPYALL` (`CY10`) with saved scan state after `ADDFIL` completes (`copyall:EXLP2`). */
    DOS_ADDFIL_CPYDTD = 2,
} dos_addfil_caller_t;

/** Side sectors per group (`equate:NSSL = 6`). */
#define DOS_REL_SIDE_COUNT 6u

/** Data-block track/sector pointers per side sector (`equate:NSSP = 120`). */
#define DOS_REL_POINTER_COUNT 120u

/** Byte offset of the first data-block pointer in a side sector (`equate:SSIOFF = 16`). */
#define DOS_REL_POINTER_OFFSET 16u

/** Byte offset of the 6-entry peer side-sector table in a side sector (`4`). */
#define DOS_REL_SIDE_TABLE_OFFSET 4u

/** Byte offset of the group pointer table in an 8250 super side sector (`3`). */
#define DOS_REL_GROUP_TABLE_OFFSET 3u

/** Byte offset of the side-sector index (`0..5`) or `$FE` super-side-sector marker (`2`). */
#define DOS_REL_SIDE_NUMBER_OFFSET 2u

/** Number of group pointer slots in an 8250 super side sector (`91`). */
#define DOS_REL_MAX_GROUP 91u

/** `SSSGRP` and sector-byte-2 marker identifying the resident 8250 super side sector (`254`). */
#define DOS_REL_GROUP_SUPER 254u

/** `SSSGRP` sentinel indicating no group or super side sector is currently resident (`255`). */
#define DOS_REL_GROUP_NONE 255u

/** Highest 8250 group index probed first by `system:RDLG` (`$5A = 90`). */
#define DOS_REL_END_GROUP_START 90u

/** Caller resume context when `ADDREL` yields across `DOS_SLICE_SECTORS`. */
typedef enum {
    /** `WRTREL` invoked directly from IEEE `LISTEN` (`dos_listen_put`). */
    DOS_REL_CALLER_LISTEN = 0,
    /** DOS 2.7 `CYEXT` pre-extension before `COPY` byte transfer (`rename:CYEXT`). */
    DOS_REL_CALLER_CYEXT = 1,
    /** `WRTREL` invoked via `PIBYTE` inside `COPY` / `CPYDTD` (`rename:CY15`). */
    DOS_REL_CALLER_COPY_PIBYTE = 2,
} dos_rel_caller_t;

/** Result of a bounded directory scan step (`SRCHST`, `SRRE`, `SEARCH`, `LOOKUP`, `FFST`, `FFRE`). */
typedef enum {
    /** Directory scan reached end of chain (and any remaining drive) without a match. */
    DOS_DIR_END = 0,
    /** Matching valid or deleted directory slot is resident at `DIRBUF`. */
    DOS_DIR_FOUND = 1,
    /** Cooperative sector I/O slice budget reached with scan state retained for `dos_work_slice`. */
    DOS_DIR_YIELD = 2,
} dos_dir_result_t;

/** Return mutable pointer to `STRSIZ` (`$433A` on 4040, `$433C` on DOS 2.7) in `bufs[14]`. */
static inline uint8_t* dos_strsiz_ptr(dos_unit_t* const unit) {
    return &unit->bufs[DOS_CMD_BUF][unit->model == DOS_MODEL_4040 ? 0x3au : 0x3cu];
}

/** Read `STRSIZ` (`$433A` on 4040, `$433C` on DOS 2.7) from `bufs[14]`. */
static inline uint8_t dos_strsiz(const dos_unit_t* const unit) {
    return unit->bufs[DOS_CMD_BUF][unit->model == DOS_MODEL_4040 ? 0x3au : 0x3cu];
}

/** Return mutable pointer to `TEMPSA` (`$433B` on 4040, `$433D` on DOS 2.7) in `bufs[14]`. */
static inline uint8_t* dos_tempsa_ptr(dos_unit_t* const unit) {
    return &unit->bufs[DOS_CMD_BUF][unit->model == DOS_MODEL_4040 ? 0x3bu : 0x3du];
}

/** Read `TEMPSA` (`$433B` on 4040, `$433D` on DOS 2.7) from `bufs[14]`. */
static inline uint8_t dos_tempsa(const dos_unit_t* const unit) {
    return unit->bufs[DOS_CMD_BUF][unit->model == DOS_MODEL_4040 ? 0x3bu : 0x3du];
}

/** Return mutable pointer to `CMDNUM` (`$437A` on 4040, `$433B` on DOS 2.7) in `bufs[14]`. */
static inline uint8_t* dos_cmdnum_ptr(dos_unit_t* const unit) {
    return &unit->bufs[DOS_CMD_BUF][unit->model == DOS_MODEL_4040 ? 0x7au : 0x3bu];
}

/** Read `CMDNUM` (`$437A` on 4040, `$433B` on DOS 2.7) from `bufs[14]`. */
static inline uint8_t dos_cmdnum(const dos_unit_t* const unit) {
    return unit->bufs[DOS_CMD_BUF][unit->model == DOS_MODEL_4040 ? 0x7au : 0x3bu];
}

/** Transient stack-allocated execution context carrying the `CMDERR` `setjmp` unwind frame. */
typedef struct {
    /** Target virtual drive unit. */
    dos_unit_t* unit;
    /** Backing media bank for sector reads and writes. */
    dos_media_bank_t* media;
    /** Unit index (`0..3`, corresponding to IEEE device `8 + unit_index`). */
    unsigned int unit_index;
    /** Sector I/O count executed in the current cooperative slice. */
    unsigned int sector_io_count;
    /** `setjmp` target unwound by `CMDERR`, `CMDER2`, and `ERROR` (`TXS` / `JMP IDLE`). */
    jmp_buf cmderr_env;
    /** True when `cmderr_env` is armed by a top-level entry point. */
    bool trap_armed;
    /** True during speculative `dos_stage` preview so `SETJOB` rejects any `WRITE` before disk mutation. */
    bool forbid_writes;
} dos_ctx_t;

/** Return true while `unit` has runnable slice work or has entered a modeled ROM stall. */
static inline bool dos_busy(const dos_unit_t* const unit) { return unit->stalled || unit->bulk.kind != DOS_BULK_NONE; }

/** Maximum sector links walked before treating a file/directory chain as cyclic (`> 4166` on D82). */
#define DOS_MAX_CHAIN_HOPS 4200u
/** Sub-phase tags stored in `unit->bulk.phase` for `DOS_BULK_CHAIN`. */
enum {
    /** `SCRATCH` freeing REL side-sector chain (`scrtch:SC15..SC17`). */
    CHAIN_SCRATCH_SIDE = 0u,
    /** `SCRATCH` freeing file data chain (`scrtch:SC17..SC20`). */
    CHAIN_SCRATCH_DATA = 1u,
    /** `VALIDATE` marking REL side-sector chain (`verdir:VD15..VD17`). */
    CHAIN_VALIDATE_SIDE = 5u,
    /** `VALIDATE` marking file data chain (`verdir:VD17..VD20`). */
    CHAIN_VALIDATE_DATA = 6u,
    /** `VALIDATE` marking directory chain from `(DIRTRK, 0)` (`verdir:VD10`). */
    CHAIN_VALIDATE_DIR = 7u,
    /** `VALIDATE` final `MO10` / `WTMAPS` BAM writeback (`verdir:VD10` tail). */
    CHAIN_VALIDATE_WRITE_BAM = 10u,
};
/** `SSTEST` return codes encoding `(N, V)` flags (`ER0..ER3` in `romtbl`). */
typedef enum {
    /** `N = 0, V = 0`: target side sector is resident and data pointer is nonzero. */
    REL_SSTEST_ER0 = 0,
    /** `N = 0, V = 1`: target side sector is not resident, peer pointer is nonzero. */
    REL_SSTEST_ER1 = 1,
    /** `N = 1, V = 0`: target side sector is resident, data pointer is zero. */
    REL_SSTEST_ER2 = 2,
    /** `N = 1, V = 1`: target group or peer side-sector pointer does not exist. */
    REL_SSTEST_ER3 = 3,
} rel_sstest_t;

/* --- dos_addfil.c --- */

/** Populate or extend directory with a new file entry for `OPNWCH`, yielding `true` if sliced (`ADDFIL`). */
bool dos_addfil_start(dos_ctx_t* ctx, dos_addfil_caller_t caller, const uint8_t saved_cpydtd[8]);

/** Complete `ADDFIL` and its caller tail after a sliced directory scan finishes. */
void dos_addfil_after_scan(dos_ctx_t* ctx, bool found_slot);

/* --- dos_addrel.c --- */

/** Run `ADDR1..AR40` preflight and initial link setup, returning false if 8250 `ADDBIG` needs 0 blocks. */
bool dos_addr1_preflight(dos_ctx_t* const ctx, bool* const one_more_out);

/** Step `AR45/AR50..AR70` within `DOS_SLICE_SECTORS`, returning true if more slices remain. */
bool dos_addrel_loop(dos_ctx_t* const ctx, bool* const one_more, bool* const finish_tail);

/** Prepare `ADRELS` end-of-file state prior to `FNDREL` or `CYEXT` (`addrel:ADRELS`). */
void dos_adrels(dos_ctx_t* const ctx);

/* --- dos_begin.c --- */

/** Initialize channel tables, geometry variables, and power-on status without clearing zero-page or SRAM. */
void dos_init_tables(dos_unit_t* const unit, const unsigned int unit_index);

/* --- dos_block.c --- */

/** Execute `U*` (`USER`) command (`USER`). */
void dos_user(dos_ctx_t* ctx);

/** Open direct-access `#` / `#n` buffer channel (`OPNBLK`). */
void dos_opnblk(dos_ctx_t* ctx);

/** Execute `B-*` (`BLOCK`) command (`BLOCK`). */
void dos_block(dos_ctx_t* ctx);

/* --- dos_close.c --- */

/** Execute `CLOSE` for `unit->sa` (`CLOSE`). */
void dos_rom_close(dos_ctx_t* ctx);

/** Close all secondary addresses `14..0` (`CLSALL`). */
void dos_clsall(dos_ctx_t* ctx);

/** Close secondary address `unit->sa` if open, returning `true` if `@:` `DELFIL` sliced (`CLSCHN`). */
bool dos_clschn(dos_ctx_t* ctx, uint8_t resume_phase);

/** Close open `REL` channel `unit->lindx` on `unit->sa` (`CLSREL` / `CLSBIG`). */
void dos_clsrel(dos_ctx_t* ctx);

/** Flush final block(s) of sequential write channel `unit->lindx` (`CLSWRT`). */
void dos_clswrt(dos_ctx_t* ctx);

/** Finalize directory entry of `unit->lindx` on `CLOSE`, returning `true` if `@:` `DELFIL` sliced (`CLSDIR`). */
bool dos_clsdir(dos_ctx_t* ctx, uint8_t resume_phase);

/** Complete the post-`DELFIL` directory update tail of `CLSDIR` (`close:CLSD6`). */
void dos_clsdir_finish(dos_ctx_t* const ctx, const uint8_t dir_buf, const uint8_t saved_sa);

/* --- dos_controller.c --- */

/** Update cached physical header ID for `drive` (`0` or `1`) at `generation` (used on full `NEW`/`FORMAT`). */
void dos_set_media_id(dos_unit_t* unit, unsigned int drive, uint32_t generation, uint8_t id0, uint8_t id1);

/** Execute the controller side of one `JOBS[job]` request against backing media, returning a controller status code. */
uint8_t dos_execute_controller_io(dos_ctx_t* const ctx, const uint8_t cmd, const uint8_t job);

/* --- dos_copyall.c --- */

/** Enter `MOVLP2` of disk-to-disk `COPYALL` (`copyall:MOVLP2`). */
void dos_cpydtd_movlp2(dos_ctx_t* const ctx);

/** Start copying matched entry in `CPYDTD` (`copyall:FIXIT..EXLP2`). */
void dos_cpydtd_prepare_entry(dos_ctx_t* const ctx);

/** Complete `CPYDTD` entry setup after target `LOOKUP` finishes (`copyall:EXLP2 -> CY`). */
void dos_cpydtd_after_lookup(dos_ctx_t* const ctx, const uint8_t saved_scan[8]);

/** Reset per-pass state for `CPYDTD` (`copyall:PUPS1`). */
void dos_pups1(dos_unit_t* const unit);

/* --- dos_copysetup.c --- */

/** Execute `C` (`DSKCPY` / `COPY` / `CPYDTD`) command (`DSKCPY`). */
void dos_dskcpy(dos_ctx_t* ctx);

/** Parse `=` drive pair for `C0=1` and `D0=1` (`PRSEQ`). */
void dos_prseq(dos_ctx_t* const ctx);

/* --- dos_dskint.c --- */

/** Initialize `unit` for `model` and `unit_index` (`0..3`), running `DIAGOK`/`BEGIN` setup. */
void dos_init(dos_unit_t* unit, dos_model_t model, unsigned int unit_index);

/* --- dos_duplct.c --- */

/** Execute `D` (`DUPLICATE`) command (`DUPLCT`). */
void dos_duplct(dos_ctx_t* ctx);

/** Advance multi-slice 11-buffer `DUPLICATE` copy (`duplct:CPYD1..CPYTRK`). */
void dos_duplicate_work(dos_ctx_t* const ctx);

/** Advance multi-slice `FORMAT` sector zeroing and metadata phases (`DOS_BULK_FORMAT`). */
void dos_format_work(dos_ctx_t* const ctx);

/** Initialize RAM buffers and verify writable target media before starting `FORMAT` (`duplct:FORMAT`). */
void dos_start_format(dos_ctx_t* const ctx, const bool for_duplicate);

/* --- dos_erproc.c --- */

/** Translate controller error `ctl_err` on `job`, run `VALIDATE` `INITDR` if active, and unwind (`ERROR`). */
_Noreturn void dos_error(dos_ctx_t* ctx, uint8_t ctl_err, uint8_t job);

/** Unwind to idle with `bcd_code` at current `unit->track` and `unit->sector` (`CMDER2`). */
_Noreturn void dos_cmder2(dos_ctx_t* ctx, uint8_t bcd_code);

/** Convert binary byte `value` (`0..255`) into ASCII decimal at `bufs[14][offset]` (`HEXDEC`). */
uint8_t dos_hexdec(const dos_unit_t* unit, uint8_t value, uint8_t out[3]);

/** Convert packed BCD byte `bcd` into two ASCII digits (`BCDDEC`). */
void dos_bcddec(uint8_t bcd, uint8_t out[2]);

/** Format `00, OK,00,00` into `ERRBUF` (`OKERR`). */
void dos_okerr(dos_unit_t* unit);

/** Zero `track` and `sector`, then format `bcd_code` into `ERRBUF` (`ERRTS0`). */
void dos_errts0(dos_unit_t* unit, uint8_t bcd_code);

/** Format status `bcd_code` with current `track`, `sector`, and (on DOS 2.7) `drvnum` into `ERRBUF` (`ERRMSG`). */
void dos_errmsg(dos_unit_t* unit, uint8_t bcd_code);

/* --- dos_fndrel.c --- */

/** Compute side-sector (`SSNUM`, `SSIND`, `GRPNUM`) and data-byte (`RELPTR`) coordinates (`FNDREL`). */
void dos_fndrel(dos_unit_t* unit);

/* --- dos_frets.c --- */

/** Mark `(unit->track, unit->sector)` free in BAM if currently allocated (`FRETS`). */
void dos_frets(dos_ctx_t* ctx);

/** Mark `(unit->track, unit->sector)` used in BAM if currently free (`USEDTS`). */
void dos_usedts(dos_ctx_t* ctx);

/** Test whether `(unit->track, unit->sector)` is free (`return != 0`) in BAM (`FREUSE`). */
uint8_t dos_freuse(dos_ctx_t* ctx, uint8_t* entry_off_out, uint8_t* byte_off_out, uint8_t* bit_mask_out);

/** Ensure the BAM sector covering `unit->track` is resident at `BMPNT` and return its track-entry offset (`SETMAP`). */
uint8_t dos_setmap(dos_ctx_t* ctx);

/** Set `unit->jobnum = DOS_BAM0_BUF + unit->drvnum` (`SETBJ`). */
void dos_setbj(dos_unit_t* unit);

/** Compute byte offset `Y` of `track`'s entry within the current BAM page (`MBAM`). */
uint8_t dos_mbam(dos_ctx_t* ctx, uint8_t track, bool* overflow);

/** Zero all 256 bytes of the page pointed to by `BMPNT` (`CLRBAM`). */
void dos_clrbam(dos_unit_t* unit);

/** Flush dirty BAM and read directory header `(DIRTRK, 0)` into `drvnum`'s BAM buffer (`RDDIR`). */
void dos_rddir(dos_ctx_t* ctx);

/* --- dos_getact.c --- */

/** Return active buffer (`0..14`) for `unit->lindx`, or `>= 0x80` if unassigned (`GETACT`). */
uint8_t dos_getact(const dos_unit_t* unit);

/** Return active buffer (`0..14`), update `lbused`, and report unassigned/dirty flags (`GAFLGS`). */
uint8_t dos_gaflgs(dos_unit_t* unit, bool* unassigned, bool* dirty);

/* --- dos_idle.c --- */

/** Synchronize slot `drv` mount/WP state (`++epoch` on change; latch `WPSW` on DOS 2.7), returning true on change. */
bool dos_sync_wpsw(dos_unit_t* unit, const dos_media_bank_t* media, unsigned int unit_index, uint8_t drv);

/** Synchronize `WPSW` across both slots of `unit` and run idle `CLDCHN` when in the foreground idle loop. */
void dos_sync_wpsw_unit(dos_unit_t* unit, const dos_media_bank_t* media);

/** Synchronize host media `WPSW` latches and run DOS 2.7 `CLDCHN` on a new media transition. */
void dos_poll_wpsw(dos_unit_t* unit, dos_media_bank_t* media);

/** Execute foreground `IDLE`/`VIDLE` step (`CMDWAT` -> `PARSXQ`, then `IDLE2`/`IDL1` housekeeping). */
void dos_idle_step(dos_unit_t* unit, dos_media_bank_t* media);

/** Run `IDLE2..FILO4` (4040) / `IDL1..IDL9` (DOS 2.7) open-channel scan and `WPSW` cleanup (`IDLE`). */
void dos_idle_housekeeping(dos_unit_t* const unit, const dos_media_bank_t* const media, const unsigned int unit_index);

/* --- dos_ieee.c --- */

/** Apply DOS 2.7 `ATNIRQ` `CMDNUM = $FF` reset at an ATN boundary. */
void dos_atn_begin(dos_unit_t* unit);

/** Decode one IEEE-488 ATN command byte (`UNLISTEN`, `UNTALK`, `LISTEN`, `TALK`, `SECOND`/`OPEN`/`CLOSE`). */
bool dos_ieee_atn_byte(dos_unit_t* unit, dos_media_bank_t* media, uint8_t atn_cmd);

/* --- dos_jobs.c --- */

/** Combine `cmd` with `lstjob[job] & 1` and invoke `SETJOB` (`SETLJB`). */
void dos_setljb(dos_ctx_t* ctx, uint8_t cmd, uint8_t job);

/** Validate `(track, sector)` and BAM version (on `WRITE`), then execute `cmd` on buffer `job` (`SETJOB`). */
void dos_setjob(dos_ctx_t* ctx, uint8_t cmd, uint8_t job);

/** Copy `HDRS[jobnum]` track and sector into `unit->track` and `unit->sector` (`HED2TS`). */
void dos_hed2ts(dos_unit_t* unit);

/** Validate `(unit->track, unit->sector)` against disk geometry, unwinding with `66` on failure (`TSCHK`). */
void dos_tschk(dos_ctx_t* ctx);

/** Execute `READ | drvnum` on `unit->jobnum` (`DOREAD`). */
uint8_t dos_doread(dos_ctx_t* ctx);

/** Execute `WRITE | drvnum` on `unit->jobnum` (`DOWRIT`). */
uint8_t dos_dowrit(dos_ctx_t* ctx);

/** Execute `cmd | drvnum` on `unit->jobnum` (`DOJOB`). */
uint8_t dos_dojob(dos_ctx_t* ctx, uint8_t cmd);

/** Queue `cmd` on `job` via `SETJOB` and immediately await completion via `WATJOB` (`DOIT`). */
uint8_t dos_doit(dos_ctx_t* ctx, uint8_t cmd, uint8_t job);

/** Inspect `JOBS[job]`, returning the status byte (when `jobrtn` bit 7 is set) or unwinding via `ERROR` (`WATJOB`). */
uint8_t dos_watjob(dos_ctx_t* ctx, uint8_t job);

/** Populate `HDRS` of `LINDX`'s active buffer with `dskid[drvnum]`, `track`, and `sector` (`SETHDR`). */
void dos_sethdr(dos_unit_t* unit);

/** Populate `HDRS[buf]` with `dskid[drvnum]`, `unit->track`, and `unit->sector` (`SETH`/`JSETH`). */
void dos_seth(dos_unit_t* unit, uint8_t buf);

/* --- dos_lookup.c --- */

/** Compute optimal drive search mask (`SCHTBL`) and auto-initialize addressed drives (`OPTSCH`). */
void dos_optsch(dos_ctx_t* ctx);

/** Shared inner engine for synchronous and sliced `LOOKUP` (`LK05..LK30`). */
dos_dir_result_t dos_lookup_run(dos_ctx_t* const ctx, dos_dir_result_t cur, const bool sliceable);

/** Look up all filenames in `FILTBL[0..f2cnt)` across configured drives (`LOOKUP`). */
void dos_lookup(dos_ctx_t* ctx);

/** Re-enter multi-match file scan at saved `(DIRSEC, INDEX)` (`FFRE`). */
void dos_ffre(dos_ctx_t* ctx);

/** Start multi-match file scan across drives (`FFST`). */
void dos_ffst(dos_ctx_t* ctx);

/** Shared `FF10..FF40` engine for synchronous and sliced `FFST`, `FFRE`, and `FNDFIL`. */
dos_dir_result_t dos_fndfil_run(dos_ctx_t* const ctx, dos_dir_result_t cur, const bool sliceable);

/** Advance continuous file scan on open `IRSA` channel (`FNDFIL`). */
void dos_fndfil(dos_ctx_t* ctx);

/** Compare current 30-byte directory entry at `DIRBUF` against stream patterns (`COMPAR`). */
void dos_compar(dos_unit_t* unit);

/** Scan `FILTRK`/`PATTYP` from `F2CNT - 1` down to `0` for unresolved/wildcard entries (`CMPCHK`). */
bool dos_cmpchk(dos_unit_t* unit);

/** Continue `CMPCHK` downward from current `F2PTR` (`CC10`). */
bool dos_cc10(dos_unit_t* unit);

/** Open `(DIRTRK, 1)` on `IRSA` and run `search_step` (`SRCHST`). */
dos_dir_result_t dos_srchst_internal(dos_ctx_t* const ctx, const bool sliceable);

/** Start directory scan on `DIRTRK/1`, returning true when a matching valid or deleted slot is found (`SRCHST`). */
bool dos_srchst(dos_ctx_t* ctx);

/** Re-open `(DIRTRK, DIRSEC)` at `INDEX` and advance (`SRRE`). */
dos_dir_result_t dos_srre_internal(dos_ctx_t* const ctx, const bool sliceable);

/** Re-enter directory scan at `(DIRTRK, DIRSEC)` offset `INDEX` (`SRRE`). */
bool dos_srre(dos_ctx_t* ctx);

/** Advance from current entry on open `IRSA` (`SEARCH`). */
dos_dir_result_t dos_search_internal(dos_ctx_t* const ctx, const bool sliceable);

/** Advance directory scan by 32 bytes (or `NXTBUF`), returning true when an entry is found (`SEARCH`). */
bool dos_search(dos_ctx_t* ctx);

/** Run auto-initialization on `unit->drvnum` (`AUTOIT` on 4040, `AUTOI` returning `NODRV` on DOS 2.7). */
uint8_t dos_autoi(dos_ctx_t* ctx);

/* --- dos_lstdir.c --- */

/** Start BASIC `$` directory stream on `SA 0` (`STDIR`). */
void dos_stdir(dos_ctx_t* ctx);

/** Advance BASIC `$` directory stream by one byte (`GETDIR`). */
uint8_t dos_getdir(dos_ctx_t* ctx);

/* --- dos_map.c --- */

/** Build a fresh all-free BAM in memory (and write DOS 2.7 BAM sectors unless `CMDNUM == VAL`) (`NEWMAP`). */
void dos_newmap(dos_ctx_t* ctx);

/** Entry into `NEWMAP` used by DOS 2.7 `VALIDATE` after `VSETB` (`NEWMPV`). */
void dos_newmpv(dos_ctx_t* ctx);

/** Write BAM for the drive of `LINDX`'s active buffer (`MAPOUT`). */
void dos_mapout(dos_ctx_t* ctx);

/** Write BAM for explicit `drive` (`0` or `1`, `MO10`). */
void dos_mo10(dos_ctx_t* ctx, uint8_t drive);

/** Validate and flush `drvnum`'s cached BAM sector if `MDIRTY[drvnum]` is set (`SCRBAM`). */
void dos_scrbam(dos_ctx_t* ctx);

/** Store `drvnum`'s free-block count into `unit->nbtemp` (`NUMFRE`). */
void dos_numfre(dos_ctx_t* ctx);

/* --- dos_new.c --- */

/** Execute `N` (`NEW`) command (`NEW`). */
void dos_new(dos_ctx_t* ctx);

/** Execute `NEW` BAM and directory initialization synchronously (`new:N110..N160`). */
void dos_new_metadata(dos_ctx_t* const ctx);

/* --- dos_newss.c --- */

/** Allocate and link a new side sector (and update prior SS / 8250 SSS tables) (`newss:NEWSS`). */
void dos_newss(dos_ctx_t* const ctx);

/* --- dos_nulbuf.c --- */

/** Zero payload bytes `2..255` and initialize `$FF` empty-record markers (`NULBUF`, stalling when `RS == 0`). */
void dos_nulbuf(dos_ctx_t* ctx);

/** Add `RS[lindx]` to `NR[lindx]`, skipping 2 link bytes on buffer wrap (`nulbuf:ADDNR`). */
uint8_t dos_addnr(const dos_unit_t* const unit, bool* const carry_out, bool* const z_out);

/* --- dos_opchnl.c --- */

/** Open a 2-buffer read channel on `unit->sa` at `(unit->track, unit->sector)` (`OPNRCH`). */
void dos_opnrch(dos_ctx_t* ctx);

/** Complete `REL` tail of `OPNRCH` (`OR20..OROW`). */
void dos_opnrch_rel(dos_ctx_t* ctx);

/** Initialize `LSTJOB`, `JOBS`, `BUFTAB = 2`, `NBKL/NBKH = 0`, and `LSTCHR = 0` on `BUF0`/`BUF1` (`INTPNT`). */
void dos_intpnt(dos_unit_t* unit);

/** Allocate initial sector and open a 2-buffer write channel on `unit->sa` (`OPNWCH`). */
void dos_opnwch(dos_ctx_t* ctx);

/** Complete `REL` tail of `OPNWCH` (`OW10..OWBREL..OROW`, including 4040r2 `MAPOUT` overlay). */
void dos_opnwch_rel(dos_ctx_t* ctx);

/** Append `byte` to `SS[lindx]` at `BUFTAB[ss]++` (`PUTSS`). */
void dos_putss(dos_unit_t* const unit, const uint8_t byte);

/* --- dos_open.c --- */

/** Execute IEEE `OPEN` on `unit->sa` using `CMDBUF` (`OPEN`). */
void dos_rom_open(dos_ctx_t* ctx);

/** Resume `OPEN` after a sliced `FFST` directory scan finishes (`open:OP40..`). */
void dos_open_after_ffst(dos_ctx_t* ctx);

/** Open matched directory entry `F2PTR` for reading (`OPREAD`). */
void dos_opread(dos_ctx_t* ctx);

/** Open new file for writing and publish its initial directory entry (`OPWRIT`). */
void dos_opwrit(dos_ctx_t* ctx);

/** Record last program coordinates on `SA < 2` and finish via `ENDCMD` (`OPFIN`). */
void dos_opfin(dos_ctx_t* const ctx);

/** Start `APPEND` walk on `unit->lindx`/`unit->sa`, returning `true` if sliced across `dos_work_slice` (`APPEND`). */
bool dos_append_start(dos_ctx_t* ctx, bool from_concat);

/** Continue a sliced `APPEND` walk in `dos_work_slice` (`APPEND`). */
void dos_append_work(dos_ctx_t* ctx);

/** Parse and start BASIC `$` directory listing (`LOADIR`). */
void dos_loadir(dos_ctx_t* ctx);

/** Resume `LOADIR` after a sliced `FFST` directory scan finishes (`open:LD20..`). */
void dos_loadir_after_ffst(dos_ctx_t* ctx);

/* --- dos_parsex.c --- */

/** Parse and execute the command or `OPEN` pending in `CMDBUF` (`PARSXQ`). */
void dos_parsxq(dos_ctx_t* ctx);

/** Complete a command, reporting `ERWORD` if nonzero or `00, OK` and clearing `CMDBUF`/`FREICH` (`ENDCMD`). */
void dos_endcmd(dos_ctx_t* ctx);

/** Complete `SCRATCH` with `bcd_code = 0x01`, `track = scratched_count`, `sector = 0` (`SCREND`). */
void dos_scrend(dos_unit_t* unit, uint8_t bcd_code);

/** Clear `CMDBUF[0..57]` (58 bytes), preserving byte 58 (`CLRCB`). */
void dos_clrcb(dos_unit_t* unit);

/** Unwind to idle with `bcd_code` at `track = 0, sector = 0` (`CMDERR`). */
_Noreturn void dos_cmderr(dos_ctx_t* ctx, uint8_t bcd_code);

/** Parse optional `:` and drive number for single-drive commands (`SIMPRS`). */
void dos_simprs(dos_unit_t* unit);

/** Scan `CMDBUF` from index `0` for `':'` (`PRSCLN`). */
uint8_t dos_prscln(dos_unit_t* unit, uint8_t* x_out);

/** Parse two-stream command syntax, build `IMAGE`, and check against `STRUCT[cmdnum]` (`TAGCMD`). */
void dos_tagcmd(dos_ctx_t* ctx);

/** Shared `TC30` `DEY / DEY / STY FILTBL` entry into `TC35` (`parsex:TC30`). */
void dos_tc30(dos_ctx_t* ctx, uint8_t x, uint8_t y_after_colon);

/** Shared `TC35` two-stream `'='` + `$8D` parser and `STRUCT[cmdnum]` validator (`parsex:TC35`). */
void dos_tc35(dos_ctx_t* ctx, uint8_t x, uint8_t y);

/** Scan `CMDBUF[y..cmdsiz)` for delimiter `stop_char`, recording `,` splits and `*`/`?` pattern flags (`PARSE`). */
uint8_t dos_parse(dos_unit_t* unit, uint8_t stop_char, uint8_t* x_inout, uint8_t y_start);

/** Compute `CMDSIZ` (trimming trailing `CR`/`CR+X` for `len >= 2`), enforce `<= 58`, and reset parser tables
 * (`CMDSET`). */
void dos_cmdset(dos_ctx_t* ctx);

/** Clear parser/lookup tables without re-measuring `CMDBUF` (`CMDRST`). */
void dos_cmdrst(dos_unit_t* unit);

/* --- dos_ramvar.c --- */

/** Return mutable pointer to the 27-byte `NAMBUF` workspace (`$41B4` on 4040, `$43B8` on DOS 2.7). */
uint8_t* dos_nambuf(dos_unit_t* unit);

/* --- dos_record.c --- */

/** Execute channel-15 binary `P` (`RECORD`) positioning command (`RECORD`). */
void dos_record(dos_ctx_t* ctx);

/** Position active/alternate data buffers, `BUFTAB`, `NR`, `LSTCHR`, and `CHNDAT` for current record (`POSITN`). */
void dos_positn(dos_ctx_t* ctx);

/** Ensure the data block referenced by `DIRBUF` is active and its forward link is prefetched (`POSBUF`). */
void dos_posbuf(dos_ctx_t* ctx);

/* --- dos_rel1.c --- */

/** Advance to the next sequential record on `LINDX` (`rel1:NXTREC`). */
void dos_nxtrec(dos_ctx_t* const ctx);

/** Shared record-end handler `NXOUT` (`rel1:NXOUT`) used by both `NXTREC` and `POSITN`. */
void dos_nxout(dos_ctx_t* const ctx, const uint8_t next_nr, const bool crosses);

/** Advance active REL data buffer across its forward link, flushing dirty data (`rel1:NRBUF`). */
void dos_nrbuf(dos_ctx_t* const ctx);

/* --- dos_rel2.c --- */

/** Write `unit->data` (and handle `EOI` padding / `ADDREL` extension) on a REL channel (`WRTREL`). */
void dos_wrtrel(dos_ctx_t* ctx);

/** Complete `WRTREL` `WR10..WR40` byte store and optional `EOI` completion. */
void dos_wrtrel_wr10(dos_ctx_t* const ctx);

/** Mark `LINDX`'s active buffer slot (`BUF0` or `BUF1`) dirty with bit 6 (`SDIRTY`). */
void dos_sdirty(dos_unit_t* unit);

/** Clear bit 6 (dirty) on `LINDX`'s active buffer slot (`CDIRTY`). */
void dos_cdirty(dos_unit_t* unit);

/* --- dos_rel3.c --- */

/** Advance REL talker by one byte or across record/buffer boundaries (`RDREL`). */
void dos_rdrel(dos_ctx_t* ctx);

/** Latch byte at `BUFTAB[active]` into `CHNDAT`/`CHNRDY` (`rel3:RD15..RD30`). */
void dos_rd15(dos_unit_t* const unit);

/** Advance to next record via `NXTREC` and latch `CHNDAT`/`CHNRDY` (`RD40`). */
void dos_rd40(dos_ctx_t* ctx);

/** Latch `CR` with `RNDEOI` and unwind with `50, RECORD NOT PRESENT` (`RD05`). */
_Noreturn void dos_rd05(dos_ctx_t* ctx);

/* --- dos_rel4.c --- */

/** Compute `LSTCHR[lindx]` for the current REL record (`rel4:SETLST`). */
void dos_setlst(dos_ctx_t* const ctx);

/* --- dos_rename.c --- */

/** Resume named/concat `COPY` after `LOOKUP` completes (`rename:COPY`). */
void dos_copy_named_after_lookup(dos_ctx_t* const ctx);

/** Execute named/concat `COPY` (`rename:COPY`). */
void dos_copy_named(dos_ctx_t* const ctx);

/** Start `COPY` / `CPYDTD` byte transfer after `ADDFIL` completes. */
void dos_copy_after_addfil(dos_ctx_t* ctx, bool is_cpydtd, const uint8_t saved_cpydtd[8]);

/** Advance active `COPY` or `CPYDTD` byte-transfer loop (`rename:CY10..CY30`, `copyall:EXLP0..EXLP2`). */
void dos_copy_work(dos_ctx_t* const ctx);

/** Read one byte from `IRSA` (`17`) via `GCBYTE` (`GIBYTE`). */
uint8_t dos_gibyte(dos_ctx_t* ctx);

/** Read one byte on current `SA` via `GBYTE`, updating `DATA`, `EOIFLG`, and `LRF` (`GCBYTE`). */
uint8_t dos_gcbyte(dos_ctx_t* ctx);

/** Pre-extend destination `IWSA` `REL` file to source `IRSA` `SSEND` during DOS 2.7 `COPY`, returning true if sliced
 * (`CYEXT`). */
bool dos_cyext(dos_ctx_t* ctx);

/** Complete `RENAME` after `LOOKUP` resolves source and target slots (`RENAME`). */
void dos_rename_after_lookup(dos_ctx_t* const ctx);

/** Execute `R` (`RENAME`) command (`RENAME`). */
void dos_rename(dos_ctx_t* ctx);

/** Verify source files exist and destination files `0..f1cnt-1` do not exist (`CHKIO`). */
void dos_chkio(dos_ctx_t* const ctx);

/* --- dos_romtbl.c --- */

/** 4040 command initial table (`DOS_4040/romtbl:CMDTBL`, `PCMD = 8`). */
extern const uint8_t dos_cmdtbl_4040[11];

/** DOS 2.7 command initial table (`DOS_8250/romtbl:CMDTBL`, `PCMD = 9`). */
extern const uint8_t dos_cmdtbl_8250[12];

/** Command structure masks (`STRUCT-1..LDCMD` in `DOS_4040/romtbl` and `DOS_8250/romtbl`). */
extern const uint8_t dos_struct_masks[5];

/** Mode letters recognized by `CKTM` (`MODLST`: `R, W, A, M`). */
extern const uint8_t dos_modlst[4];

/** File-type letters recognized by `CKTM` (`TPLST`: `D, S, P, U, L`). */
extern const uint8_t dos_tplst[5];

/** Contiguous `TYPLST..TP2LST..IPBM` bytes on 4040 (`DOS_4040/romtbl`) for exact 4-bit `GETNAM` lookups. */
extern const uint8_t dos_getnam_type_rom_4040[26];

/** Contiguous `TYPLST..TP2LST..NTRK40` bytes on DOS 2.7 (`DOS_8250/romtbl`) for exact 4-bit `GETNAM` lookups. */
extern const uint8_t dos_getnam_type_rom_8250[26];

/** File-type letters recognized by `FS1SET` (`TYPLST`: `D, S, P, U, R`). */
extern const uint8_t dos_typlst[5];

/** 8050/8250 two-sided descending track-zone boundaries (`DOS_8250/romtbl:NTRK80`). */
extern const uint8_t dos_ntrk_8050[8];

/** 8050/8250 sectors-per-zone table (`DOS_8250/romtbl:NSEC80`). */
extern const uint8_t dos_nsec_8050[4];

/** 8050 single-sided BAM and initial directory track table (`DOS_8250/romtbl:BMT80S`). */
extern const uint8_t dos_bmt_80s[3];

/** 8050 single-sided BAM and initial directory sector table (`DOS_8250/romtbl:BMS80S`). */
extern const uint8_t dos_bms_80s[3];

/** 8250 double-sided BAM and initial directory track table (`DOS_8250/romtbl:BMT80D`). */
extern const uint8_t dos_bmt_80d[5];

/** 8250 double-sided BAM and initial directory sector table (`DOS_8250/romtbl:BMS80D`). */
extern const uint8_t dos_bms_80d[5];

/** 4040 sectors-per-zone table (`DOS_4040/romtbl:SECTRK`). */
extern const uint8_t dos_nsec_4040[4];

/* --- dos_schedule.c --- */

/** Advance active command bulk continuation (`FORMAT`, `DUPLICATE`, `COPY`, `CHAIN`) by one slice. */
void dos_commands_work(dos_ctx_t* ctx);

/** Resume a command tail after its sliced directory scan (`DOS_BULK_GROW_OR_SCAN`) completes. */
void dos_commands_after_scan(dos_ctx_t* ctx, dos_scan_phase_t phase, dos_dir_result_t scan_res);

/** Resume `COPY` / `CPYDTD` byte transfer after a sliced `CYEXT` or `PIBYTE` `ADDREL` finishes. */
void dos_copy_resume_after_rel(dos_ctx_t* ctx, bool from_cyext, bool at_eof);

/** Start sliced `SRCHST` scan, yielding `true` into `DOS_BULK_GROW_OR_SCAN` if budget is reached. */
bool dos_srchst_sliced(dos_ctx_t* ctx, dos_scan_phase_t phase, bool* found_out);

/** Start sliced `SRRE` scan, yielding `true` into `DOS_BULK_GROW_OR_SCAN` if budget is reached. */
bool dos_srre_sliced(dos_ctx_t* ctx, dos_scan_phase_t phase, bool* found_out);

/** Start sliced `SEARCH` scan on open `IRSA`, yielding `true` into `DOS_BULK_GROW_OR_SCAN` if budget is reached. */
bool dos_search_sliced(dos_ctx_t* ctx, dos_scan_phase_t phase, bool* found_out);

/** Start sliced `LOOKUP` across drives, yielding `true` into `DOS_BULK_GROW_OR_SCAN` if budget is reached. */
bool dos_lookup_sliced(dos_ctx_t* ctx, dos_scan_phase_t phase);

/** Start sliced `FFST` across drives, yielding `true` into `DOS_BULK_GROW_OR_SCAN` if budget is reached. */
bool dos_ffst_sliced(dos_ctx_t* ctx, dos_scan_phase_t phase);

/** Start sliced `FFRE` across drives, yielding `true` into `DOS_BULK_GROW_OR_SCAN` if budget is reached. */
bool dos_ffre_sliced(dos_ctx_t* ctx, dos_scan_phase_t phase);

/** Advance an active sliced `LOOKUP` / `FFST` / `FFRE` / `SRCHST` / `SRRE` by up to `DOS_SLICE_SECTORS`. */
dos_dir_result_t dos_scan_step(dos_ctx_t* ctx);

/** Resume a sliced `@:` `CLSDIR` `DELFIL` initiated from `CLOSE` or `CLSALL` (`DOS_BULK_CHAIN`). */
void dos_resume_close_delfil(dos_ctx_t* const ctx);

/** Advance one bounded `<= DOS_SLICE_SECTORS` cooperative work slice on `unit`. */
void dos_work_slice(dos_unit_t* unit, dos_media_bank_t* media, unsigned int unit_index);

/** Save active `COPY`/`CPYDTD` state into `bulk.u.scan` when `ADDREL` yields across slices. */
void dos_park_addrel(dos_unit_t* const unit, const dos_rel_caller_t caller, const bool one_more, const bool finish_tail,
                     const uint8_t saved_sa, const uint8_t saved_data, const uint8_t saved_eoiflg);

/** Advance a sliced `ADDREL` / `CYEXT` extension by up to `DOS_SLICE_SECTORS` sector I/Os. */
void dos_addrel_work(dos_ctx_t* ctx);

/** Mark `unit->stalled = true`, clear `unit->bulk`, and unwind to idle without altering `ERRBUF`. */
_Noreturn void dos_stall(dos_ctx_t* ctx);

/* --- dos_scrtch.c --- */

/** Continue `SCRATCH` loop from `SC17` (`resume_sc17`), `SC20` (`resume_sc20`), or `SC15` (`SCRTCH`). */
void dos_scratch_loop(dos_ctx_t* const ctx, bool resume_sc17, bool resume_sc20);

/** Execute `S` (`SCRATCH`) command (`SCRTCH`). */
void dos_scrtch(dos_ctx_t* ctx);

/** Resume a sliced `DELFIL` chain walk, returning `true` if still pending (`DELFIL`). */
bool dos_delfil_step(dos_ctx_t* ctx);

/** Free sector chain starting at `(unit->track, unit->sector)`, yielding `true` if sliced (`DELFIL`). */
bool dos_delfil_start(dos_ctx_t* ctx, uint8_t resume_phase);

/** Mark directory entry at `DIRBUF` deleted (`0`) and write sector (`DELDIR`). */
void dos_deldir(dos_ctx_t* ctx);

/* --- dos_setdrv.c --- */

/** Collapse stream counts to `1` and resolve drive prefix on `FILTBL[0]` (`ONEDRV`). */
void dos_onedrv(dos_unit_t* unit);

/** Resolve drive prefixes for `FILTBL[0..f2cnt)` into `FILDAT` (4040) or `FILDRV` (DOS 2.7) (`ALLDRS`). */
void dos_alldrs(dos_unit_t* unit);

/** Parse drive prefix at `CMDBUF[idx]` (`X:` before `:`), returning advanced index and drive/default byte (`SETDRV`).
 */
uint8_t dos_setdrv(dos_unit_t* unit, uint8_t idx, uint8_t* drive_inout);

/** Parse drive `'0'`/`'1'` at `FILTBL[0]` or `CMDSIZ - 1`, setting `IMAGE = $FF` when defaulted (`SETANY`). */
void dos_setany(dos_unit_t* unit);

/** Toggle `unit->drvnum` between `0` and `1` (`TOGDRV`). */
void dos_togdrv(dos_unit_t* unit);

/** Extract optional `,D/S/P/U/R` type filter from trailing `FILTBL` slot into `TYPFLG` (`FS1SET`). */
void dos_fs1set(dos_unit_t* unit);

/** Return `0` for `'0'`, `1` for `'1'`, or `(ch | 0x80) & 0x81` otherwise (`TST0V1`). */
uint8_t dos_tst0v1(uint8_t ch);

/* --- dos_ssend.c --- */

/** Position `SS[lindx]` to the last side sector and final data-block pointer (`SSEND`). */
void dos_ssend(dos_ctx_t* ctx);

/* --- dos_sstest.c --- */

/** Test residence and range of `(GRPNUM, SSNUM, SSIND)` in `SS[lindx]` (`sstest:SSTEST`). */
rel_sstest_t dos_sstest(dos_ctx_t* const ctx);

/* --- dos_ssutil.c --- */

/** Copy `count` bytes from `src_buf[0..]` to `dst_buf[0..]`, updating `T1` (`ssutil:B0TOB0`). */
void dos_b0tob0(dos_unit_t* const unit, const uint8_t count, const uint8_t src_buf, const uint8_t dst_buf);

/** Zero all 256 bytes of `buf`, updating `T1` (`ssutil:CLRBUF`). */
void dos_clrbuf(dos_unit_t* const unit, const uint8_t buf);

/** Point `DIRBUF` at `SS[lindx]` byte `0` and return its side-sector number at byte `2` (`SSSET`). */
uint8_t dos_ssset(dos_unit_t* const unit);

/** Return the buffer slot (`0..14`) assigned to `SS[lindx]`. */
uint8_t dos_ss_slot(const dos_unit_t* const unit);

/** Point `DIRBUF` at offset `low` in `SS[lindx]` (`SSDIR`). */
void dos_ssdir(dos_unit_t* const unit, const uint8_t low);

/** Set both `DIRBUF` and `BUFTAB[SS[lindx]]` to offset `low` (`SETSSP`). */
void dos_setssp(dos_unit_t* const unit, const uint8_t low);

/** Position `SS[lindx]` to `(GRPNUM, SSNUM, SSIND)` or `SSEND`, returning true (`V = 1`) when out of range (`SSPOS`).
 */
bool dos_sspos(dos_ctx_t* ctx);

/** Read the block pointed to by `(DIRBUF),Y` into `buf` (`ssutil:IBRD`). */
void dos_ibrd(dos_ctx_t* const ctx, const uint8_t buf, const uint8_t y_off);

/** Sync `DIRBUF` with `BUFTAB[SS[lindx]]` and return its low-byte pointer (`GSSPNT`). */
uint8_t dos_gsspn(dos_unit_t* const unit);

/** Compute small-REL block count (`ssutil:SSCALC`), updating `unit->t1`. */
uint16_t dos_sscalc(dos_unit_t* unit, uint8_t x_sides, uint8_t t3, uint8_t t4);

/** Compute 24-bit 8250 big-REL block count (`DOS_8250/ssutil:SSSCAL`). */
uint32_t dos_ssscal(uint8_t r3_groups, uint8_t t4_sides, uint8_t t3_indices);

/* --- dos_system.c --- */

/** Return true when `unit` uses 8250 super-side-sector addressing (`system:BIGREL`). */
bool dos_bigrel(const dos_unit_t* const unit);

/** Read or write the 8250 super side sector in `SS[lindx]` (`system:RDSSSA` / `WRTSSS`). */
void dos_sss_io(dos_ctx_t* const ctx, const uint8_t job_op);

/** Locate and read side sector 0 of the last populated 8250 group (`system:RDLG`). */
void dos_rdlg(dos_ctx_t* const ctx);

/** Ensure group `grp` is resident in `SS[lindx]` on 8250, returning `0` if present (`RDSS1`). */
uint8_t dos_rdss1(dos_ctx_t* const ctx, const uint8_t grp);

/** Point `DIRBUF` at the super-side-sector group table (`offset 3`) and load `grp` (`RDSS1D`). */
uint8_t dos_rdss1d(dos_ctx_t* const ctx, const uint8_t grp);

/* --- dos_trnsfr.c --- */

/** Copy filename at `CMDBUF[start]` into `buf` and pad with `$A0` up to `pad_len` bytes (`TRNAME`). */
void dos_trname(dos_unit_t* unit, uint8_t pad_len, uint8_t start, uint8_t buf);

/** Copy `CMDBUF[start..limit)` (always at least 1 byte) into `buf` starting at `buftab[buf]` (`TRCMBF`). */
uint8_t dos_trcmbf(dos_unit_t* unit, uint8_t start, uint8_t buf);

/** Measure filename at `CMDBUF[start]` up to `,`, `=`, 16 chars, or `CMDSIZ`, setting `STRSIZ` and `LIMIT` (`FNDLMT`).
 */
void dos_fndlmt(dos_unit_t* unit, uint8_t start);

/** Format next directory entry or `BLOCKS FREE.` into `NAMBUF`, returning true when more rows remain (`GETNAM`). */
bool dos_getnam(dos_ctx_t* ctx);

/** Format disk header line into `NAMBUF` (`NEWDIR`). */
void dos_newdir(dos_ctx_t* ctx);

/* --- dos_tst2.c --- */

/** Toggle active flags on `BUF0[lindx]`/`BUF1[lindx]` and `WATJOB` the newly active buffer (`DBLBUF`). */
void dos_dblbuf(dos_ctx_t* ctx);

/** Write `unit->data` with `unit->eoiflg` to `IWSA` (`18`) (`PIBYTE`). */
void dos_pibyte(dos_ctx_t* ctx);

/** Store `unit->data` into `ORGSA`'s command, sequential, direct, or REL channel (`PUT`). */
void dos_put(dos_ctx_t* ctx);

/** Store `byte` at `BUFTAB[active]++`, setting `*at_end` when the incremented pointer wraps to `0` (`PUTBYT`). */
void dos_putbyt(dos_ctx_t* ctx, uint8_t byte, bool* at_end);

/** Execute `I` (`INITIALIZE`) command (`INTDRV`). */
void dos_intdrv(dos_ctx_t* ctx);

/** Issue `SEEK` on `(DIRTRK, 0)` for `INITSU` (4040) or `ITRIAL` (DOS 2.7). */
uint8_t dos_seek_dir_header(dos_ctx_t* const ctx);

/** Initialize `unit->drvnum`: close drive channels, `SEEK` header ID, read BAM, and count free blocks (`INITDR`). */
void dos_initdr(dos_ctx_t* ctx);

/** Recompute `ndb[drvnum]` free-block total across all non-directory tracks on DOS 2.7 (`NF05`). */
void dos_nf05(dos_ctx_t* ctx);

/** Read initial data sector into active buffer and prefetch the next linked sector into alternate buffer (`STRDBL`). */
void dos_strdbl(dos_ctx_t* ctx);

/** Queue an asynchronous `READ` on `LINDX`'s active buffer, zero `BUFTAB`, and increment `NBKL/NBKH` for sequential
 * files (`RDBUF` -> `STRTIT`). */
void dos_rdbuf(dos_ctx_t* ctx);

/** Queue a `WRITE` on `LINDX`'s active buffer, zero `BUFTAB`, and increment `NBKL/NBKH` for sequential files
 * (`WRTBUF` -> `STRTIT`). */
void dos_wrtbuf(dos_ctx_t* ctx);

/** Resolve readable `LINDX` for `unit->sa` (`SA 15 -> ERRSA`), returning true on success (`FNDRCH`). */
bool dos_fndrch(dos_unit_t* unit);

/** Resolve writable `LINDX` for `unit->sa`, returning true on success (`FNDWCH`). */
bool dos_fndwch(dos_unit_t* unit);

/** Return `(FILTYP[lindx] >> 1) & 7` (`TYPFIL`). */
uint8_t dos_typfil(const dos_unit_t* unit);

/** Read one byte from `BUFTAB[active]++`, wrapping to `0` (`*at_end = true`) on `LSTCHR` match or `255` (`GETBYT`). */
uint8_t dos_getbyt(dos_unit_t* unit, bool* at_end);

/** Read one sequential byte, setting `EOIOUT` at `LSTCHR` or advancing across double-buffered sectors (`RDBYT`). */
uint8_t dos_rdbyt(dos_ctx_t* ctx);

/** Write one sequential byte, allocating and queuing sector writes at buffer wrap (`WRTBYT`). */
void dos_wrtbyt(dos_ctx_t* ctx, uint8_t byte);

/** Allocate next linked sector, write current active buffer, and switch to alternate at offset `2` (`WRT0`). */
void dos_wrt0(dos_ctx_t* ctx);

/** Advance low-byte pointer of `LINDX`'s active buffer and `DIRBUF` by `delta` (`INCPTR`). */
void dos_incptr(dos_unit_t* unit, uint8_t delta);

/** Update `unit->drvnum` from `LSTJOB` of `LINDX`'s active buffer (`SETDRN`). */
void dos_setdrn(dos_unit_t* const unit);

/* --- dos_tst3.c --- */

/** Allocate a write channel with `buf_count` buffers on `unit->sa` (`GETWCH`). */
void dos_getwch(dos_ctx_t* ctx, uint8_t buf_count);

/** Allocate a read channel with `buf_count` buffers on `unit->sa` (`GETRCH`). */
void dos_getrch(dos_ctx_t* ctx, uint8_t buf_count);

/** Release channel and buffers bound to `unit->sa` unless `sa == 15` (`FRECHN`). */
void dos_frechn(dos_unit_t* unit);

/** Release `BUF0[lindx]`, `BUF1[lindx]`, and `SS[lindx]` back to `BUFUSE` (`RELBUF`). */
void dos_relbuf(dos_unit_t* unit);

/** Allocate one free buffer (`0..11`) from `BUFUSE`, or return `0xFF` when none is free (`GETBUF`). */
uint8_t dos_getbuf(dos_unit_t* unit);

/** Mark buffer `buf & 0x0F` free in `BUFUSE` (`FREBUF`). */
void dos_frebuf(dos_unit_t* unit, uint8_t buf);

/** Free secondary addresses `14..1` without touching `SA 0` or `SA 15` (`CLRCHN`). */
void dos_clrchn(dos_unit_t* unit);

/** Free secondary addresses `14..0` whose active `LSTJOB` belongs to `unit->drvnum` (`CLDCHN`). */
void dos_cldchn(dos_unit_t* unit);

/** Allocate the lowest free `LINDX` (`0..5`), unwinding with `70, NO CHANNEL` if full (`FNDLNX`). */
uint8_t dos_fndlnx(dos_ctx_t* ctx);

/* --- dos_tst4.c --- */

/** Resolve `FNDRCH`, advance via `GET`, and return the updated `CHNDAT[lindx]` (`GBYTE`). */
uint8_t dos_gbyte(dos_ctx_t* ctx);

/** Advance `LINDX`/`SA` by one byte on talk (`GET`). */
void dos_rom_get(dos_ctx_t* ctx);

/** Prepare next byte on direct (`DIRTYP`) channel `LINDX`, wrapping `LSTCHR -> 0` (`RNDGET`). */
void dos_rndget(dos_unit_t* unit);

/** Increment direct-channel pointer and latch `CHNDAT`/`RNDEOI` (`RNGET1`). */
void dos_rnget1(dos_unit_t* unit);

/** Latch `CHNDAT[lindx]` from current `BUFTAB` and set `RNDEOI` if at `LSTCHR` (`RNGET2`). */
void dos_rnget2(dos_unit_t* unit);

/** Advance error-status channel `ERRCHN` by one byte, resetting to `00, OK` after `CR` (`GETERC`). */
void dos_geterc(dos_unit_t* unit);

/** Advance to the next linked buffer on a sequential/internal reader, setting `Z` (`return false`) at link `0`
 * (`NXTBUF`). */
bool dos_nxtbuf(dos_ctx_t* ctx);

/** Set header on `unit->jobnum` and execute `READ | drvnum` (`DRTRD`). */
uint8_t dos_drtrd(dos_ctx_t* ctx);

/** Set header on `unit->jobnum` and execute `WRITE | drvnum` (`DRTWRT`). */
uint8_t dos_drtwrt(dos_ctx_t* ctx);

/** Open sequential internal read channel `IRSA` (`17`) starting at `(unit->track, unit->sector)` (`OPNIRD`). */
void dos_opnird(dos_ctx_t* ctx);

/** Open internal write channel `IWSA` (`18`) via `OPNWCH` (`OPNIWR`). */
void dos_opniwr(dos_ctx_t* ctx);

/** Allocate and link a new zeroed directory sector on `DIRTRK` (`NXDRBK`). */
void dos_nxdrbk(dos_ctx_t* ctx);

/** Set low-byte pointer of `LINDX`'s active buffer and `DIRBUF` to `offset` (`SETPNT`). */
void dos_setpnt(dos_unit_t* unit, uint8_t offset);

/** Release both internal channels `IRSA` (`17`) and `IWSA` (`18`) (`FREICH`). */
void dos_freich(dos_unit_t* unit);

/** Return low-byte pointer of `LINDX`'s active buffer and sync `DIRBUF` (`GETPNT`). */
uint8_t dos_getpnt(dos_unit_t* unit);

/** Read byte `offset` directly from `LINDX`'s active buffer (`DRDBYT`). */
uint8_t dos_drdbyt(dos_unit_t* unit, uint8_t offset);

/** High-byte SRAM addresses of `BUFIND[0..14]` (`tst4:BUFIND`). */
extern const uint8_t dos_bufind[DOS_PAGE_COUNT];

/* --- dos_tstflg.c --- */

/** Set `mask` bits in `FILTYP[lindx]` (`SETFLG`). */
void dos_setflg(dos_unit_t* unit, uint8_t mask);

/** Clear `mask` bits in `FILTYP[lindx]` (`CLRFLG`). */
void dos_clrflg(dos_unit_t* unit, uint8_t mask);

/** Return `FILTYP[lindx] & mask` (`TSTFLG`). */
uint8_t dos_tstflg(const dos_unit_t* unit, uint8_t mask);

/** Return true when `LSTJOB` of `LINDX`'s active buffer is a `WRITE` job (`TSTWRT`). */
bool dos_tstwrt(const dos_unit_t* unit);

/** Return true when directory entry `ent_fnd` matches an open file channel (`TSTCHN`). */
bool dos_tstchn(dos_unit_t* unit, uint8_t* matched_lindx);

/* --- dos_tstfnd.c --- */

/** Allocate next linked data sector starting from active header coordinates (`NXTTS`). */
void dos_nxtts(dos_ctx_t* ctx);

/** Allocate next sector starting from `(unit->track, unit->sector)` with `temp_passes` retries (`NXTDS`). */
void dos_nxtds(dos_ctx_t* ctx, uint8_t temp_passes);

/** Allocate initial file sector nearest `DIRTRK` and mark it used (`INTTS`). */
void dos_intts(dos_ctx_t* ctx);

/** Point `BMPNT` to byte `0` of `BAM0` or `BAM1` for `unit->drvnum` (`SETBMP`). */
void dos_setbmp(dos_unit_t* unit);

/** Find first free sector `>= unit->sector` on `unit->track` (`GETSEC`). */
bool dos_getsec(dos_ctx_t* ctx);

/** Verify that track entry `entry_off` in `BMPNT` has popcount equal to its free-count byte (`AVCK`). */
void dos_avck(dos_ctx_t* ctx, uint8_t entry_off);

/** Return the number of sectors on `track` according to `unit`'s configured zone tables (`MAXSEC`). */
uint8_t dos_maxsec(const dos_unit_t* unit, uint8_t track);

/** 4040 descending track-zone upper boundaries (`DOS_4040/tstfnd:TRKNUM`). */
extern const uint8_t dos_ntrk_4040[4];

/* --- dos_tsutil.c --- */

/** Flush `LINDX`'s active buffer to disk if marked dirty (`SCRUB`). */
void dos_scrub(dos_ctx_t* ctx);

/** Write `(unit->track, unit->sector)` into bytes `0..1` of `LINDX`'s active buffer and mark dirty (`SETLNK`). */
void dos_setlnk(dos_unit_t* unit);

/** Read bytes `0..1` of `LINDX`'s active buffer into `unit->track` and `unit->sector` (`GETLNK`). */
void dos_getlnk(dos_unit_t* unit);

/** Write `0, NR[lindx] - 1` into bytes `0..1` of `LINDX`'s active buffer (`NULLNK`). */
void dos_nullnk(dos_unit_t* unit);

/** Point `DIRBUF` to byte 0 of `LINDX`'s active buffer (`SET00`). */
void dos_set00(dos_unit_t* unit);

/** Resolve `FNDRCH` for `unit->sa` and read active header coordinates (`CURBLK`). */
void dos_curblk(dos_unit_t* unit);

/** Read `(track, sector)` from `HDRS` of `LINDX`'s active buffer (`GETHDR`). */
void dos_gethdr(dos_unit_t* unit);

/** Queue `WRITE` on active buffer after updating header and `LSTJOB` (`WRTAB`). */
void dos_wrtab(dos_ctx_t* ctx);

/** Queue `READ` on active buffer after updating header and `LSTJOB` (`RDAB`). */
void dos_rdab(dos_ctx_t* ctx);

/** Clear dirty flag and queue `WRITE` on active buffer using `LSTJOB` drive (`WRTOUT`). */
void dos_wrtout(dos_ctx_t* ctx);

/** Clear dirty flag and queue `READ` on active buffer using `LSTJOB` drive (`RDIN`). */
void dos_rdin(dos_ctx_t* ctx);

/** Queue `WRITE` on `SS[lindx]` side-sector buffer (`WRTSS`). */
void dos_wrtss(dos_ctx_t* ctx);

/** Queue `READ` on `SS[lindx]` side-sector buffer (`RDSS`). */
void dos_rdss(dos_ctx_t* ctx);

/** Reset active `BUFTAB` pointer to `0` and read link bytes via `GETBYT` (`RDLNK`). */
void dos_rdlnk(dos_unit_t* unit);

/* --- dos_vector.c --- */

/** Warm-reset `unit` (`U9` / `UI`), preserving zero-page `DRVNUM` on DOS 2.7. */
void dos_warm_reset(dos_unit_t* unit);

/** Cold-reset `unit` (`U:` / `UJ`), clearing zero-page and SRAM variables before `DIAGOK`/`BEGIN`. */
void dos_cold_reset(dos_unit_t* unit);

/* --- dos_verdir.c --- */

/** Execute `V` (`VALIDATE`) command (`VERDIR`). */
void dos_verdir(dos_ctx_t* ctx);

/** Drive `VALIDATE` directory/chain scan (`verdir:VD10..VD25`). */
void dos_validate_loop(dos_ctx_t* const ctx, bool has_entry, bool resume_vd17, bool resume_vd20);

/** Resume a `MRKBAM`/`VMKBAM` chain walk during `VALIDATE`, returning `true` if still pending. */
bool dos_validate_chain_step(dos_ctx_t* const ctx);

/** Write rebuilt `VBAMS` pages `bufs[0..3]` to disk at the end of DOS 2.7 `VALIDATE` (`WTMAPS`). */
void dos_wtmaps_dos27(dos_ctx_t* const ctx);
