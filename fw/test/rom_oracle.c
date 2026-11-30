// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#define CHIPS_IMPL
#include "rom_oracle.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "fatal.h"
#include "rom_oracle_symbols.h"
#include "test_support.h"

/** Shared-SRAM base address of the 15-entry `JOBS` command/status queue. */
#define ORACLE_JOB_BASE 0x1003u

/** Shared-SRAM base address of the 15 eight-byte `HDRS` job headers. */
#define ORACLE_HEADER_BASE 0x1021u

/** Stride in bytes of each `HDRS` entry (`ID1, ID2, TRACK, SECTOR, ...`). */
#define ORACLE_HEADER_SIZE 8u

/** Base CPU address of the 6502 hardware stack page (mirrored onto `riot_ram`). */
#define ORACLE_STACK_BASE 0x0100u

/** Unexecuted RIOT-mirror address pushed as `PC - 1` to catch top-level `RTS`. */
#define ORACLE_RETURN_TRAP 0x0300u

/** Controller `READ` job opcode (`$80 | drive`). */
#define ORACLE_READ 0x80u

/** Controller `WRITE` job opcode (`$90 | drive`). */
#define ORACLE_WRITE 0x90u

/** Controller `WVERFY` job opcode (`$A0 | drive`). */
#define ORACLE_VERIFY 0xa0u

/** Controller `SEEK` job opcode (`$B0 | drive`) that populates `HDRS` disk ID bytes. */
#define ORACLE_SEEK 0xb0u

/** Controller `SECSEK` sector-seek job opcode (`$B8 | drive`) used in DOS 2.7 recovery. */
#define ORACLE_SECTOR_SEEK 0xb8u

/** Controller `BUMP` head-restore job opcode (`$C0 | drive`). */
#define ORACLE_BUMP 0xc0u

/** Controller `JUMPC` jump opcode (`$D0`) used by `DSKINT` to park the 6504 during RAM tests. */
#define ORACLE_JUMP 0xd0u

/** Controller `EXEC` buffer-execute opcode (`$E0 | drive`) used by `FORMAT`. */
#define ORACLE_EXEC 0xe0u

/** Controller job completion code `1` (`00, OK`). */
#define ORACLE_OK 1u

/** Controller error `2` (block header not found, mapped to DOS `20` or `74` via `AUTOI`). */
#define ORACLE_NO_HEADER 2u

/** Controller error `3` (no sync character / empty drive slot, mapped to DOS `21` or `AUTOIT`/`JAUTOI` fallback). */
#define ORACLE_NO_SYNC 3u

/** Controller error `5` (data block checksum failure, mapped to DOS `23, READ ERROR`). */
#define ORACLE_CHECKSUM 5u

/** Controller error `7` (verify mismatch, mapped to DOS `25, WRITE ERROR`). */
#define ORACLE_VERIFY_ERROR 7u

/** Controller error `8` (write-protect tab active, mapped to DOS `26, WRITE PROTECT ON`). */
#define ORACLE_WRITE_PROTECT 8u

/** Controller error `11` (disk ID mismatch, mapped to DOS `29, DISK ID MISMATCH`). */
#define ORACLE_ID_MISMATCH 11u

/** Secondary address `15` for the command and error-status channel. */
#define ORACLE_STATUS_SA 15u

/** IEEE-488 `OPEN` secondary command group (`$F0 | sa`). */
#define ORACLE_OPEN 0xf0u

/** IEEE-488 data `SECOND` command group (`$60 | sa`). */
#define ORACLE_SECOND 0x60u

/** IEEE-488 `CLOSE` secondary command group (`$E0 | sa`). */
#define ORACLE_CLOSE 0xe0u

/** `CHNRDY` `EOISND` bit (`$08`), which is `1` when EOI is NOT asserted (`RDYTLK = $88`). */
#define ORACLE_EOI_NOT_SENT 0x08u

/** `CHNRDY` `TALKER` bit (`$80`), indicating `CHNDAT` holds a prepared output byte. */
#define ORACLE_READY_TALK 0x80u

/** `CHNRDY` `RDYLST` bit (`$01`), indicating the channel accepts `LISTEN` bytes. */
#define ORACLE_READY_LISTEN 0x01u

/** Shared-SRAM base address of the two-byte DOS 2.7 `PHASE` head-offset mailbox (`$10A1..$10A2`). */
#define ORACLE_PHASE_BASE 0x10a1u

/** Shared-SRAM controller handshake/ID byte (`$1000`, `ID` on 4040). */
#define ORACLE_CONTROLLER_FLAG 0x1000u

/** Cached ROM bytes, static ACME symbol slice, and pre-resolved core addresses for one ROM family. */
struct rom_oracle_image_s {
    /** Directory path from which the ROM chips were loaded. */
    char directory[4096];
    /** Concatenated main-DOS ROM chip bytes (`$D000..$FFFF` on 4040, `$C000..$FFFF` on 8050/8250). */
    uint8_t rom[ROM_ORACLE_ROM_SIZE];
    /** Lowest CPU address mapped to `rom[0]`. */
    uint16_t rom_start;
    /** Sorted static ACME symbol table from `rom_oracle_symbols.h`. */
    const rom_oracle_symbol_t* symbols;
    /** Number of entries in `symbols`. */
    size_t symbol_count;
    /** Pre-resolved addresses for hot ROM routines and zero-page/RAM variables. */
    rom_oracle_addrs_t addrs;
    /** True once `rom`, `symbols`, and `addrs` have been loaded and validated. */
    bool loaded;
};

/** Native `BUFIND` base addresses for the 15 256-byte buffer pages (`0..11` pool, `12..13` BAM, `14` `$4300`). */
static const uint16_t buffer_address[ROM_ORACLE_JOB_COUNT] = {
    0x1100, 0x1200, 0x1300, 0x2000, 0x2100, 0x2200, 0x2300, 0x3000,
    0x3100, 0x3200, 0x3300, 0x4000, 0x4100, 0x4200, 0x4300,
};

/** Cached `4040` (`[0]`) and `8250` (`[1]`) ROM images shared across test cases. */
static rom_oracle_image_t cached_images[2];

/** Map the active `dos_model_t` to its corresponding D64, D80, or D82 geometry type. */
static diskimage_type_t image_type(const rom_oracle_t* const oracle) {
    switch (oracle->model) {
    case DOS_MODEL_4040:
        return diskimage_type_d64;
    case DOS_MODEL_8050:
        return diskimage_type_d80;
    case DOS_MODEL_8250:
        return diskimage_type_d82;
    default:
        vet(false, "unsupported oracle DOS model %u", oracle->model);
    }
    return diskimage_type_none;
}

/** Compute `DSKINT:RM10` descending-page end-around-carry checksum across `chip_size` bytes. */
static uint8_t rm10_chip_checksum(const uint8_t* const chip, const size_t chip_size) {
    unsigned int acc = 0u;
    unsigned int carry = 0u;
    for (size_t page = chip_size; page > 0u; page -= 256u) {
        const uint8_t* const p = chip + page - 256u;
        for (size_t i = 0u; i < 256u; ++i) {
            const unsigned int sum = acc + p[i] + carry;
            acc = sum & 0xffu;
            carry = sum >> 8u;
        }
    }
    return (uint8_t)((acc + carry) & 0xffu);
}

