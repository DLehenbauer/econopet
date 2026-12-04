// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#define CHIPS_IMPL
#include "rom_oracle_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "rom_oracle_symbols.h"
#include "test_support.h"

/** Base CPU address of the 6502 hardware stack page (mirrored onto `riot_ram`). */
#define ORACLE_STACK_BASE 0x0100u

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

/** Native `BUFIND` base addresses for the 15 256-byte buffer pages (`0..11` pool, `12..13` BAM, `14` `$4300`). */
static const uint16_t buffer_address[ROM_ORACLE_JOB_COUNT] = {
    0x1100, 0x1200, 0x1300, 0x2000, 0x2100, 0x2200, 0x2300, 0x3000,
    0x3100, 0x3200, 0x3300, 0x4000, 0x4100, 0x4200, 0x4300,
};

/** Cached `4040` (`[0]`) and `8250` (`[1]`) ROM images shared across test cases. */
static rom_oracle_image_t cached_images[2];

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
        *rom_oracle_sram_byte(oracle, address) = value;
        rom_oracle_fdc_on_sram_write(oracle, physical, value);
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
    vet(bytes == NULL ? size == 0 : size == diskimage_size(rom_oracle_image_type(oracle)),
        "invalid disk image size %zu", size);
    rom_oracle_fdc_commit_flux(oracle);
    rom_oracle_disk_t* const disk = &oracle->disk[drive];
    *disk = (rom_oracle_disk_t){.bytes = bytes, .size = size, .write_protected = write_protected};
    ++oracle->disk_mount_gen[drive];

    // Seed the controller's physical header ID from `18/0` offset `162..163` (D64)
    // or `39/0` offset `24..25` (D80/D82) so pre-populated images can be read directly.
    if (bytes != NULL) {
        uint32_t offset;
        const bool d64 = oracle->model == DOS_MODEL_4040;
        const bool valid = diskimage_sector_offset(rom_oracle_image_type(oracle), d64 ? 18 : 39, 0, &offset);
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
    uint32_t seen_reads[2][155] = {0};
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
                bool unique_read = false;
                if (delta_jobs == 1u && oracle->last_job_op == ORACLE_READ && oracle->last_job_status == ORACLE_OK &&
                    oracle->last_job_drive < 2u && oracle->last_job_trk < 155u && oracle->last_job_sec < 32u) {
                    const uint32_t bit = 1u << oracle->last_job_sec;
                    if ((seen_reads[oracle->last_job_drive][oracle->last_job_trk] & bit) == 0u) {
                        seen_reads[oracle->last_job_drive][oracle->last_job_trk] |= bit;
                        unique_read = true;
                    }
                }
                if (!unique_read) {
                    const unsigned int penalty = delta_jobs * 4000u;
                    tick = tick + penalty < budget ? tick + penalty : budget - 1u;
                }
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
    rom_oracle_fdc_commit_flux(oracle);

    // Clear RIOT and SRAM state while configuring idle-high `IEEEDI` (`0xFF`,
    // which prevents DOS 2.7 `utlodr:BOOT` from entering its factory boot-clip loop)
    // and the RIOT DDRs initialized in `DSKINT` before `DIAGOK`/`BEGIN`.
    memset(oracle->riot_ram, 0, sizeof(oracle->riot_ram));
    memset(oracle->sram, 0, sizeof(oracle->sram));
    memset(oracle->riot_io, 0, sizeof(oracle->riot_io));
    oracle->page_is_6504_upload = 0u;
    memset(oracle->upload_snapshot, 0, sizeof(oracle->upload_snapshot));

    oracle->ieeedi = 0xffu;
    oracle->riot_io[0][3] = 0xffu;
    oracle->riot_io[1][1] = 0x1fu;
    oracle->riot_io[1][3] = 0x38u;

    rom_oracle_fdc_reset(oracle);
    if (oracle->model != DOS_MODEL_4040) {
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
        rom_oracle_fdc_flush_pending_wpsw(oracle);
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
