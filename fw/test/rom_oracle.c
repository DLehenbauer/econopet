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

/** Maximum 6504 controller ticks per job (`~120M` covers a full 154-track D82 `FORMAT`). */
#define ORACLE_FDC_MAX_STEPS 140000000u

/** Cached ROM bytes, static ACME symbol slice, and pre-resolved core addresses for one ROM family. */
struct rom_oracle_image_s {
    /** Directory path from which the ROM chips were loaded. */
    char directory[4096];
    /** Concatenated main-DOS ROM chip bytes (`$D000..$FFFF` on 4040, `$C000..$FFFF` on 8050/8250). */
    uint8_t rom[ROM_ORACLE_ROM_SIZE];
    /** 1 KiB 6504 controller RRIOT/MIOT ROM (`901466-04.bin` on 4040, `901869-01.bin` on 8050/8250). */
    uint8_t fdc_rom[ROM_ORACLE_FDC_ROM_SIZE];
    /** Lowest CPU address mapped to `rom[0]`. */
    uint16_t rom_start;
    /** Sorted static ACME symbol table from `rom_oracle_symbols.h`. */
    const rom_oracle_symbol_t* symbols;
    /** Number of entries in `symbols`. */
    size_t symbol_count;
    /** Pre-resolved addresses for hot ROM routines and zero-page/RAM variables. */
    rom_oracle_addrs_t addrs;
    /** True once `rom`, `fdc_rom`, `symbols`, and `addrs` have been loaded and validated. */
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

/** Return true if `value` equals the captured 6504 upload residue byte at `(buf_index, offset)`. */
bool rom_oracle_is_fmt_residue_byte(const rom_oracle_t* const oracle, const unsigned int buf_index,
                                    const uint8_t offset, const uint8_t value) {
    if (oracle == NULL || buf_index >= 4u || (oracle->page_is_6504_upload & (1u << buf_index)) == 0u) {
        return false;
    }
    return value == oracle->upload_snapshot[buf_index][offset];
}

/** Record `oracle`'s active 6504-uploaded buffer snapshots into `*prov` when a sector is written. */
void rom_oracle_record_tail_prov(const rom_oracle_t* const oracle, rom_oracle_tail_prov_t* const prov) {
    if (oracle == NULL || prov == NULL || oracle->page_is_6504_upload == 0u) {
        return;
    }
    for (unsigned int b = 0u; b < 4u; ++b) {
        if ((oracle->page_is_6504_upload & (1u << b)) == 0u) {
            continue;
        }
        bool non_zero = false;
        for (unsigned int off = 0u; off < DISKIMAGE_SECTOR_SIZE; ++off) {
            if (oracle->upload_snapshot[b][off] != 0u) {
                non_zero = true;
                break;
            }
        }
        if (!non_zero) {
            continue;
        }
        prov->active = true;
        for (unsigned int off = 0u; off < DISKIMAGE_SECTOR_SIZE; ++off) {
            const uint8_t v = oracle->upload_snapshot[b][off];
            prov->allowed[off][v >> 3u] |= (uint8_t)(1u << (v & 7u));
        }
    }
}

/** Return true if `value` matches recorded 6504 upload residue provenance `prov` at `offset`. */
bool rom_oracle_matches_tail_prov(const rom_oracle_t* const oracle, const rom_oracle_tail_prov_t* const prov,
                                  const uint8_t offset, const uint8_t value) {
    (void)oracle;
    if (prov == NULL || !prov->active) {
        return false;
    }
    return (prov->allowed[offset][value >> 3u] & (uint8_t)(1u << (value & 7u))) != 0u;
}

/** Load and RM10-verify one ROM family (`0` = 4040, `1` = 8250) and its 6504 controller ROM from `directory`. */
static const rom_oracle_image_t* load_family_image(const char* const directory, const bool is_4040) {
    static const char* const chips_4040[3] = {"901468-14.bin", "901468-15.bin", "901468-16.bin"};
    static const char* const chips_8250[2] = {"901887-01.bin", "901888-01.bin"};
    const char* const fdc_chip_name = is_4040 ? "901466-04.bin" : "901869-01.bin";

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

    // Load and checksum-verify the 1 KiB 6504 controller RRIOT/MIOT ROM (`$FC00..$FFFF`).
    {
        char fdc_path[4096];
        const int fdc_len = snprintf(fdc_path, sizeof(fdc_path), "%s/%s", directory, fdc_chip_name);
        vet(fdc_len >= 0 && (size_t)fdc_len < sizeof(fdc_path), "FDC ROM binary path overflow");
        FILE* const fdc_bin = fopen(fdc_path, "rb");
        vet(fdc_bin != NULL, "missing 6504 controller ROM %s (run .devcontainer/download.sh)", fdc_path);
        const size_t read_fdc = fread(image->fdc_rom, 1, ROM_ORACLE_FDC_ROM_SIZE, fdc_bin);
        const int fdc_eof = fgetc(fdc_bin);
        fclose(fdc_bin);
        vet(read_fdc == ROM_ORACLE_FDC_ROM_SIZE && fdc_eof == EOF, "invalid FDC ROM size in %s", fdc_path);
        vet(rm10_chip_checksum(image->fdc_rom, ROM_ORACLE_FDC_ROM_SIZE) == 0xfcu,
            "FDC ROM checksum mismatch in %s", fdc_path);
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

/** Return the 6504 controller idle-loop entry address (`$FC54` on 4040, `$FC17` on 8050/8250). */
static uint16_t fdc_idle_addr(const rom_oracle_t* const oracle) {
    return oracle->model == DOS_MODEL_4040 ? 0xfc54u : 0xfc17u;
}

/** Return the 6504 `$0400` reset-wait loop address (`$FC04` on 4040, `$FC09` on 8050/8250). */
static uint16_t fdc_reset_wait_addr(const rom_oracle_t* const oracle) {
    return oracle->model == DOS_MODEL_4040 ? 0xfc04u : 0xfc09u;
}

/** Return the currently selected drive (`0` or `1`) on the 6530 RRIOT/MIOT Port B bit 0. */
static unsigned int fdc_selected_drive(const rom_oracle_t* const oracle) {
    return (oracle->rriot_orb & oracle->rriot_ddrb) & 1u;
}

/** Return true if spindle motor for `drive` (`0` or `1`) is active (`VIA PB5/PB4 == 0`). */
static bool fdc_motor_on(const rom_oracle_t* const oracle, const unsigned int drive) {
    const uint8_t out = (uint8_t)((oracle->via_orb & oracle->via_ddrb) | (uint8_t)~oracle->via_ddrb);
    const uint8_t mask = drive == 0u ? 0x20u : 0x10u;
    return (out & mask) == 0u;
}

/** Compute the logical 1-based track number under `drive`'s active head, or `0` if unaddressable. */
static uint8_t fdc_logical_track(const rom_oracle_t* const oracle, const unsigned int drive) {
    if (oracle->model == DOS_MODEL_4040) {
        return (uint8_t)(oracle->head_step_pos[drive] / 2u);
    }
    const uint8_t cyl = oracle->head_step_pos[drive];
    const uint8_t pb = (uint8_t)((oracle->rriot_orb & oracle->rriot_ddrb) | (0x10u & (uint8_t)~oracle->rriot_ddrb));
    const bool side1 = (pb & 0x10u) == 0u;
    if (!side1) {
        return cyl;
    }
    if (oracle->model == DOS_MODEL_8050) {
        return 0u;
    }
    return (uint8_t)(cyl + 77u);
}

/** Advance physical stepper mechanics when `VIA PB` coil phases change while a drive motor is spinning. */
static void fdc_update_steppers(rom_oracle_t* const oracle) {
    const uint8_t pb_out = (uint8_t)((oracle->via_orb & oracle->via_ddrb) | (uint8_t)~oracle->via_ddrb);
    for (unsigned int d = 0u; d < 2u; ++d) {
        const uint8_t phase = (pb_out >> (d == 0u ? 2u : 0u)) & 0x03u;
        const uint8_t old = oracle->last_stepper_phase[d];
        if (phase == old) {
            continue;
        }
        if ((pb_out & (d == 0u ? 0x20u : 0x10u)) == 0u) {
            int delta = 0;
            if (oracle->model == DOS_MODEL_4040) {
                // Shugart SA-390 4-phase binary stepper (`c2040fdc.cpp:stp_w`): 2 half-steps per track.
                const uint8_t diff = (uint8_t)((phase - old) & 0x03u);
                if (diff == 1u) {
                    delta = 1;
                } else if (diff == 3u) {
                    delta = -1;
                }
                const int min_pos = 2;
                const int max_pos = 70;
                int pos = (int)oracle->head_step_pos[d] + delta;
                if (pos < min_pos) {
                    pos = min_pos;
                } else if (pos > max_pos) {
                    pos = max_pos;
                }
                oracle->head_step_pos[d] = (uint8_t)pos;
            } else {
                // MPI 100-TPI 2-bit Gray-code stepper (`c8050fdc.cpp:stp_w`): 1 step per cylinder.
                if ((old == 0u && phase == 1u) || (old == 1u && phase == 3u) || (old == 3u && phase == 2u) ||
                    (old == 2u && phase == 0u)) {
                    delta = 1;
                } else if ((old == 0u && phase == 2u) || (old == 2u && phase == 3u) || (old == 3u && phase == 1u) ||
                           (old == 1u && phase == 0u)) {
                    delta = -1;
                }
                int cyl = (int)oracle->head_step_pos[d] + delta;
                if (cyl < 1) {
                    cyl = 1;
                } else if (cyl > 77) {
                    cyl = 77;
                }
                oracle->head_step_pos[d] = (uint8_t)cyl;
            }
        }
        oracle->last_stepper_phase[d] = phase;
    }
}

/** Commit any newly written GCR sector blocks on `oracle->trk_data[drv]` back to `disk[drv].bytes`. */
static void fdc_commit_written_flux_drv(rom_oracle_t* const oracle, const unsigned int drv) {
    if (!oracle->trk_valid[drv] || !oracle->trk_has_writes[drv] || oracle->trk_len[drv] == 0u) {
        return;
    }
    oracle->trk_has_writes[drv] = false;
    rom_oracle_disk_t* const disk = &oracle->disk[drv];
    const uint8_t logical = oracle->trk_logical[drv];
    if (disk->bytes == NULL || disk->write_protected || logical == 0u) {
        return;
    }

    const diskimage_type_t type = image_type(oracle);
    unsigned int max_secs = 0u;
    if (!diskimage_track_sectors(type, logical, &max_secs)) {
        return;
    }

    // Locate all valid `$08` header + `$07` data block pairs whose `$07` marker was written in this gate window.
    bool found_sec[32] = {false};
    uint16_t data_pos_by_sec[32] = {0};
    uint8_t id0_by_sec[32] = {0};
    uint8_t id1_by_sec[32] = {0};
    const uint16_t len = oracle->trk_len[drv];
    uint8_t* const tdata = oracle->trk_data[drv];
    const uint8_t* const tsync = oracle->trk_sync[drv];
    const uint8_t* const twr = oracle->trk_written[drv];

    for (uint16_t p = 0u; p < len; ++p) {
        const bool is_sync = (tsync[p >> 3u] & (1u << (p & 7u))) != 0u;
        const uint16_t prev = p == 0u ? (uint16_t)(len - 1u) : (uint16_t)(p - 1u);
        const bool prev_sync = (tsync[prev >> 3u] & (1u << (prev & 7u))) != 0u;
        if (!prev_sync || is_sync || tdata[p] != 0x08u) {
            continue;
        }

        const uint8_t h_chk = tdata[(p + 1u) % len];
        const uint8_t h_sec = tdata[(p + 2u) % len];
        const uint8_t h_trk = tdata[(p + 3u) % len];
        const uint8_t h_id1 = tdata[(p + 4u) % len];
        const uint8_t h_id0 = tdata[(p + 5u) % len];
        if ((h_chk ^ h_sec ^ h_trk ^ h_id1 ^ h_id0) != 0u || h_trk != logical || h_sec >= max_secs) {
            continue;
        }

        // Advance past GAP1 (`<= 40` bytes) to the following data block SYNC + `$07` marker.
        uint16_t scan = (uint16_t)((p + 6u) % len);
        bool saw_dsync = false;
        uint16_t d7_pos = 0xffffu;
        for (unsigned int k = 0u; k < 48u; ++k) {
            const bool sbit = (tsync[scan >> 3u] & (1u << (scan & 7u))) != 0u;
            if (sbit) {
                saw_dsync = true;
            } else if (saw_dsync) {
                if (tdata[scan] == 0x07u) {
                    d7_pos = scan;
                }
                break;
            }
            scan = (uint16_t)((scan + 1u) % len);
        }
        if (d7_pos == 0xffffu || (twr[d7_pos >> 3u] & (1u << (d7_pos & 7u))) == 0u) {
            continue;
        }

        uint8_t xor_sum = 0u;
        for (unsigned int b = 0u; b < DISKIMAGE_SECTOR_SIZE; ++b) {
            xor_sum ^= tdata[(d7_pos + 1u + b) % len];
        }
        const uint8_t d_chk = tdata[(d7_pos + 1u + DISKIMAGE_SECTOR_SIZE) % len];
        if (xor_sum != d_chk) {
            continue;
        }
        found_sec[h_sec] = true;
        data_pos_by_sec[h_sec] = (uint16_t)((d7_pos + 1u) % len);
        id0_by_sec[h_sec] = h_id0;
        id1_by_sec[h_sec] = h_id1;
    }

    // Apply written sectors in ascending sector order, modeling magnetic bad-spot verify faults when armed.
    for (unsigned int s = 0u; s < max_secs; ++s) {
        if (!found_sec[s]) {
            continue;
        }
        uint32_t sec_off = 0u;
        vet(diskimage_sector_offset(type, logical, s, &sec_off), "invalid written sector %u/%u", logical, s);
        const uint16_t dpos = data_pos_by_sec[s];

        if (oracle->active_fdc_op == ORACLE_EXEC) {
            if (!oracle->fmt_sector_counted[logical][s]) {
                oracle->fmt_sector_counted[logical][s] = true;
                if (!oracle->fmt_fault_latched && disk->fail_write_count > 0u) {
                    if (disk->fail_write_after > 0u) {
                        --disk->fail_write_after;
                    } else {
                        --disk->fail_write_count;
                        oracle->fmt_fault_latched = true;
                        oracle->fmt_fault_trk = logical;
                        oracle->fmt_fault_sec = (uint8_t)s;
                    }
                }
            }
            if (oracle->fmt_fault_latched && logical == oracle->fmt_fault_trk) {
                if (s == oracle->fmt_fault_sec) {
                    tdata[dpos] ^= 0xffu;
                }
                if (s >= oracle->fmt_fault_sec) {
                    continue;
                }
            }
            for (unsigned int b = 0u; b < DISKIMAGE_SECTOR_SIZE; ++b) {
                disk->bytes[sec_off + b] = tdata[(dpos + b) % len];
            }
            if (logical == 1u && s == 0u) {
                disk->id[0] = id0_by_sec[s];
                disk->id[1] = id1_by_sec[s];
            }
        } else {
            if (oracle->active_fdc_job < ROM_ORACLE_JOB_COUNT &&
                oracle->latched_job_fault[oracle->active_fdc_job] == ORACLE_VERIFY_ERROR) {
                tdata[dpos] ^= 0xffu;
                continue;
            }
            for (unsigned int b = 0u; b < DISKIMAGE_SECTOR_SIZE; ++b) {
                disk->bytes[sec_off + b] = tdata[(dpos + b) % len];
            }
            ++oracle->write_count;
        }
    }
}

/** Commit any newly written GCR sector blocks across both drive platters (`0..1`). */
static void fdc_commit_written_flux(rom_oracle_t* const oracle) {
    fdc_commit_written_flux_drv(oracle, 0u);
    fdc_commit_written_flux_drv(oracle, 1u);
}

/** Materialize `drv`'s active rotational track buffer from `disk[drv].bytes` when track/zone/mount changes. */
static void fdc_ensure_track(rom_oracle_t* const oracle) {
    const unsigned int drv = fdc_selected_drive(oracle);
    const uint8_t logical = fdc_logical_track(oracle, drv);
    const uint8_t zone = (uint8_t)(((oracle->rriot_orb & oracle->rriot_ddrb) >> 1u) & 0x03u);
    const uint32_t mgen = oracle->disk_mount_gen[drv];

    if (oracle->trk_valid[drv] && oracle->trk_logical[drv] == logical && oracle->trk_zone[drv] == zone &&
        oracle->trk_mount_gen[drv] == mgen) {
        return;
    }

    fdc_commit_written_flux_drv(oracle, drv);

    const uint16_t len = (uint16_t)((oracle->model == DOS_MODEL_4040 ? 80000u : 120000u) / (16u - zone));
    vet(len <= ROM_ORACLE_MAX_TRACK_BYTES, "track byte length %u exceeds capacity", len);
    oracle->trk_len[drv] = len;
    oracle->trk_pos[drv] = 0u;
    oracle->trk_logical[drv] = logical;
    oracle->trk_zone[drv] = zone;
    oracle->trk_mount_gen[drv] = mgen;
    oracle->trk_valid[drv] = true;
    oracle->trk_has_writes[drv] = false;
    oracle->fdc_on_sync = false;
    oracle->fault_read_idx = 0u;
    memset(oracle->trk_data[drv], 0x55, len);
    memset(oracle->trk_sync[drv], 0, sizeof(oracle->trk_sync[drv]));
    memset(oracle->trk_written[drv], 0, sizeof(oracle->trk_written[drv]));

    const rom_oracle_disk_t* const disk = &oracle->disk[drv];
    const diskimage_type_t type = image_type(oracle);
    unsigned int secs = 0u;
    if (disk->bytes == NULL || logical == 0u || !diskimage_track_sectors(type, logical, &secs)) {
        return;
    }

    uint8_t* const tdata = oracle->trk_data[drv];
    uint8_t* const tsync = oracle->trk_sync[drv];
    const uint16_t stride = (uint16_t)(len / secs);
    for (unsigned int sec = 0u; sec < secs; ++sec) {
        uint32_t off = 0u;
        vet(diskimage_sector_offset(type, logical, sec, &off), "invalid sector offset %u/%u", logical, sec);
        uint16_t p = (uint16_t)(sec * stride);
        for (unsigned int k = 0u; k < 5u; ++k) {
            tdata[p] = 0xffu;
            tsync[p >> 3u] |= (uint8_t)(1u << (p & 7u));
            ++p;
        }
        const uint8_t id0 = disk->id[0];
        const uint8_t id1 = disk->id[1];
        tdata[p++] = 0x08u;
        tdata[p++] = (uint8_t)(id0 ^ id1 ^ logical ^ sec);
        tdata[p++] = (uint8_t)sec;
        tdata[p++] = logical;
        tdata[p++] = id1;
        tdata[p++] = id0;
        tdata[p++] = 0x0fu;
        tdata[p++] = 0x0fu;
        p = (uint16_t)(p + (oracle->model == DOS_MODEL_4040 ? 9u : 18u));
        for (unsigned int k = 0u; k < 5u; ++k) {
            tdata[p] = 0xffu;
            tsync[p >> 3u] |= (uint8_t)(1u << (p & 7u));
            ++p;
        }
        tdata[p++] = 0x07u;
        uint8_t data_xor = 0u;
        for (unsigned int b = 0u; b < DISKIMAGE_SECTOR_SIZE; ++b) {
            const uint8_t v = disk->bytes[off + b];
            tdata[p++] = v;
            data_xor ^= v;
        }
        tdata[p++] = data_xor;
        tdata[p++] = 0x00u;
        tdata[p++] = 0x00u;
    }

    // Position 1 sector ahead of `hdr[3]` so `HEADER` (`$FE82`/`$FE5A`) reads `(hdr[3] - 1)`'s ID
    // and `SRCH` (`$FED3`/`$FEAA`) immediately hits `hdr[3]` without waiting a full revolution.
    if (oracle->active_fdc_job < ROM_ORACLE_JOB_COUNT && oracle->active_fdc_op != ORACLE_EXEC &&
        oracle->active_fdc_op != ORACLE_SEEK && (oracle->sram[0][3u + oracle->active_fdc_job] & 1u) == drv) {
        const uint8_t* const hdr =
            sram_byte(oracle, ORACLE_HEADER_BASE + ORACLE_HEADER_SIZE * oracle->active_fdc_job);
        if (hdr[2] == logical && hdr[3] < secs) {
            const unsigned int pre_sec = (hdr[3] + secs - 1u) % secs;
            oracle->trk_pos[drv] = (uint16_t)(pre_sec * stride);
        }
    }
}

/** Read one byte on the 6504's 13-bit address bus (`$0000..$1FFF`) WITHOUT side effects (for opcode peek). */
static uint8_t fdc_peek_code(const rom_oracle_t* const oracle, uint16_t addr) {
    addr &= 0x1fffu;
    if (addr >= 0x1c00u) {
        return oracle->image->fdc_rom[addr & 0x03ffu];
    }
    if (addr >= 0x0400u && addr < 0x1400u) {
        const uint16_t off = (uint16_t)(addr - 0x0400u);
        return oracle->sram[off >> 10u][off & 0x03ffu];
    }
    if ((addr & 0x1c00u) == 0u && (addr & 0x00c0u) == 0u) {
        return oracle->fdc_ram[addr & 0x3fu];
    }
    return 0xffu;
}

/** Read one byte on the 6504's 13-bit bus (`$0000..$1FFF`), applying VIA and RRIOT read side effects. */
static uint8_t fdc_read(rom_oracle_t* const oracle, uint16_t addr) {
    addr &= 0x1fffu;
    if (addr >= 0x1c00u) {
        return oracle->image->fdc_rom[addr & 0x03ffu];
    }
    if (addr >= 0x0400u && addr < 0x1400u) {
        const uint16_t off = (uint16_t)(addr - 0x0400u);
        return oracle->sram[off >> 10u][off & 0x03ffu];
    }
    if ((addr & 0x1c00u) == 0u) {
        const uint16_t sub = addr & 0x00c0u;
        if (sub == 0x0000u) {
            return oracle->fdc_ram[addr & 0x3fu];
        }
        if (sub == 0x0040u) {
            // 6522 VIA (`$0040..$004F`, mirrored across `$0330`).
            switch (addr & 0x0fu) {
            case 0x00u: {
                oracle->via_ifr &= (uint8_t)~0x18u;
                uint8_t pb_in = 0xffu;
                if (oracle->model != DOS_MODEL_4040 && oracle->fdc_on_sync) {
                    pb_in &= (uint8_t)~0x80u;
                }
                return (uint8_t)((oracle->via_orb & oracle->via_ddrb) | (pb_in & (uint8_t)~oracle->via_ddrb));
            }
            case 0x01u:
                oracle->via_ifr &= (uint8_t)~0x03u;
                return oracle->via_pa_in;
            case 0x02u:
                return oracle->via_ddrb;
            case 0x03u:
                return oracle->via_ddra;
            case 0x04u:
                oracle->via_ifr &= (uint8_t)~0x40u;
                return (uint8_t)oracle->via_t1c;
            case 0x05u:
                return (uint8_t)(oracle->via_t1c >> 8u);
            case 0x06u:
                return oracle->via_t1ll;
            case 0x07u:
                return oracle->via_t1lh;
            case 0x0bu:
                return oracle->via_acr;
            case 0x0cu:
                return oracle->via_pcr;
            case 0x0du: {
                uint8_t r = oracle->via_ifr & 0x7fu;
                if ((r & oracle->via_ier & 0x7fu) != 0u) {
                    r |= 0x80u;
                }
                return r;
            }
            case 0x0eu:
                return (uint8_t)(0x80u | (oracle->via_ier & 0x7fu));
            case 0x0fu:
                return oracle->via_pa_in;
            default:
                return 0xffu;
            }
        }
        if (sub == 0x0080u) {
            // 6530 RRIOT/MIOT (`$0080..$008F`, mirrored across `$0330`).
            if ((addr & 0x04u) == 0u) {
                switch (addr & 0x03u) {
                case 0x00u:
                    return (uint8_t)((oracle->rriot_ora & oracle->rriot_ddra) | (uint8_t)~oracle->rriot_ddra);
                case 0x01u:
                    return oracle->rriot_ddra;
                case 0x02u: {
                    const unsigned int sel_drv = fdc_selected_drive(oracle);
                    uint8_t pb_in = 0xffu;
                    const bool wpt_high = oracle->wp_pulse_stage[sel_drv] == 2u ||
                                          (oracle->disk[sel_drv].bytes != NULL && oracle->disk[sel_drv].write_protected);
                    if (!wpt_high) {
                        pb_in &= (uint8_t)~0x08u;
                    }
                    if (oracle->model == DOS_MODEL_4040) {
                        if (oracle->fdc_on_sync) {
                            pb_in &= (uint8_t)~0x40u;
                        }
                    } else if (oracle->model == DOS_MODEL_8250) {
                        // PCB 8050002-06 ties MIOT `PB6` low on double-sided 8250 (`NSIDES = 2`).
                        pb_in &= (uint8_t)~0x40u;
                    }
                    return (uint8_t)((oracle->rriot_orb & oracle->rriot_ddrb) | (pb_in & (uint8_t)~oracle->rriot_ddrb));
                }
                case 0x03u:
                    return oracle->rriot_ddrb;
                }
            } else {
                oracle->rriot_irq_enabled = (addr & 0x08u) != 0u;
                if ((addr & 0x01u) == 0u) {
                    oracle->rriot_irq_flag = false;
                    return (uint8_t)(oracle->rriot_timer_cycles >> oracle->rriot_timer_shift);
                }
                return oracle->rriot_irq_flag ? 0x80u : 0x00u;
            }
        }
    }
    return 0xffu;
}

/** Write one byte on the 6504's 13-bit bus (`$0000..$1FFF`), updating VIA, RRIOT, stepper, and SRAM state. */
static void fdc_write(rom_oracle_t* const oracle, uint16_t addr, const uint8_t val) {
    addr &= 0x1fffu;
    if (addr >= 0x1c00u) {
        return;
    }
    if (addr >= 0x0400u && addr < 0x1400u) {
        const uint16_t off = (uint16_t)(addr - 0x0400u);
        oracle->sram[off >> 10u][off & 0x03ffu] = val;
        return;
    }
    if ((addr & 0x1c00u) == 0u) {
        const uint16_t sub = addr & 0x00c0u;
        if (sub == 0x0000u) {
            oracle->fdc_ram[addr & 0x3fu] = val;
            return;
        }
        if (sub == 0x0040u) {
            switch (addr & 0x0fu) {
            case 0x00u:
                oracle->via_orb = val;
                oracle->via_ifr &= (uint8_t)~0x18u;
                fdc_update_steppers(oracle);
                return;
            case 0x01u:
                oracle->via_ora = val;
                oracle->via_ifr &= (uint8_t)~0x03u;
                return;
            case 0x02u:
                oracle->via_ddrb = val;
                fdc_update_steppers(oracle);
                return;
            case 0x03u:
                oracle->via_ddra = val;
                return;
            case 0x04u:
            case 0x06u:
                oracle->via_t1ll = val;
                return;
            case 0x05u:
                oracle->via_t1lh = val;
                oracle->via_t1c = (uint16_t)(((uint16_t)val << 8u) | oracle->via_t1ll);
                oracle->via_ifr &= (uint8_t)~0x40u;
                oracle->via_t1_armed = true;
                return;
            case 0x07u:
                oracle->via_t1lh = val;
                oracle->via_ifr &= (uint8_t)~0x40u;
                return;
            case 0x0bu:
                oracle->via_acr = val;
                return;
            case 0x0cu: {
                const bool was_write = (oracle->via_pcr & 0x20u) == 0u;
                const bool now_write = (val & 0x20u) == 0u;
                if (was_write && !now_write) {
                    fdc_commit_written_flux_drv(oracle, fdc_selected_drive(oracle));
                } else if (!was_write && now_write) {
                    const unsigned int wdrv = fdc_selected_drive(oracle);
                    fdc_ensure_track(oracle);
                    memset(oracle->trk_written[wdrv], 0, sizeof(oracle->trk_written[wdrv]));
                    oracle->fdc_on_sync = false;
                }
                oracle->via_pcr = val;
                return;
            }
            case 0x0du:
                oracle->via_ifr &= (uint8_t)~(val & 0x7fu);
                return;
            case 0x0eu:
                if ((val & 0x80u) != 0u) {
                    oracle->via_ier |= (uint8_t)(val & 0x7fu);
                } else {
                    oracle->via_ier &= (uint8_t)~(val & 0x7fu);
                }
                return;
            case 0x0fu:
                oracle->via_ora = val;
                return;
            default:
                return;
            }
        }
        if (sub == 0x0080u) {
            if ((addr & 0x04u) == 0u) {
                switch (addr & 0x03u) {
                case 0x00u:
                    oracle->rriot_ora = val;
                    return;
                case 0x01u:
                    oracle->rriot_ddra = val;
                    return;
                case 0x02u:
                    oracle->rriot_orb = val;
                    return;
                case 0x03u:
                    oracle->rriot_ddrb = val;
                    return;
                }
            } else {
                static const uint8_t shifts[4] = {0u, 3u, 6u, 10u};
                const uint8_t shift = shifts[addr & 0x03u];
                oracle->rriot_timer_shift = shift;
                oracle->rriot_timer_cycles = ((uint32_t)val << shift) + (1u << shift);
                oracle->rriot_irq_enabled = (addr & 0x08u) != 0u;
                oracle->rriot_irq_flag = false;
                return;
            }
        }
    }
}

/** Advance VIA Timer 1, 6530 RRIOT timer, and platter byte-framing by `ticks` 1-MHz cycles. */
static void fdc_advance_peripherals(rom_oracle_t* const oracle, const uint32_t ticks) {
    // 1. Advance 16-bit VIA Timer 1 (`$44/$45`).
    if (ticks <= oracle->via_t1c) {
        oracle->via_t1c = (uint16_t)(oracle->via_t1c - ticks);
    } else {
        uint32_t rem = ticks - (uint32_t)oracle->via_t1c - 1u;
        if ((oracle->via_acr & 0x40u) != 0u) {
            const uint32_t period = ((uint32_t)(((uint32_t)oracle->via_t1lh << 8u) | oracle->via_t1ll)) + 2u;
            oracle->via_ifr |= 0x40u;
            rem %= period;
            oracle->via_t1c = (uint16_t)(period - 1u - rem);
        } else {
            if (oracle->via_t1_armed) {
                oracle->via_ifr |= 0x40u;
                oracle->via_t1_armed = false;
            }
            oracle->via_t1c = (uint16_t)(0xffffu - (rem & 0xffffu));
        }
    }

    // 2. Advance 6530 RRIOT timer (`$8F`) and `/IRQ` line.
    if (oracle->rriot_timer_cycles > 0u) {
        if (ticks < oracle->rriot_timer_cycles) {
            oracle->rriot_timer_cycles -= ticks;
        } else {
            oracle->rriot_timer_cycles = 0u;
            oracle->rriot_irq_flag = true;
        }
    }

    // 3. Advance rotational GCR byte framing when the selected drive's spindle motor is active.
    const unsigned int drv = fdc_selected_drive(oracle);
    if (!fdc_motor_on(oracle, drv)) {
        oracle->fdc_on_sync = false;
        return;
    }
    fdc_ensure_track(oracle);
    const uint16_t sub_per_cycle = oracle->model == DOS_MODEL_4040 ? 16u : 12u;
    const uint16_t sub_per_byte =
        (uint16_t)((oracle->model == DOS_MODEL_4040 ? 40u : 20u) * (16u - oracle->trk_zone[drv]));
    uint32_t sub = (uint32_t)oracle->trk_subticks[drv] + ticks * sub_per_cycle;

    while (sub >= sub_per_byte) {
        sub -= sub_per_byte;
        const uint16_t p = oracle->trk_pos[drv];
        const bool write_gate = (oracle->via_pcr & 0x20u) == 0u;
        if (write_gate) {
            oracle->fdc_on_sync = false;
            rom_oracle_disk_t* const disk = &oracle->disk[drv];
            if (disk->bytes != NULL && !disk->write_protected && oracle->trk_logical[drv] != 0u) {
                const bool is_sync = oracle->via_pcr != 0xdcu;
                const uint8_t out_byte =
                    is_sync ? 0xffu : (uint8_t)((oracle->rriot_ora & oracle->rriot_ddra) | (uint8_t)~oracle->rriot_ddra);
                oracle->trk_data[drv][p] = out_byte;
                if (is_sync) {
                    oracle->trk_sync[drv][p >> 3u] |= (uint8_t)(1u << (p & 7u));
                } else {
                    oracle->trk_sync[drv][p >> 3u] &= (uint8_t)~(1u << (p & 7u));
                }
                oracle->trk_written[drv][p >> 3u] |= (uint8_t)(1u << (p & 7u));
                oracle->trk_has_writes[drv] = true;
            }
            oracle->trk_pos[drv] = (uint16_t)((p + 1u) % oracle->trk_len[drv]);
            oracle->via_ifr |= 0x02u;
            if (oracle->model != DOS_MODEL_4040) {
                m6502_set_p(&oracle->fdc_cpu, (uint8_t)(m6502_p(&oracle->fdc_cpu) | M6502_VF));
            }
        } else {
            const bool has_flux = oracle->disk[drv].bytes != NULL && oracle->trk_logical[drv] != 0u;
            const bool cell_sync = has_flux && (oracle->trk_sync[drv][p >> 3u] & (1u << (p & 7u))) != 0u;
            uint8_t cell_byte = has_flux ? oracle->trk_data[drv][p] : 0x00u;
            const bool was_sync = oracle->fdc_on_sync;
            oracle->fdc_on_sync = cell_sync;
            oracle->trk_pos[drv] = (uint16_t)((p + 1u) % oracle->trk_len[drv]);

            if (cell_sync) {
                oracle->last_hdr_ring[0] = 0u;
                oracle->last_hdr_ring[1] = 0u;
            } else {
                if (was_sync) {
                    oracle->last_hdr_ring[0] = cell_byte;
                    oracle->last_hdr_ring[1] = 1u;
                    if (cell_byte == 0x07u && oracle->active_fdc_job < ROM_ORACLE_JOB_COUNT &&
                        oracle->latched_job_fault[oracle->active_fdc_job] == ORACLE_CHECKSUM) {
                        const uint8_t* const hdr =
                            sram_byte(oracle, ORACLE_HEADER_BASE + ORACLE_HEADER_SIZE * oracle->active_fdc_job);
                        if (oracle->last_hdr_trk == hdr[2] && oracle->last_hdr_sec == hdr[3]) {
                            oracle->fault_read_idx = 1u;
                            oracle->fault_read_xor = 0u;
                        }
                    }
                } else {
                    const uint8_t off = oracle->last_hdr_ring[1];
                    if (oracle->last_hdr_ring[0] == 0x08u) {
                        if (off == 2u) {
                            oracle->last_hdr_sec = cell_byte;
                        } else if (off == 3u) {
                            oracle->last_hdr_trk = cell_byte;
                        }
                    }
                    if (off < 10u) {
                        oracle->last_hdr_ring[1] = (uint8_t)(off + 1u);
                    }
                    if (oracle->fault_read_idx >= 1u && oracle->fault_read_idx <= 256u) {
                        const uint8_t b =
                            rom_oracle_buf_ptr(oracle, oracle->active_fdc_job)[oracle->fault_read_idx - 1u];
                        oracle->fault_read_xor ^= b;
                        ++oracle->fault_read_idx;
                        cell_byte = b;
                    } else if (oracle->fault_read_idx == 257u) {
                        cell_byte = (uint8_t)(oracle->fault_read_xor ^ 0xffu);
                        oracle->fault_read_idx = 0u;
                    }
                }
                oracle->via_pa_in = cell_byte;
                oracle->via_ifr |= 0x02u;
                if (oracle->model != DOS_MODEL_4040) {
                    m6502_set_p(&oracle->fdc_cpu, (uint8_t)(m6502_p(&oracle->fdc_cpu) | M6502_VF));
                }
            }
        }
    }
    oracle->trk_subticks[drv] = (uint16_t)sub;
}

/** Execute one 6504 clock tick (fast-forwarding dead `BVC *-2` / `BIT $4D` + `BPL *-4` byte-wait spins). */
static uint16_t fdc_step_once(rom_oracle_t* const oracle) {
    if (oracle->rriot_irq_enabled && oracle->rriot_irq_flag) {
        oracle->fdc_pins |= M6502_IRQ;
    } else {
        oracle->fdc_pins &= (uint64_t)~M6502_IRQ;
    }

    // Fast-forward tight byte-ready spin loops (`50 FE` `BVC *-2` on 8050/8250, `24 4D 10 FC` on 4040)
    // right up to 2 cycles before the next platter byte boundary without altering any register or timer.
    if ((oracle->fdc_pins & M6502_SYNC) != 0u) {
        const uint16_t pc = M6502_GET_ADDR(oracle->fdc_pins) & 0x1fffu;
        const unsigned int drv = fdc_selected_drive(oracle);
        const bool irq_blocked = (m6502_p(&oracle->fdc_cpu) & M6502_IF) != 0u || !oracle->rriot_irq_enabled;
        if (fdc_motor_on(oracle, drv) && (irq_blocked || oracle->rriot_timer_cycles > 32u)) {
            bool in_byte_spin = false;
            if (oracle->model != DOS_MODEL_4040) {
                in_byte_spin = (m6502_p(&oracle->fdc_cpu) & M6502_VF) == 0u &&
                               ((fdc_peek_code(oracle, pc) == 0x50u &&
                                 fdc_peek_code(oracle, (uint16_t)(pc + 1u)) == 0xfeu) ||
                                (!oracle->fdc_on_sync && pc == 0x0835u && fdc_peek_code(oracle, pc) == 0xa5u));
            } else {
                in_byte_spin = ((oracle->via_ifr & oracle->via_ier & 0x7fu) == 0u) &&
                               ((fdc_peek_code(oracle, pc) == 0x24u &&
                                 fdc_peek_code(oracle, (uint16_t)(pc + 1u)) == 0x4du &&
                                 fdc_peek_code(oracle, (uint16_t)(pc + 2u)) == 0x10u &&
                                 fdc_peek_code(oracle, (uint16_t)(pc + 3u)) == 0xfcu) ||
                                (!oracle->fdc_on_sync && pc == 0x0743u && fdc_peek_code(oracle, pc) == 0x24u));
            }
            if (in_byte_spin) {
                fdc_ensure_track(oracle);
                const uint16_t spc = oracle->model == DOS_MODEL_4040 ? 16u : 12u;
                const uint16_t spb =
                    (uint16_t)((oracle->model == DOS_MODEL_4040 ? 40u : 20u) * (16u - oracle->trk_zone[drv]));
                const uint32_t rem_sub = (uint32_t)(spb - oracle->trk_subticks[drv]);
                const uint32_t cyc_to_byte = (rem_sub + spc - 1u) / spc;
                if (cyc_to_byte > 1u) {
                    const uint32_t skip = cyc_to_byte - 1u;
                    fdc_advance_peripherals(oracle, skip);
                    oracle->fdc_cycles += skip;
                }
            }
        }
    }

    oracle->fdc_pins = m6502_tick(&oracle->fdc_cpu, oracle->fdc_pins);
    ++oracle->fdc_cycles;
    const uint16_t addr = M6502_GET_ADDR(oracle->fdc_pins) & 0x1fffu;
    if ((oracle->fdc_pins & M6502_RW) != 0u) {
        M6502_SET_DATA(oracle->fdc_pins, fdc_read(oracle, addr));
    } else {
        fdc_write(oracle, addr, M6502_GET_DATA(oracle->fdc_pins));
    }
    fdc_advance_peripherals(oracle, 1u);
    return addr;
}

/** Step the 6504 controller CPU until its `M6502_SYNC` opcode fetch reaches `target_pc` (13-bit decoded). */
static bool fdc_run_until_pc(rom_oracle_t* const oracle, const uint16_t target_pc, const uint32_t max_steps) {
    const uint16_t masked_target = target_pc & 0x1fffu;
    for (uint32_t step = 0u; step < max_steps; ++step) {
        if ((oracle->fdc_pins & M6502_SYNC) != 0u && (M6502_GET_ADDR(oracle->fdc_pins) & 0x1fffu) == masked_target) {
            return true;
        }
        (void)fdc_step_once(oracle);
    }
    return false;
}

/** Trigger and execute one complete 6530 RRIOT timer IRQ (`$FF82` on 4040, `$FF3F` on 8050/8250) on an idle 6504. */
static void fdc_run_one_timer_irq(rom_oracle_t* const oracle) {
    const uint16_t isr_entry = oracle->model == DOS_MODEL_4040 ? 0xff82u : 0xff3fu;
    const uint16_t idle_pc = fdc_idle_addr(oracle);
    oracle->rriot_timer_cycles = 0u;
    oracle->rriot_irq_enabled = true;
    oracle->rriot_irq_flag = true;
    vet(fdc_run_until_pc(oracle, isr_entry, 512u), "6504 failed to enter RRIOT timer ISR");
    (void)fdc_step_once(oracle);
    vet(fdc_run_until_pc(oracle, idle_pc, 4096u), "6504 failed to return from RRIOT timer ISR to IDLE");
}

/** Pulse the 6504 optical write-protect sensor (`sleeve_pass` = disk insert/eject, else WP-tab toggle) on `drive`. */
void rom_oracle_notify_media_event(rom_oracle_t* const oracle, const unsigned int drive, const bool sleeve_pass,
                                   const bool run_idle_loop) {
    vet(oracle != NULL && oracle->image != NULL && drive < 2u, "invalid oracle/drive in notify_media_event");
    if (oracle->model == DOS_MODEL_4040) {
        return;
    }
    const uint8_t stage = sleeve_pass ? 2u : 1u;
    if (!run_idle_loop) {
        if (stage > oracle->pending_wpsw[drive]) {
            oracle->pending_wpsw[drive] = stage;
        }
        return;
    }
    oracle->pending_wpsw[drive] = 0u;
    oracle->wp_pulse_stage[drive] = stage;
    while (oracle->wp_pulse_stage[drive] > 0u) {
        fdc_run_one_timer_irq(oracle);
        --oracle->wp_pulse_stage[drive];
    }
    const rom_oracle_result_t res =
        rom_oracle_run(oracle, oracle->image->addrs.idle_loop, ORACLE_RETURN_TRAP, ROM_ORACLE_MAX_CYCLES);
    vet(res == ROM_ORACLE_IDLE, "IDL1..IDL9 WPSW step failed to return to idle");
}

/** Latch `WPSW[drive] = 1` via real 6504 optical-sensor IRQ and execute one `IDL1..IDL9` `CLDCHN` pass. */
void rom_oracle_step_idle_wpsw(rom_oracle_t* const oracle, const unsigned int drive) {
    rom_oracle_notify_media_event(oracle, drive, true, true);
}

/** Execute a queued `JOBS[job]` command (`bit 7 == 1`) on the real 6504 controller CPU. */
static void fdc_execute_job(rom_oracle_t* const oracle, const unsigned int job, const uint8_t command) {
    const uint8_t operation = command & (oracle->model == DOS_MODEL_4040 ? 0xf0u : 0xf8u);
    const unsigned int drive = command & 1u;
    rom_oracle_disk_t* const disk = &oracle->disk[drive];
    const uint8_t* const header = sram_byte(oracle, ORACLE_HEADER_BASE + ORACLE_HEADER_SIZE * job);
    ++oracle->job_count;

    // `JUMPC` (`$D0`) jumps through `$0500` (`TABJMP` on 4040, `SEI / JMP ($FFFC)` on DOS 2.7)
    // to park the 6504 in its `$0400` (`$1000`) reset handshake loop during `RAMTST`.
    if (operation == ORACLE_JUMP) {
        oracle->active_fdc_job = 0xffu;
        oracle->active_fdc_op = ORACLE_JUMP;
        oracle->page_is_6504_upload = 0u;
        vet(fdc_run_until_pc(oracle, fdc_reset_wait_addr(oracle), 8192u), "6504 JUMPC failed to reach reset wait");
        return;
    }

    // Arm per-job platter read/write faults on initial job submission (preserving latches across `RECOV` retries).
    const uint16_t main_pc = m6502_pc(&oracle->cpu);
    const bool in_retry = main_pc >= oracle->image->addrs.tstjob_start && main_pc < oracle->image->addrs.tstjob_end;
    uint8_t synthetic_override = 0u;

    if (oracle->forced_result != 0u && operation == oracle->forced_operation) {
        if (oracle->forced_result == ORACLE_CHECKSUM && (operation == ORACLE_READ || operation == ORACLE_VERIFY)) {
            oracle->latched_job_fault[job] = ORACLE_CHECKSUM;
        } else {
            oracle->latched_job_fault[job] = 0u;
            synthetic_override = oracle->forced_result;
        }
    } else if (!in_retry) {
        oracle->latched_job_fault[job] = 0u;
        uint32_t dummy_off = 0u;
        const bool addressable = disk->bytes != NULL &&
                                 diskimage_sector_offset(image_type(oracle), header[2], header[3], &dummy_off) &&
                                 header[0] == disk->id[0] && header[1] == disk->id[1];
        if ((operation == ORACLE_READ || operation == ORACLE_VERIFY) && addressable && disk->fail_read_count > 0u) {
            if (disk->fail_read_after > 0u) {
                --disk->fail_read_after;
            } else {
                --disk->fail_read_count;
                oracle->latched_job_fault[job] = ORACLE_CHECKSUM;
            }
        } else if (operation == ORACLE_WRITE && addressable && !disk->write_protected && disk->fail_write_count > 0u) {
            if (disk->fail_write_after > 0u) {
                --disk->fail_write_after;
            } else {
                --disk->fail_write_count;
                oracle->latched_job_fault[job] = ORACLE_VERIFY_ERROR;
            }
        }
    }

    // Invalidate the cached track before each new job so direct in-memory caller
    // mutations to `oracle->disk[drive].bytes` in unit tests are always observed.
    fdc_commit_written_flux(oracle);
    oracle->trk_valid[0] = false;
    oracle->trk_valid[1] = false;

    oracle->active_fdc_job = (uint8_t)job;
    oracle->active_fdc_op = operation;
    oracle->fault_read_idx = 0u;
    if (operation == ORACLE_EXEC) {
        memset(oracle->fmt_sector_counted, 0, sizeof(oracle->fmt_sector_counted));
        oracle->fmt_fault_latched = false;
        const unsigned int fmt_pages = oracle->model == DOS_MODEL_4040 ? 3u : 4u;
        for (unsigned int b = 0u; b < fmt_pages; ++b) {
            memcpy(oracle->upload_snapshot[b], rom_oracle_buf_ptr(oracle, b), DISKIMAGE_SECTOR_SIZE);
        }
        oracle->page_is_6504_upload |= oracle->model == DOS_MODEL_4040 ? 0x07u : 0x0fu;
    }

    // Run the 6504 until `JOBS[job]` completes (`bit 7 == 0`) and returns to `IDLE`, or detect `$0565` empty-door spin.
    const uint16_t idle_pc = fdc_idle_addr(oracle) & 0x1fffu;
    uint32_t empty_fmt_spin = 0u;
    for (uint32_t step = 0u; step < ORACLE_FDC_MAX_STEPS; ++step) {
        if ((*sram_byte(oracle, ORACLE_JOB_BASE + job) & 0x80u) == 0u && (oracle->fdc_pins & M6502_SYNC) != 0u &&
            (M6502_GET_ADDR(oracle->fdc_pins) & 0x1fffu) == idle_pc) {
            break;
        }
        if (operation == ORACLE_EXEC && oracle->model != DOS_MODEL_4040 && disk->bytes == NULL &&
            (oracle->fdc_pins & M6502_SYNC) != 0u && (M6502_GET_ADDR(oracle->fdc_pins) & 0x1fffu) == 0x0565u) {
            if (++empty_fmt_spin > 4096u) {
                // `901887-01.bin` `$0565: LDA $40 / BMI $0565` spins forever with `SEI` set when no disk is mounted,
                // leaving `JOBS[0]` pending (`$E0 | drv`) so main DOS spins out its cycle budget in `WATJOB`.
                oracle->active_fdc_job = 0xffu;
                return;
            }
        }
        (void)fdc_step_once(oracle);
    }

    vet((*sram_byte(oracle, ORACLE_JOB_BASE + job) & 0x80u) == 0u,
        "6504 controller exhausted %u steps on job %u ($%02x)", ORACLE_FDC_MAX_STEPS, job, command);
    fdc_commit_written_flux(oracle);

    if (synthetic_override != 0u) {
        *sram_byte(oracle, ORACLE_JOB_BASE + job) = synthetic_override;
    }
    const uint8_t final_status = *sram_byte(oracle, ORACLE_JOB_BASE + job);
    if (operation == ORACLE_EXEC) {
        const unsigned int fmt_pages = oracle->model == DOS_MODEL_4040 ? 3u : 4u;
        for (unsigned int b = 0u; b < fmt_pages; ++b) {
            memcpy(oracle->upload_snapshot[b], rom_oracle_buf_ptr(oracle, b), DISKIMAGE_SECTOR_SIZE);
        }
        oracle->page_is_6504_upload |= oracle->model == DOS_MODEL_4040 ? 0x07u : 0x0fu;
        if (final_status == ORACLE_OK) {
            ++oracle->write_count;
        }
    } else if (operation == ORACLE_READ && final_status == ORACLE_OK && job < 4u) {
        oracle->page_is_6504_upload &= (uint8_t)~(1u << job);
    }
    oracle->active_fdc_job = 0xffu;
}

/** Write `value` through the model's hardware address map and step the 6504 controller on shared-SRAM events. */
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

        const uint16_t fdc_pc = M6502_GET_ADDR(oracle->fdc_pins) & 0x1fffu;
        const uint16_t wait_pc = fdc_reset_wait_addr(oracle) & 0x1fffu;
        const uint16_t idle_pc = fdc_idle_addr(oracle) & 0x1fffu;
        const bool fdc_in_reset_wait = fdc_pc >= 0x1c04u && fdc_pc <= 0x1c10u;

        // Advance the real 6504 `$0400` (`$1000`) reset wait loop when `RAMTST` / `CTEST1` writes `0` to `$1000`.
        if (fdc_in_reset_wait && physical == ORACLE_CONTROLLER_FLAG && value == 0u) {
            (void)fdc_step_once(oracle);
            (void)fdc_step_once(oracle);
            for (uint32_t step = 0u; step < 500000u; ++step) {
                if ((oracle->fdc_pins & M6502_SYNC) != 0u) {
                    const uint16_t cur = M6502_GET_ADDR(oracle->fdc_pins) & 0x1fffu;
                    if (cur == wait_pc && *sram_byte(oracle, ORACLE_CONTROLLER_FLAG) != 0u) {
                        break;
                    }
                    if (cur == idle_pc) {
                        if (oracle->model != DOS_MODEL_4040) {
                            memcpy(oracle->upload_snapshot[0], rom_oracle_buf_ptr(oracle, 0u), DISKIMAGE_SECTOR_SIZE);
                            oracle->page_is_6504_upload = 0x01u;
                            fdc_run_one_timer_irq(oracle);
                            *sram_byte(oracle, oracle->image->addrs.wpsw) = 0u;
                            *sram_byte(oracle, (uint16_t)(oracle->image->addrs.wpsw + 1u)) = 0u;
                        }
                        break;
                    }
                }
                (void)fdc_step_once(oracle);
            }
            return;
        }

        if (!fdc_in_reset_wait && physical >= ORACLE_JOB_BASE && physical < ORACLE_JOB_BASE + ROM_ORACLE_JOB_COUNT &&
            (value & 0x80u) != 0u) {
            fdc_execute_job(oracle, physical - ORACLE_JOB_BASE, value);
        }

        // Step the real 6504 timer ISR when DOS 2.7 `MOVHED` writes nonzero micro-step `PHASE` (`$10A1..$10A2`).
        if (!fdc_in_reset_wait && oracle->model != DOS_MODEL_4040 && physical >= ORACLE_PHASE_BASE &&
            physical < ORACLE_PHASE_BASE + 2u && value != 0u) {
            for (unsigned int irqs = 0u; irqs < 16u && *sram_byte(oracle, physical) != 0u; ++irqs) {
                fdc_run_one_timer_irq(oracle);
            }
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
    fdc_commit_written_flux(oracle);
    rom_oracle_disk_t* const disk = &oracle->disk[drive];
    *disk = (rom_oracle_disk_t){.bytes = bytes, .size = size, .write_protected = write_protected};
    ++oracle->disk_mount_gen[drive];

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
    unsigned int last_jobs = oracle->job_count;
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
                last_jobs = oracle->job_count;
                ++write_extensions;
                tick = 0u;
            } else if (oracle->job_count != last_jobs) {
                const unsigned int delta_jobs = oracle->job_count - last_jobs;
                last_jobs = oracle->job_count;
                const unsigned int penalty = delta_jobs * 4000u;
                tick = tick + penalty < budget ? tick + penalty : budget - 1u;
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

/** Reset both 6502 and 6504 CPUs, run real controller initialization (`RESET` / `CNTLRI`), and boot main DOS to idle. */
rom_oracle_result_t rom_oracle_boot(rom_oracle_t* const oracle) {
    fdc_commit_written_flux(oracle);

    // Clear RIOT, SRAM, VIA, and RRIOT state while configuring idle-high `IEEEDI` (`0xFF`,
    // which prevents DOS 2.7 `utlodr:BOOT` from entering its factory boot-clip loop)
    // and the RIOT DDRs initialized in `DSKINT` before `DIAGOK`/`BEGIN`.
    memset(oracle->riot_ram, 0, sizeof(oracle->riot_ram));
    memset(oracle->sram, 0, sizeof(oracle->sram));
    memset(oracle->riot_io, 0, sizeof(oracle->riot_io));
    memset(oracle->fdc_ram, 0, sizeof(oracle->fdc_ram));
    memset(oracle->latched_job_fault, 0, sizeof(oracle->latched_job_fault));
    memset(oracle->pending_wpsw, 0, sizeof(oracle->pending_wpsw));
    memset(oracle->wp_pulse_stage, 0, sizeof(oracle->wp_pulse_stage));
    oracle->page_is_6504_upload = 0u;
    memset(oracle->upload_snapshot, 0, sizeof(oracle->upload_snapshot));

    oracle->via_orb = 0xffu;
    oracle->via_ddrb = 0x00u;
    oracle->via_ora = 0x00u;
    oracle->via_ddra = 0x00u;
    oracle->via_pa_in = 0x00u;
    oracle->via_acr = 0x00u;
    oracle->via_pcr = 0xfcu;
    oracle->via_ifr = 0x00u;
    oracle->via_ier = 0x00u;
    oracle->via_t1ll = 0xffu;
    oracle->via_t1lh = 0xffu;
    oracle->via_t1c = 0xffffu;
    oracle->via_t1_armed = false;

    oracle->rriot_ora = 0x00u;
    oracle->rriot_ddra = 0x00u;
    oracle->rriot_orb = 0x00u;
    oracle->rriot_ddrb = 0x00u;
    oracle->rriot_timer_cycles = 0u;
    oracle->rriot_timer_shift = 10u;
    oracle->rriot_irq_enabled = false;
    oracle->rriot_irq_flag = false;

    oracle->head_step_pos[0] = oracle->model == DOS_MODEL_4040 ? 36u : 39u;
    oracle->head_step_pos[1] = oracle->model == DOS_MODEL_4040 ? 36u : 39u;
    oracle->last_stepper_phase[0] = 3u;
    oracle->last_stepper_phase[1] = 3u;
    oracle->trk_valid[0] = false;
    oracle->trk_valid[1] = false;
    oracle->trk_has_writes[0] = false;
    oracle->trk_has_writes[1] = false;
    oracle->fdc_on_sync = false;
    oracle->trk_subticks[0] = 0u;
    oracle->trk_subticks[1] = 0u;
    oracle->active_fdc_job = 0xffu;
    oracle->active_fdc_op = 0u;
    oracle->fault_read_idx = 0u;

    oracle->ieeedi = 0xffu;
    oracle->riot_io[0][3] = 0xffu;
    oracle->riot_io[1][1] = 0x1fu;
    oracle->riot_io[1][3] = 0x38u;

    // Reset and step the real 6504 controller CPU (`901466-04` `RESET` on 4040, or
    // `901869-01` + `CNTLRI` `$C370..$C46F` on 8050/8250) until it reaches `IDLE`.
    oracle->fdc_pins = m6502_init(&oracle->fdc_cpu, &(m6502_desc_t){.bcd_disabled = false});
    if (oracle->model == DOS_MODEL_4040) {
        vet(fdc_run_until_pc(oracle, fdc_idle_addr(oracle), 16384u), "4040 6504 RESET failed to reach IDLE");
    } else {
        vet(fdc_run_until_pc(oracle, fdc_reset_wait_addr(oracle), 4096u), "DOS 2.7 6504 failed to reach first $FC09");
        *sram_byte(oracle, ORACLE_CONTROLLER_FLAG) = 0u;
        (void)fdc_step_once(oracle);
        (void)fdc_step_once(oracle);
        vet(fdc_run_until_pc(oracle, fdc_reset_wait_addr(oracle), 4096u), "DOS 2.7 6504 failed to reach second $FC09");
        memcpy(&oracle->sram[0][0x100], oracle->image->rom + 0x370u, DISKIMAGE_SECTOR_SIZE);
        *sram_byte(oracle, ORACLE_CONTROLLER_FLAG) = 0u;
        vet(fdc_run_until_pc(oracle, fdc_idle_addr(oracle), 500000u), "DOS 2.7 6504 CNTLRI failed to reach IDLE");
        // Clear `bufs[0]` (`$1100`) and run one 6504 timer IRQ so `LWPT` matches initial media before `BEGIN`.
        memset(&oracle->sram[0][0x100], 0, DISKIMAGE_SECTOR_SIZE);
        fdc_run_one_timer_irq(oracle);
        *sram_byte(oracle, oracle->image->addrs.wpsw) = 0u;
        *sram_byte(oracle, (uint16_t)(oracle->image->addrs.wpsw + 1u)) = 0u;
        rom_oracle_write(oracle, oracle->image->addrs.dos, 1u);
    }

    // Initialize the main NMOS 6502 (`bcd_disabled = false` for `erproc:HEXDEC`) and run `DIAGOK` / `BEGIN` to idle.
    oracle->pins = m6502_init(&oracle->cpu, &(m6502_desc_t){.bcd_disabled = false});
    return rom_oracle_run(oracle, oracle->image->addrs.boot_entry, ORACLE_RETURN_TRAP, ROM_ORACLE_MAX_CYCLES);
}

/** Apply the `ATNIRQ` `CMDNUM = $FF` reset performed by DOS 2.7 (`DOS_8250/ieee:6-7`) and flush pending WP IRQs. */
static void atn_begin(rom_oracle_t* const oracle) {
    // 4040 `ATNIRQ` leaves `CMDNUM` untouched, whereas DOS 2.7 resets `CMDNUM`
    // to `$FF` on every ATN sequence so `VAL` (`0`, also written by `OPEN`)
    // never leaks into `JERROR` or `BAMOU1` during later bus operations.
    if (oracle->model != DOS_MODEL_4040) {
        rom_oracle_write(oracle, oracle->image->addrs.cmdnum, 0xff);
        for (unsigned int d = 0u; d < 2u; ++d) {
            if (oracle->pending_wpsw[d] != 0u) {
                oracle->wp_pulse_stage[d] = oracle->pending_wpsw[d];
                oracle->pending_wpsw[d] = 0u;
                while (oracle->wp_pulse_stage[d] > 0u) {
                    fdc_run_one_timer_irq(oracle);
                    --oracle->wp_pulse_stage[d];
                }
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