/** Look up `name` in sorted `image->symbols` via binary search, aborting via `vet()` if absent. */
static uint16_t image_symbol(const rom_oracle_image_t* const image, const char* const name) {
    size_t lo = 0u;
    size_t hi = image->symbol_count;
    while (lo < hi) {
        const size_t mid = lo + (hi - lo) / 2u;
        const int cmp = strcmp(name, image->symbols[mid].name);
        if (cmp == 0) {
            return image->symbols[mid].address;
        }
        if (cmp < 0) {
            hi = mid;
        } else {
            lo = mid + 1u;
        }
    }
    vet(false, "ROM starting at $%04x has no symbol %s", image->rom_start, name);
    return 0;
}

/** Look up `name` in the bound ROM's ACME symbol table, aborting via `vet()` if absent. */
uint16_t rom_oracle_symbol(const rom_oracle_t* const oracle, const char* const name) {
    vet(oracle != NULL && oracle->image != NULL, "oracle has no loaded ROM image");
    return image_symbol(oracle->image, name);
}

/** Return the pre-resolved symbol address table for `oracle`. */
const rom_oracle_addrs_t* rom_oracle_addrs(const rom_oracle_t* const oracle) {
    vet(oracle != NULL && oracle->image != NULL, "oracle has no loaded ROM image");
    return &oracle->image->addrs;
}

/** Return a read-only pointer to the 256-byte physical SRAM page backing `BUFIND[buf_index]`. */
const uint8_t* rom_oracle_buf_ptr(const rom_oracle_t* const oracle, const unsigned int buf_index) {
    vet(oracle != NULL && buf_index < ROM_ORACLE_JOB_COUNT, "invalid oracle buffer index %u", buf_index);
    const uint16_t addr = buffer_address[buf_index];
    return &oracle->sram[(addr >> 12) - 1][addr & 0x03ff];
}

/** Return true if `value` equals the ROM formatter residue byte at `(buf_index, offset)`. */
bool rom_oracle_is_fmt_residue_byte(const rom_oracle_t* const oracle, const unsigned int buf_index,
                                    const uint8_t offset, const uint8_t value) {
    if (oracle == NULL || oracle->image == NULL) {
        return false;
    }
    const unsigned int limit = oracle->model == DOS_MODEL_4040 ? 3u : 4u;
    if (buf_index < limit && (oracle->dirty_fmt_mask & (1u << buf_index)) != 0u) {
        if (oracle->model != DOS_MODEL_4040 && buf_index == 3u) {
            // DOS 2.7 `duplct:FORMAT` (`$CFE7..$D010`) copies `$C000..$C3FF` into `VBAMS`
            // (`$1D00..$20FF` = `bufs[0..3]`), then sets `$2073 = 0` (`FMTDAT`), `$2070..$2071`
            // (`FMTTRK`), and `$2075 = TLGAP` (`MAXGAP`, loaded from `$10AD`).
            if (offset == 0x70u) {
                return value == oracle->dos27_fmt_ts[0];
            }
            if (offset == 0x71u) {
                return value == oracle->dos27_fmt_ts[1];
            }
            if (offset == 0x73u) {
                return value == 0u;
            }
            if (offset == 0x75u) {
                return value == oracle->dos27_fmt_tlgap;
            }
        }
        if (value == oracle->image->rom[buf_index * 256u + offset]) {
            return true;
        }
    }
    // DOS 2.7 `DSKINT:CTEST1` (`$F388..$F393`, entered via `UJ`/`U:`) copies 6504 `CNTLRI`
    // (`$C370..$C46F`) into `$1100` (`bufs[0]`) after `ORACLE_JUMP`.
    if (oracle->model != DOS_MODEL_4040 && buf_index == 0u && oracle->dirty_cntlri_buf0) {
        return value == oracle->image->rom[0x370u + offset];
    }
    return false;
}

/** Record `oracle`'s active formatter/diagnostic buffer provenance into `*prov` when a sector is written. */
void rom_oracle_record_tail_prov(const rom_oracle_t* const oracle, rom_oracle_tail_prov_t* const prov) {
    if (oracle == NULL || prov == NULL) {
        return;
    }
    const unsigned int limit = oracle->model == DOS_MODEL_4040 ? 3u : 4u;
    uint8_t active_mask = 0u;
    for (unsigned int b = 0u; b < limit; ++b) {
        if ((oracle->dirty_fmt_mask & (1u << b)) == 0u) {
            continue;
        }
        const uint8_t* const page = rom_oracle_buf_ptr(oracle, b);
        for (unsigned int off = 0u; off < DISKIMAGE_SECTOR_SIZE; ++off) {
            if (page[off] != 0u) {
                active_mask |= (uint8_t)(1u << b);
                break;
            }
        }
    }
    prov->fmt_mask |= active_mask;
    if (oracle->dirty_cntlri_buf0) {
        const uint8_t* const page0 = rom_oracle_buf_ptr(oracle, 0u);
        for (unsigned int off = 0u; off < DISKIMAGE_SECTOR_SIZE; ++off) {
            if (page0[off] != 0u) {
                prov->cntlri_buf0 = true;
                break;
            }
        }
    }
    if (oracle->model != DOS_MODEL_4040 && (active_mask & 0x08u) != 0u) {
        for (uint8_t i = 0u; i < prov->dos27_snap_count; ++i) {
            if (prov->dos27_snaps[i][0] == oracle->dos27_fmt_ts[0] &&
                prov->dos27_snaps[i][1] == oracle->dos27_fmt_ts[1] &&
                prov->dos27_snaps[i][2] == oracle->dos27_fmt_tlgap) {
                return;
            }
        }
        if (prov->dos27_snap_count < count_of(prov->dos27_snaps)) {
            const uint8_t idx = prov->dos27_snap_count++;
            prov->dos27_snaps[idx][0] = oracle->dos27_fmt_ts[0];
            prov->dos27_snaps[idx][1] = oracle->dos27_fmt_ts[1];
            prov->dos27_snaps[idx][2] = oracle->dos27_fmt_tlgap;
        }
    }
}

/** Return true if `value` matches recorded formatter/diagnostic residue provenance `prov` at `offset`. */
bool rom_oracle_matches_tail_prov(const rom_oracle_t* const oracle, const rom_oracle_tail_prov_t* const prov,
                                  const uint8_t offset, const uint8_t value) {
    if (oracle == NULL || oracle->image == NULL || prov == NULL) {
        return false;
    }
    const unsigned int limit = oracle->model == DOS_MODEL_4040 ? 3u : 4u;
    for (unsigned int b = 0u; b < limit; ++b) {
        if ((prov->fmt_mask & (1u << b)) == 0u) {
            continue;
        }
        if (oracle->model != DOS_MODEL_4040 && b == 3u &&
            (offset == 0x70u || offset == 0x71u || offset == 0x73u || offset == 0x75u)) {
            if (offset == 0x73u && value == 0u) {
                return true;
            }
            for (uint8_t i = 0u; i < prov->dos27_snap_count; ++i) {
                if ((offset == 0x70u && value == prov->dos27_snaps[i][0]) ||
                    (offset == 0x71u && value == prov->dos27_snaps[i][1]) ||
                    (offset == 0x75u && value == prov->dos27_snaps[i][2])) {
                    return true;
                }
            }
            continue;
        }
        if (value == oracle->image->rom[b * 256u + offset]) {
            return true;
        }
    }
    if (oracle->model != DOS_MODEL_4040 && prov->cntlri_buf0 && value == oracle->image->rom[0x370u + offset]) {
        return true;
    }
    return false;
}

/** Latch `WPSW[drive] = 1` on a quiescent DOS 2.7 oracle and execute one `IDL1..IDL9` `CLDCHN` pass. */
void rom_oracle_step_idle_wpsw(rom_oracle_t* const oracle, const unsigned int drive) {
    vet(oracle != NULL && oracle->image != NULL && drive < 2u, "invalid oracle/drive in step_idle_wpsw");
    if (oracle->model == DOS_MODEL_4040) {
        return;
    }
    oracle->pending_wpsw[drive] = false;
    rom_oracle_write(oracle, (uint16_t)(oracle->image->addrs.wpsw + drive), 1u);
    const rom_oracle_result_t res =
        rom_oracle_run(oracle, oracle->image->addrs.idle_loop, ORACLE_RETURN_TRAP, ROM_ORACLE_MAX_CYCLES);
    vet(res == ROM_ORACLE_IDLE, "IDL1..IDL9 WPSW step failed to return to idle");
}

/** Load and RM10-verify one ROM family (`0` = 4040, `1` = 8250) from `directory`. */
static const rom_oracle_image_t* load_family_image(const char* const directory, const bool is_4040) {
    static const char* const chips_4040[3] = {"901468-14.bin", "901468-15.bin", "901468-16.bin"};
    static const char* const chips_8250[2] = {"901887-01.bin", "901888-01.bin"};

    rom_oracle_image_t* const image = &cached_images[is_4040 ? 0 : 1];
    if (image->loaded && strcmp(image->directory, directory) == 0) {
        return image;
    }
    memset(image, 0, sizeof(*image));
    image->rom_start = is_4040 ? 0xd000u : 0xc000u;

    const char* const* const chip_names = is_4040 ? chips_4040 : chips_8250;
    const size_t chip_count = is_4040 ? 3u : 2u;
    const size_t chip_size = is_4040 ? 4096u : 8192u;
    for (size_t c = 0u; c < chip_count; ++c) {
        char path[4096];
        const int length = snprintf(path, sizeof(path), "%s/%s", directory, chip_names[c]);
        vet(length >= 0 && (size_t)length < sizeof(path), "ROM binary path overflow");
        FILE* const binary = fopen(path, "rb");
        vet(binary != NULL, "missing drive ROM binary %s (run .devcontainer/download.sh)", path);
        uint8_t* const dst = image->rom + c * chip_size;
        const size_t read_rom = fread(dst, 1, chip_size, binary);
        const int rom_eof = fgetc(binary);
        fclose(binary);
        vet(read_rom == chip_size && rom_eof == EOF, "invalid ROM size in %s", path);
        const uint8_t expected_sum = (uint8_t)((image->rom_start + c * chip_size) >> 8u);
        vet(rm10_chip_checksum(dst, chip_size) == expected_sum, "RM10 checksum mismatch in %s", path);
    }

    image->symbol_count = is_4040 ? count_of(rom_oracle_symbols_4040) : count_of(rom_oracle_symbols_8250);
    image->symbols = is_4040 ? rom_oracle_symbols_4040 : rom_oracle_symbols_8250;

    // Pre-resolve hot symbols once so runtime calls avoid repeated lookups.
    image->addrs = (rom_oracle_addrs_t){
        .boot_entry = image_symbol(image, is_4040 ? "DIAGOK" : "BEGIN"),
        .idle_entry = image_symbol(image, is_4040 ? "IDLE" : "VIDLE"),
        .idle_loop = image_symbol(image, is_4040 ? "IDLE2" : "IDL1"),
        .error_entry = image_symbol(image, is_4040 ? "ERROR" : "JERROR"),
        .cmder3 = image_symbol(image, "CMDER3"),
        .tstjob_start = image_symbol(image, is_4040 ? "TSTJOB" : "JTSTJB"),
        .tstjob_end = image_symbol(image, is_4040 ? "WATJOB" : "SETHDR"),
        .put = image_symbol(image, "PUT"),
        .get = image_symbol(image, "GET"),
        .fndrch = image_symbol(image, "FNDRCH"),
        .fndwch = image_symbol(image, "FNDWCH"),
        .close = image_symbol(image, "CLOSE"),
        .sa = image_symbol(image, "SA"),
        .orgsa = image_symbol(image, "ORGSA"),
        .adrsed = image_symbol(image, "ADRSED"),
        .lsnact = image_symbol(image, "LSNACT"),
        .tlkact = image_symbol(image, "TLKACT"),
        .lindx = image_symbol(image, "LINDX"),
        .chnrdy = image_symbol(image, "CHNRDY"),
        .chndat = image_symbol(image, "CHNDAT"),
        .data = image_symbol(image, "DATA"),
        .eoiflg = image_symbol(image, "EOIFLG"),
        .cmdnum = image_symbol(image, "CMDNUM"),
        .dskid = image_symbol(image, "DSKID"),
        .dos = is_4040 ? 0 : image_symbol(image, "DOS"),
        .nsides = is_4040 ? 0 : image_symbol(image, "NSIDES"),
        .linuse = image_symbol(image, "LINUSE"),
        .bufuse = image_symbol(image, "BUFUSE"),
        .lintab = image_symbol(image, "LINTAB"),
        .buftab = image_symbol(image, "BUFTAB"),
        .buf0 = image_symbol(image, "BUF0"),
        .buf1 = image_symbol(image, "BUF1"),
        .ss = image_symbol(image, "SS"),
        .filtyp = image_symbol(image, "FILTYP"),
        .lstchr = image_symbol(image, "LSTCHR"),
        .recl = image_symbol(image, "RECL"),
        .rech = image_symbol(image, "RECH"),
        .nr = image_symbol(image, "NR"),
        .rs = image_symbol(image, "RS"),
        .lstdrv = image_symbol(image, "LSTDRV"),
        .drvnum = image_symbol(image, "DRVNUM"),
        .cmdbuf = image_symbol(image, "CMDBUF"),
        .strsiz = image_symbol(image, "STRSIZ"),
        .tempsa = image_symbol(image, "TEMPSA"),
        .errbuf = image_symbol(image, "ERRBUF"),
        .nambuf = image_symbol(image, "NAMBUF"),
        .lsnadr = image_symbol(image, "LSNADR"),
        .tlkadr = image_symbol(image, "TLKADR"),
        .dirent = is_4040 ? image_symbol(image, "DIRENT") : 0,
        .mdirty = is_4040 ? 0 : image_symbol(image, "MDIRTY"),
        .wpsw = is_4040 ? 0 : image_symbol(image, "WPSW"),
        .nodrv = is_4040 ? 0 : image_symbol(image, "NODRV"),
        .ndbl = is_4040 ? 0 : image_symbol(image, "NDBL"),
        .ndbh = is_4040 ? 0 : image_symbol(image, "NDBH"),
        .dsec = is_4040 ? 0 : image_symbol(image, "DSEC"),
        .dind = is_4040 ? 0 : image_symbol(image, "DIND"),
        .sssgrp = is_4040 ? 0 : image_symbol(image, "SSSGRP"),
        .ssstrk = is_4040 ? 0 : image_symbol(image, "SSSTRK"),
        .ssssec = is_4040 ? 0 : image_symbol(image, "SSSSEC"),
        .tlgap = is_4040 ? 0 : image_symbol(image, "TLGAP"),
    };
    vet(strlen(directory) < sizeof(image->directory), "oracle directory path overflow");
    strcpy(image->directory, directory);
    image->loaded = true;
    return image;
}

/** Bind `oracle` to the RM10-verified ROM chips and static symbol table for `model`. */
void rom_oracle_load(rom_oracle_t* const oracle, const dos_model_t model, const uint8_t unit_id) {
    vet(oracle != NULL, "null oracle");
    vet(model >= DOS_MODEL_4040 && model <= DOS_MODEL_8250, "invalid oracle model %u", model);
    vet(unit_id < 4, "invalid oracle unit_id %u", unit_id);
    const char* directory = getenv("ECONOPET_DRIVE_ROMS_DIR");
    if (directory == NULL || directory[0] == '\0') {
        directory = ECONOPET_DRIVE_ROMS_DEFAULT_DIR;
    }
    const rom_oracle_image_t* const image = load_family_image(directory, model == DOS_MODEL_4040);
    memset(oracle, 0, sizeof(*oracle));
    oracle->model = model;
    oracle->unit_id = unit_id;
    oracle->image = image;
    oracle->rom_start = image->rom_start;
}

/** Decode `address` using 4040 or 8050/8250 main-board hardware mirroring and return the read byte. */
uint8_t rom_oracle_read(const rom_oracle_t* const oracle, uint16_t address) {
    // The 4040 main 6502 bus is 15-bit (`A15` unconnected), mirroring `$D000..$FFFF`
    // at `$5000..$7FFF`, whereas 8050/8250 decodes the full 16-bit `$C000..$FFFF` ROM.
    if (oracle->model == DOS_MODEL_4040) {
        address &= 0x7fff;
        if (address >= 0x5000) {
            return oracle->image->rom[address - 0x5000];
        }
    } else if (address >= oracle->rom_start) {
        return oracle->image->rom[address - oracle->rom_start];
    }

    // Both 128-byte 6532 RIOT RAMs ignore `A8`, mirroring zero page `$0000..$00FF`
    // across the hardware stack page `$0100..$01FF`.
    if (address < 0x0200) {
        return oracle->riot_ram[address & 0xff];
    }

    // Four 1 KiB 2114 SRAM banks at `$1000..$4FFF` ignore `A11:A10`, which aliases
    // DOS 2.7 `VBAMS` (`$1D00..$1FFF`) onto data buffers `0..2` (`$1100..$13FF`).
    if (address >= 0x1000 && address < 0x5000) {
        return oracle->sram[(address >> 12) - 1][address & 0x03ff];
    }

    // Decode 6532 RIOT #1 (`$0200`) and RIOT #2 (`$0280`) I/O ports with their
    // `0x0D60` incomplete-decode mirrors, composing output latches against DDRs
    // and idle-high IEEE input lines (`EOII | DAVI = 0x60`, `NDACI | NRFDI = 0xC0`)
    // plus `unit_id` device-address jumpers on RIOT #2 Port B bits `2:0`.
    const uint16_t io = address & (uint16_t)~0x0d60u;
    if (io >= 0x0200 && io <= 0x029f && (io & 0x60) == 0) {
        const unsigned int chip = (io >> 7) & 1;
        const unsigned int reg = io & 0x1f;
        const uint8_t* const registers = oracle->riot_io[chip];
        if (reg == 0) {
            const uint8_t inputs = chip == 0 ? oracle->ieeedi : 0x60;
            return (registers[0] & registers[1]) | (inputs & (uint8_t)~registers[1]);
        }
        if (reg == 2) {
            const uint8_t inputs = chip == 0 ? 0xff : (oracle->unit_id | 0xc0);
            return (registers[2] & registers[3]) | (inputs & (uint8_t)~registers[3]);
        }
        return registers[reg];
    }

    // Return open-bus `$FF` for unmapped regions rather than exposing extra RAM.
    return 0xff;
}

/** Return a mutable pointer to the physical 1 KiB SRAM byte backing `address` (`$1000..$4FFF`). */
static uint8_t* sram_byte(rom_oracle_t* const oracle, const uint16_t address) {
    return &oracle->sram[(address >> 12) - 1][address & 0x03ff];
}

/** Populate the `$1000`-page controller identification and mode bytes expected after controller startup. */
static void controller_ready(rom_oracle_t* const oracle) {
    if (oracle->model == DOS_MODEL_4040) {
        // 4040 controller ROM 901466-04 (`$FC09..$FC53`) writes `ID2040` (`$0F`),
        // motor spin delay (`$32`), and status (`$FF`) at `$1000..$1002`.
        *sram_byte(oracle, ORACLE_CONTROLLER_FLAG) = 0x0f;
        *sram_byte(oracle, ORACLE_CONTROLLER_FLAG + 1) = 0x32;
        *sram_byte(oracle, ORACLE_CONTROLLER_FLAG + 2) = 0xff;
    } else {
        // MPI DOS 2.7 `CNTLRI` (`901887-01` `$C370`, executed by `DSKINT:CTEST1`)
        // sets `DOS = 1`, `NSIDES = 1` (8050) or `2` (8250), and `(TICK, DELAY, CUTMT)`
        // = `($03, $0E, $2D)` at `$1000..$1002`.
        rom_oracle_write(oracle, oracle->image->addrs.dos, 1);
        rom_oracle_write(oracle, oracle->image->addrs.nsides, oracle->model == DOS_MODEL_8050 ? 1 : 2);
        *sram_byte(oracle, ORACLE_CONTROLLER_FLAG) = 0x03;
        *sram_byte(oracle, ORACLE_CONTROLLER_FLAG + 1) = 0x0e;
        *sram_byte(oracle, ORACLE_CONTROLLER_FLAG + 2) = 0x2d;
    }
}

/** Service one synchronous controller command written to `JOBS[job]` without running 6504 code. */
static void controller_job(rom_oracle_t* const oracle, const unsigned int job, const uint8_t command) {
    // Decode operation (`901466-04:LFDA5` masks `$70` so 4040 ignores bit 3,
    // whereas `CONTROLLER_8250/main:SETJOB` masks `$78` to distinguish `SECSEK`),
    // target drive (`0` or `1`), job header, and `BUFIND` page.
    const uint8_t operation = command & (oracle->model == DOS_MODEL_4040 ? 0xf0u : 0xf8u);
    const unsigned int drive = command & 1;
    rom_oracle_disk_t* const disk = &oracle->disk[drive];
    uint8_t* const header = sram_byte(oracle, ORACLE_HEADER_BASE + ORACLE_HEADER_SIZE * job);
    uint8_t* const buffer = sram_byte(oracle, buffer_address[job]);
    uint8_t result = ORACLE_OK;
    uint32_t offset;
    ++oracle->job_count;

    // Dispatch controller parking, fault injection, media checks, and sector I/O.
    if (operation == ORACLE_JUMP) {
        // `DSKINT` sends `JUMPC` (`$D0`) before `RAMTST` fills `$1000..$4FFF` with
        // test patterns. Clear `JOBS[0]` to `0` (required by 4040 `CDELAY`) and arm
        // the `$1000` reset-handshake counter so `RAMTST` writes do not trigger jobs.
        result = 0;
        oracle->controller_reset_signals = oracle->model == DOS_MODEL_4040 ? 1 : 2;
        if (oracle->model != DOS_MODEL_4040) {
            *sram_byte(oracle, ORACLE_CONTROLLER_FLAG) = 2;
            oracle->dirty_cntlri_buf0 = true;
            oracle->dirty_fmt_mask = 0u;
        } else {
            oracle->dirty_fmt_mask = 0u;
        }
    } else if (oracle->forced_result != 0 && operation == oracle->forced_operation) {
        result = oracle->forced_result;
    } else if (operation == ORACLE_BUMP) {
        // Mechanical head restore (`901466-04:LFEE7`, `CONTROLLER_8250/main:184`)
        // steps against the physical track-1 stop without reading medium headers.
        result = ORACLE_OK;
    } else if (operation == ORACLE_EXEC) {
        // `FORMAT` uploads formatter code and invokes `EXEC` on job `0`. Model both
        // `901468-14.bin` (`4040-formatter` `SET_HEADER` `$0765..$077F`) and `901887-01.bin`
        // (`8050-8250-formatter` `$06D3` `LDA #$05` + `FORMAT_ERROR` `$07F8..$0826`).
        vet(job == 0, "only FORMAT's controller EXEC is modeled");
        if (oracle->model == DOS_MODEL_4040) {
            oracle->dirty_fmt_mask |= 0x07u;
            header[2] = 1u;
            header[3] = 0u;
        } else {
            oracle->dirty_fmt_mask |= 0x0fu;
            oracle->dos27_fmt_ts[0] = *sram_byte(oracle, 0x2070u);
            oracle->dos27_fmt_ts[1] = *sram_byte(oracle, 0x2071u);
            oracle->dos27_fmt_tlgap = rom_oracle_read(oracle, oracle->image->addrs.tlgap);
            vet(*sram_byte(oracle, 0x2075u) == oracle->dos27_fmt_tlgap,
                "MAXGAP ($2075 = $%02x) did not match TLGAP ($10AD = $%02x)", *sram_byte(oracle, 0x2075u),
                oracle->dos27_fmt_tlgap);
        }
        if (disk->bytes == NULL) {
            if (oracle->model != DOS_MODEL_4040) {
                *sram_byte(oracle, 0x2070u) = 1u;
                *sram_byte(oracle, 0x2071u) = 0u;
                oracle->dos27_fmt_ts[0] = 1u;
                oracle->dos27_fmt_ts[1] = 0u;
                header[2] = 1u;
                header[3] = 0u;
            }
            result = ORACLE_NO_SYNC;
        } else if (disk->write_protected) {
            result = ORACLE_WRITE_PROTECT;
        } else {
            const diskimage_type_t type = image_type(oracle);
            const unsigned int max_trk =
                oracle->model == DOS_MODEL_4040 ? 35u : oracle->model == DOS_MODEL_8050 ? 77u : 154u;
            for (unsigned int trk = 1u; trk <= max_trk && result == ORACLE_OK; ++trk) {
                if (oracle->model == DOS_MODEL_4040) {
                    header[2] = (uint8_t)trk;
                    header[3] = 0u;
                }
                unsigned int secs = 0u;
                vet(diskimage_track_sectors(type, trk, &secs), "invalid track %u in ORACLE_EXEC", trk);
                for (unsigned int sec = 0u; sec < secs; ++sec) {
                    uint32_t sec_off = 0u;
                    vet(diskimage_sector_offset(type, trk, sec, &sec_off), "invalid sector %u/%u", trk, sec);
                    if (oracle->model != DOS_MODEL_4040) {
                        *sram_byte(oracle, 0x2070u) = (uint8_t)trk;
                        *sram_byte(oracle, 0x2071u) = (uint8_t)sec;
                        oracle->dos27_fmt_ts[0] = (uint8_t)trk;
                        oracle->dos27_fmt_ts[1] = (uint8_t)sec;
                    }
                    if (disk->fail_write_count > 0u) {
                        if (disk->fail_write_after > 0u) {
                            --disk->fail_write_after;
                        } else {
                            --disk->fail_write_count;
                            if (oracle->model != DOS_MODEL_4040) {
                                header[2] = (uint8_t)trk;
                                header[3] = (uint8_t)sec;
                            }
                            result = ORACLE_CHECKSUM;
                            break;
                        }
                    }
                    memset(disk->bytes + sec_off, 0, DISKIMAGE_SECTOR_SIZE);
                    if (trk == 1u && sec == 0u) {
                        const uint16_t id = oracle->image->addrs.dskid + 2u * drive;
                        disk->id[0] = rom_oracle_read(oracle, id);
                        disk->id[1] = rom_oracle_read(oracle, id + 1u);
                    }
                }
            }
            if (result == ORACLE_OK) {
                ++oracle->write_count;
            }
        }
    } else if (disk->bytes == NULL) {
        result = ORACLE_NO_SYNC;
    } else if (!diskimage_sector_offset(image_type(oracle), header[2], 0, &offset)) {
        result = ORACLE_NO_HEADER;
    } else if (operation == ORACLE_SEEK) {
        // `SEEK` (`901466-04:LFE82..LFEBE`, `CONTROLLER_8250/cmds:SEEK..ESEEK`)
        // reads any header on `header[2]` regardless of stale `header[3]` (`ITRIAL`)
        // and copies the 5-byte header (`ID1, ID2, track, sector, checksum`) into `HDRS`.
        header[0] = disk->id[0];
        header[1] = disk->id[1];
        header[3] = 0;
        header[4] = header[0] ^ header[1] ^ header[2] ^ header[3];
    } else if (header[0] != disk->id[0] || header[1] != disk->id[1]) {
        // `SECSEK`, `READ`, `WRITE`, and `WVERFY` verify the track's disk ID
        // (`901466-04:LFEAF..LFECF`, `CONTROLLER_8250/cmds:L252..L253`) before `SRCH`.
        result = ORACLE_ID_MISMATCH;
    } else if (!diskimage_sector_offset(image_type(oracle), header[2], header[3], &offset)) {
        result = ORACLE_NO_HEADER;
    } else {
        // `SRCH` (`901466-04:LFED3`, `CONTROLLER_8250/cmds:L412`) stores the
        // expected 4-byte header XOR checksum in `HDRS+4` before matching the sector.
        // Distinguish fresh `SETJOB` invocations from internal `TSTJOB`/`JTSTJB`/`RECOV`
        // retries using `PC` so per-job faults stay latched across double-buffered I/O.
        const uint16_t pc = m6502_pc(&oracle->cpu);
        const bool in_retry = pc >= oracle->image->addrs.tstjob_start && pc < oracle->image->addrs.tstjob_end;
        header[4] = header[0] ^ header[1] ^ header[2] ^ header[3];
        if (operation == ORACLE_SECTOR_SEEK) {
            result = ORACLE_OK;
        } else if (operation == ORACLE_READ) {
            if (in_retry) {
                if (oracle->latched_job_fault[job] != 0u) {
                    result = oracle->latched_job_fault[job];
                } else {
                    memcpy(buffer, disk->bytes + offset, DISKIMAGE_SECTOR_SIZE);
                }
            } else {
                oracle->latched_job_fault[job] = 0u;
                if (disk->fail_read_count > 0u) {
                    if (disk->fail_read_after > 0u) {
                        --disk->fail_read_after;
                        memcpy(buffer, disk->bytes + offset, DISKIMAGE_SECTOR_SIZE);
                    } else {
                        --disk->fail_read_count;
                        result = ORACLE_CHECKSUM;
                        oracle->latched_job_fault[job] = result;
                    }
                } else {
                    memcpy(buffer, disk->bytes + offset, DISKIMAGE_SECTOR_SIZE);
                }
            }
            if (result == ORACLE_OK && job < 4u) {
                oracle->dirty_fmt_mask &= (uint8_t)~(1u << job);
                if (job == 0u) {
                    oracle->dirty_cntlri_buf0 = false;
                }
            }
        } else if (operation == ORACLE_WRITE) {
            if (disk->write_protected) {
                result = ORACLE_WRITE_PROTECT;
            } else if (in_retry) {
                if (oracle->latched_job_fault[job] != 0u) {
                    result = oracle->latched_job_fault[job];
                } else {
                    memcpy(disk->bytes + offset, buffer, DISKIMAGE_SECTOR_SIZE);
                    ++oracle->write_count;
                }
            } else {
                oracle->latched_job_fault[job] = 0u;
                if (disk->fail_write_count > 0u) {
                    if (disk->fail_write_after > 0u) {
                        --disk->fail_write_after;
                        memcpy(disk->bytes + offset, buffer, DISKIMAGE_SECTOR_SIZE);
                        ++oracle->write_count;
                    } else {
                        --disk->fail_write_count;
                        result = ORACLE_VERIFY_ERROR;
                        oracle->latched_job_fault[job] = result;
                    }
                } else {
                    memcpy(disk->bytes + offset, buffer, DISKIMAGE_SECTOR_SIZE);
                    ++oracle->write_count;
                }
            }
        } else if (operation == ORACLE_VERIFY) {
            if (in_retry) {
                if (oracle->latched_job_fault[job] != 0u) {
                    result = oracle->latched_job_fault[job];
                } else if (memcmp(buffer, disk->bytes + offset, DISKIMAGE_SECTOR_SIZE) != 0) {
                    result = ORACLE_VERIFY_ERROR;
                }
            } else {
                oracle->latched_job_fault[job] = 0u;
                if (disk->fail_read_count > 0u) {
                    if (disk->fail_read_after > 0u) {
                        --disk->fail_read_after;
                        if (memcmp(buffer, disk->bytes + offset, DISKIMAGE_SECTOR_SIZE) != 0) {
                            result = ORACLE_VERIFY_ERROR;
                        }
                    } else {
                        --disk->fail_read_count;
                        result = ORACLE_CHECKSUM;
                        oracle->latched_job_fault[job] = result;
                    }
                } else if (memcmp(buffer, disk->bytes + offset, DISKIMAGE_SECTOR_SIZE) != 0) {
                    result = ORACLE_VERIFY_ERROR;
                }
            }
        } else {
            vet(false, "unsupported controller job $%02x in buffer %u", command, job);
        }
    }

    // Store the completion status in `JOBS[job]` (clearing bit 7 marks the job done).
    *sram_byte(oracle, ORACLE_JOB_BASE + job) = result;
}

/** Write `value` through the model's hardware address map and service triggered controller mailboxes. */
void rom_oracle_write(rom_oracle_t* const oracle, uint16_t address, const uint8_t value) {
    // Fold `A15` on 4040 before decoding RIOT RAM, shared SRAM, or RIOT I/O.
    if (oracle->model == DOS_MODEL_4040) {
        address &= 0x7fff;
    }
    if (address < 0x0200) {
        oracle->riot_ram[address & 0xff] = value;
    } else if (address >= 0x1000 && address < 0x5000) {
        const uint16_t physical = address & (uint16_t)~0x0c00u;
        *sram_byte(oracle, address) = value;

        // Advance the post-`JUMPC` `$1000` reset rendezvous when main-CPU RAM
        // diagnostics write `0` to `$1000` (once on 4040 `TABJMP`/`RAMTST`, twice
        // on MPI `RAMTST` + `CTEST1` matching `CONTROLLER_8250/main:RESET1`).
        if (physical == ORACLE_CONTROLLER_FLAG && value == 0 && oracle->controller_reset_signals != 0) {
            if (--oracle->controller_reset_signals == 0) {
                controller_ready(oracle);
            } else {
                *sram_byte(oracle, ORACLE_CONTROLLER_FLAG) = oracle->controller_reset_signals;
            }
        }

        // Intercept active controller jobs (`bit 7 == 1`) only while the
        // controller is not parked for main-CPU RAM diagnostics.
        if (oracle->controller_reset_signals == 0 && physical >= ORACLE_JOB_BASE &&
            physical < ORACLE_JOB_BASE + ROM_ORACLE_JOB_COUNT && (value & 0x80) != 0) {
            controller_job(oracle, physical - ORACLE_JOB_BASE, value);
        }

        // Acknowledge DOS 2.7 `MOVHED` micro-step requests at `PHASE` (`$10A1..$10A2`)
        // so track-offset error recovery (`RECOV`) does not spin forever at `MH10`.
        if (oracle->controller_reset_signals == 0 && oracle->model != DOS_MODEL_4040 && physical >= ORACLE_PHASE_BASE &&
            physical < ORACLE_PHASE_BASE + 2) {
            *sram_byte(oracle, address) = 0;
        }
    } else {
        // Store RIOT port latches/DDRs and ignore writes to read-only ROM or open bus.
        const uint16_t io = address & (uint16_t)~0x0d60u;
        if (io >= 0x0200 && io <= 0x029f && (io & 0x60) == 0) {
            oracle->riot_io[(io >> 7) & 1][io & 0x1f] = value;
        }
    }
}

/** Bind or unbind raw disk-image bytes for `drive` (`0` or `1`) and seed its 2-byte disk ID. */
void rom_oracle_mount(rom_oracle_t* const oracle, const unsigned int drive, uint8_t* const bytes, const size_t size,
                      const bool write_protected) {
    // Validate slot index and exact container byte length before updating the binding.
    vet(drive < count_of(oracle->disk), "invalid drive index %u", drive);
    vet(bytes == NULL ? size == 0 : size == diskimage_size(image_type(oracle)), "invalid disk image size %zu", size);
    rom_oracle_disk_t* const disk = &oracle->disk[drive];
    *disk = (rom_oracle_disk_t){.bytes = bytes, .size = size, .write_protected = write_protected};

    // Seed the controller's physical header ID from `18/0` offset `162..163` (D64)
    // or `39/0` offset `24..25` (D80/D82) so pre-populated images can be read directly.
    if (bytes != NULL) {
        uint32_t offset;
        const bool d64 = oracle->model == DOS_MODEL_4040;
        const bool valid = diskimage_sector_offset(image_type(oracle), d64 ? 18 : 39, 0, &offset);
        vet(valid, "header sector offset invalid");
        memcpy(disk->id, bytes + offset + (d64 ? 162 : 24), sizeof(disk->id));
    }
}

/** Prefetch `entry` and step the 6502 until `stop`, the ROM idle loop, or `budget` ticks. */
rom_oracle_result_t rom_oracle_run(rom_oracle_t* const oracle, const uint16_t entry, const uint16_t stop,
                                   const unsigned int budget) {
    // Prime `m6502.h` with a synthetic `M6502_SYNC` opcode fetch at `entry`.
    oracle->pins = M6502_SYNC;
    M6502_SET_ADDR(oracle->pins, entry);
    M6502_SET_DATA(oracle->pins, rom_oracle_read(oracle, entry));
    m6502_set_pc(&oracle->cpu, entry);
    const uint16_t idle = oracle->image->addrs.idle_loop;

    // Advance one clock cycle at a time, halting before executing `stop` or `idle`.
    // Reset `tick` on bounded sector writes (`<= 4500`, covering a full 4,166-sector D82
    // `COPY`/`DUPLICATE`) while still catching zero-write infinite loops in `budget` ticks.
    unsigned int last_writes = oracle->write_count;
    unsigned int write_extensions = 0u;
    bool seen_idle = false;
    for (unsigned int tick = 0; tick < budget; ++tick) {
        oracle->pins = m6502_tick(&oracle->cpu, oracle->pins);
        ++oracle->cycles;
        const uint16_t address = M6502_GET_ADDR(oracle->pins);
        if ((oracle->pins & M6502_SYNC) != 0) {
            if (address == stop) {
                oracle->last_result = ROM_ORACLE_RETURNED;
                return oracle->last_result;
            }
            if (address == idle) {
                if (seen_idle) {
                    oracle->last_result = ROM_ORACLE_IDLE;
                    return oracle->last_result;
                }
                seen_idle = true;
            }
        }
        if ((oracle->pins & M6502_RW) != 0) {
            M6502_SET_DATA(oracle->pins, rom_oracle_read(oracle, address));
        } else {
            rom_oracle_write(oracle, address, M6502_GET_DATA(oracle->pins));
            if (oracle->write_count != last_writes && write_extensions < 4500u) {
                last_writes = oracle->write_count;
                ++write_extensions;
                tick = 0u;
            }
        }
    }
    oracle->last_result = ROM_ORACLE_BUDGET_EXHAUSTED;
    return oracle->last_result;
}

/** Call pre-resolved ROM address `entry` using a synthetic `JSR` stack frame returning to `ORACLE_RETURN_TRAP`. */
rom_oracle_result_t rom_oracle_call_addr(rom_oracle_t* const oracle, const uint16_t entry) {
    // Push `ORACLE_RETURN_TRAP - 1` onto the mirrored `$0100` stack just like `JSR`
    // so `RTS` increments `PC` to `ORACLE_RETURN_TRAP` and halts before executing it.
    uint8_t stack = m6502_s(&oracle->cpu);
    rom_oracle_write(oracle, ORACLE_STACK_BASE | stack--, (ORACLE_RETURN_TRAP - 1) >> 8);
    rom_oracle_write(oracle, ORACLE_STACK_BASE | stack--, (ORACLE_RETURN_TRAP - 1) & 0xff);
    m6502_set_s(&oracle->cpu, stack);
    return rom_oracle_run(oracle, entry, ORACLE_RETURN_TRAP, ROM_ORACLE_MAX_CYCLES);
}

/** Call ROM subroutine `name` using a synthetic `JSR` stack frame returning to `ORACLE_RETURN_TRAP`. */
rom_oracle_result_t rom_oracle_call(rom_oracle_t* const oracle, const char* const name) {
    return rom_oracle_call_addr(oracle, rom_oracle_symbol(oracle, name));
}

/** Reset RAM/RIOT state, seed controller mode bytes, and execute `DIAGOK` or `BEGIN` to idle. */
rom_oracle_result_t rom_oracle_boot(rom_oracle_t* const oracle) {
    // Clear RIOT and SRAM state while configuring idle-high `IEEEDI` (`0xFF`,
    // which prevents DOS 2.7 `utlodr:BOOT` from entering its factory boot-clip loop)
    // and the RIOT DDRs normally initialized in `DSKINT` before `DIAGOK`.
    memset(oracle->riot_ram, 0, sizeof(oracle->riot_ram));
    memset(oracle->sram, 0, sizeof(oracle->sram));
    memset(oracle->riot_io, 0, sizeof(oracle->riot_io));
    memset(oracle->latched_job_fault, 0, sizeof(oracle->latched_job_fault));
    memset(oracle->pending_wpsw, 0, sizeof(oracle->pending_wpsw));
    oracle->dirty_fmt_mask = 0u;
    oracle->dirty_cntlri_buf0 = false;
    memset(oracle->dos27_fmt_ts, 0, sizeof(oracle->dos27_fmt_ts));
    oracle->dos27_fmt_tlgap = 0u;
    oracle->ieeedi = 0xff;
    oracle->riot_io[0][3] = 0xff;
    oracle->riot_io[1][1] = 0x1f;
    oracle->riot_io[1][3] = 0x38;

    // Initialize the NMOS 6502 with BCD enabled (used by `erproc:HEXDEC`), mark
    // the controller ready, and run `DIAGOK` (4040) or `BEGIN` (8050/8250) to idle.
    oracle->pins = m6502_init(&oracle->cpu, &(m6502_desc_t){.bcd_disabled = false});
    oracle->controller_reset_signals = 0;
    controller_ready(oracle);
    return rom_oracle_run(oracle, oracle->image->addrs.boot_entry, ORACLE_RETURN_TRAP, ROM_ORACLE_MAX_CYCLES);
}

/** Apply the `ATNIRQ` `CMDNUM = $FF` reset performed by DOS 2.7 (`DOS_8250/ieee:6-7`). */
static void atn_begin(rom_oracle_t* const oracle) {
    // 4040 `ATNIRQ` leaves `CMDNUM` untouched, whereas DOS 2.7 resets `CMDNUM`
    // to `$FF` on every ATN sequence so `VAL` (`0`, also written by `OPEN`)
    // never leaks into `JERROR` or `BAMOU1` during later bus operations.
    if (oracle->model != DOS_MODEL_4040) {
        rom_oracle_write(oracle, oracle->image->addrs.cmdnum, 0xff);
        for (unsigned int d = 0u; d < 2u; ++d) {
            if (oracle->pending_wpsw[d]) {
                oracle->pending_wpsw[d] = false;
                rom_oracle_write(oracle, (uint16_t)(oracle->image->addrs.wpsw + d), 1u);
            }
        }
    }
}

/** Address the drive as an IEEE-488 listener with `SECOND` (`0x60 | sa`) or `OPEN` (`0xF0 | sa`). */
void rom_oracle_listen(rom_oracle_t* const oracle, const uint8_t command) {
    const uint8_t group = command & 0xf0u;
    vet(group == ORACLE_SECOND || group == ORACLE_OPEN, "unsupported listen command $%02x", command);
    const rom_oracle_addrs_t* const addrs = &oracle->image->addrs;
    atn_begin(oracle);
    rom_oracle_write(oracle, addrs->lsnact, (uint8_t)(0x28u | oracle->unit_id));
    rom_oracle_write(oracle, addrs->tlkact, 0);
    rom_oracle_write(oracle, addrs->adrsed, 0x20);
    rom_oracle_write(oracle, addrs->orgsa, command);
    rom_oracle_write(oracle, addrs->sa, command & 0x0fu);
}

/** Deliver one byte to the currently addressed listener (`ieee:LSN10..LSN40`). */
bool rom_oracle_listen_put(rom_oracle_t* const oracle, const uint8_t byte, const bool eoi) {
    const rom_oracle_addrs_t* const addrs = &oracle->image->addrs;
    if (rom_oracle_read(oracle, addrs->lsnact) == 0) {
        return false;
    }

    // Mirror `LSN10..LSN25`: check `FNDWCH` + `RDYLST` (`SA 0..15`), fall back to
    // `ORGSA == $F0 | sa` (`OPEN`), or sink bytes on unopened `SA == 1` (`SAVE`).
    const rom_oracle_result_t find = rom_oracle_call_addr(oracle, addrs->fndwch);
    vet(find != ROM_ORACLE_BUDGET_EXHAUSTED, "FNDWCH exhausted cycle budget");
    bool ready =
        find == ROM_ORACLE_RETURNED && (m6502_p(&oracle->cpu) & M6502_CF) == 0 &&
        (rom_oracle_read(oracle, addrs->chnrdy + rom_oracle_read(oracle, addrs->lindx)) & ORACLE_READY_LISTEN) != 0;
    if (!ready && (rom_oracle_read(oracle, addrs->orgsa) & 0xf0u) == ORACLE_OPEN) {
        ready = true;
    }
    if (!ready) {
        return rom_oracle_read(oracle, addrs->sa) == 1u;
    }

    // Store `DATA` and `EOIFLG` (`0` = EOI, `0x20` = non-EOI) and execute `PUT`.
    // Note `LSN30..LSN40` completes the bus handshake before `JSR PUT`; if `PUT`
    // unwinds to `IDLE` via `CMDERR`, this byte was accepted (`true`) and `LISTEN`
    // exits to `IDLE` (`lsnact = 0`) until the next `ATN` selection.
    rom_oracle_write(oracle, addrs->data, byte);
    rom_oracle_write(oracle, addrs->eoiflg, eoi ? 0 : 0x20);
    const rom_oracle_result_t result = rom_oracle_call_addr(oracle, addrs->put);
    vet(result != ROM_ORACLE_BUDGET_EXHAUSTED, "PUT exhausted cycle budget");
    if (result == ROM_ORACLE_IDLE) {
        rom_oracle_write(oracle, addrs->lsnact, 0);
    }
    return true;
}

/** Execute `UNLISTEN` (`$3F`) and step `IDLE`/`VIDLE` (`ieee:ATN50..ATN70`). */
rom_oracle_result_t rom_oracle_unlisten(rom_oracle_t* const oracle) {
    const rom_oracle_addrs_t* const addrs = &oracle->image->addrs;
    atn_begin(oracle);
    rom_oracle_write(oracle, addrs->lsnact, 0);
    rom_oracle_write(oracle, addrs->adrsed, 0);
    return rom_oracle_run(oracle, addrs->idle_entry, ORACLE_RETURN_TRAP, ROM_ORACLE_MAX_CYCLES);
}

/** Address the drive as an IEEE-488 talker on `secondary` (`0..15`). */
void rom_oracle_talk(rom_oracle_t* const oracle, const uint8_t secondary) {
    vet(secondary <= ORACLE_STATUS_SA, "invalid talk secondary %u", secondary);
    const rom_oracle_addrs_t* const addrs = &oracle->image->addrs;
    atn_begin(oracle);
    rom_oracle_write(oracle, addrs->lsnact, 0);
    rom_oracle_write(oracle, addrs->tlkact, (uint8_t)(0x48u | oracle->unit_id));
    rom_oracle_write(oracle, addrs->adrsed, 0x20);
    rom_oracle_write(oracle, addrs->orgsa, ORACLE_SECOND | secondary);
    rom_oracle_write(oracle, addrs->sa, secondary);
}

/** Latch one prepared byte and EOI state from the currently addressed talker and advance `GET`. */
bool rom_oracle_talk_get(rom_oracle_t* const oracle, uint8_t* const byte, bool* const eoi) {
    const rom_oracle_addrs_t* const addrs = &oracle->image->addrs;
    if (rom_oracle_read(oracle, addrs->tlkact) == 0) {
        return false;
    }

    // Mirror `ieee:TALK` (`TALK..TLK10`) by resolving `LINDX` via `FNDRCH` (which
    // maps `SA == 15` to `ERRCHN` while keeping `SA = 15` for `GETERC`) and
    // requiring `TALKER` (`bit 7`) in `CHNRDY[LINDX]`.
    const rom_oracle_result_t find = rom_oracle_call_addr(oracle, addrs->fndrch);
    vet(find != ROM_ORACLE_BUDGET_EXHAUSTED, "FNDRCH exhausted cycle budget");
    if (find != ROM_ORACLE_RETURNED || (m6502_p(&oracle->cpu) & M6502_CF) != 0) {
        return false;
    }
    const uint8_t index = rom_oracle_read(oracle, addrs->lindx);
    const uint8_t ready = rom_oracle_read(oracle, addrs->chnrdy + index);
    if ((ready & ORACLE_READY_TALK) == 0) {
        return false;
    }

    // Capture `CHNDAT[LINDX]` and `!(CHNRDY[LINDX] & EOISND)` (`TLK10`) before
    // calling `GET` (`TLK30`), failing explicitly if `GET` stalls.
    const uint8_t sa = rom_oracle_read(oracle, addrs->sa);
    *byte = rom_oracle_read(oracle, addrs->chndat + index);
    *eoi = (ready & ORACLE_EOI_NOT_SENT) == 0;
    const rom_oracle_result_t result = rom_oracle_call_addr(oracle, addrs->get);
    vet(result != ROM_ORACLE_BUDGET_EXHAUSTED, "GET exhausted cycle budget on SA %u", sa);
    if (result == ROM_ORACLE_IDLE) {
        rom_oracle_write(oracle, addrs->tlkact, 0);
    }
    return true;
}

/** Stream `OPEN` or channel-15 command bytes through `LISTEN` and dispatch via `UNLISTEN`. */
rom_oracle_result_t rom_oracle_command(rom_oracle_t* const oracle, const uint8_t secondary, const bool open,
                                       const uint8_t* const bytes, const size_t length) {
    vet(secondary <= ORACLE_STATUS_SA && (open || secondary == ORACLE_STATUS_SA),
        "invalid command secondary %u (open=%d)", secondary, open);
    rom_oracle_listen(oracle, (open ? ORACLE_OPEN : ORACLE_SECOND) | secondary);
    for (size_t i = 0; i < length; ++i) {
        if (!rom_oracle_listen_put(oracle, bytes[i], i + 1 == length)) {
            return oracle->last_result;
        }
    }
    return rom_oracle_unlisten(oracle);
}

/** Address `SECOND secondary` (`0..14`) and deliver one `LISTEN` byte. */
bool rom_oracle_put(rom_oracle_t* const oracle, const uint8_t secondary, const uint8_t byte, const bool eoi) {
    vet(secondary < ORACLE_STATUS_SA, "invalid data secondary %u", secondary);
    rom_oracle_listen(oracle, ORACLE_SECOND | secondary);
    return rom_oracle_listen_put(oracle, byte, eoi);
}

/** Address `TALK` `SECOND secondary` (`0..15`) and consume one prepared byte. */
bool rom_oracle_get(rom_oracle_t* const oracle, const uint8_t secondary, uint8_t* const byte, bool* const eoi) {
    rom_oracle_talk(oracle, secondary);
    return rom_oracle_talk_get(oracle, byte, eoi);
}

/** Run `close:CLOSE` for `secondary` (`0..15`) as invoked under ATN by `ieee:DCDE70`, followed by `IDLE`. */
rom_oracle_result_t rom_oracle_close(rom_oracle_t* const oracle, const uint8_t secondary) {
    vet(secondary <= ORACLE_STATUS_SA, "invalid close secondary %u", secondary);
    const rom_oracle_addrs_t* const addrs = &oracle->image->addrs;
    atn_begin(oracle);
    // `DOS_4040/ieee#L48-L77` and `DOS_8250/ieee#L50-L78`: `DCDE70` executes `JSR CLOSE`
    // while `LSNACT == $28 | unit` (`DCDE40`) prior to the trailing `UNLISTEN`.
    rom_oracle_write(oracle, addrs->lsnact, (uint8_t)(0x28u | oracle->unit_id));
    rom_oracle_write(oracle, addrs->tlkact, 0);
    rom_oracle_write(oracle, addrs->adrsed, 0x20);
    rom_oracle_write(oracle, addrs->orgsa, ORACLE_CLOSE | secondary);
    rom_oracle_write(oracle, addrs->sa, secondary);
    const rom_oracle_result_t res = rom_oracle_call_addr(oracle, addrs->close);
    if (res != ROM_ORACLE_RETURNED) {
        if (res == ROM_ORACLE_IDLE) {
            rom_oracle_write(oracle, addrs->lsnact, 0);
            rom_oracle_write(oracle, addrs->adrsed, 0);
        }
        return res;
    }
    return rom_oracle_unlisten(oracle);
}
