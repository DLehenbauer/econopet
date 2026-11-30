// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#include "rom_oracle_internal.h"

#include <string.h>

#include "test_support.h"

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

    const diskimage_type_t type = rom_oracle_image_type(oracle);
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
                if (disk->fail_write_count > 0u) {
                    if (disk->fail_write_after > 0u) {
                        --disk->fail_write_after;
                    } else {
                        --disk->fail_write_count;
                        oracle->fmt_sector_failed[logical][s] = true;
                    }
                }
            }
            if (oracle->fmt_sector_failed[logical][s]) {
                tdata[dpos] ^= 0xffu;
                continue;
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
    oracle->trk_subticks[drv] = 0u;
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
    const diskimage_type_t type = rom_oracle_image_type(oracle);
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
            rom_oracle_sram_byte(oracle, ORACLE_HEADER_BASE + ORACLE_HEADER_SIZE * oracle->active_fdc_job);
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
                    const bool final_wpt =
                        oracle->disk[sel_drv].bytes != NULL && oracle->disk[sel_drv].write_protected;
                    // Stage 2 visits the opposite optical sensor level before stage 1 settles at
                    // `final_wpt`, so protected-to-protected swaps still generate an `IRQ2` edge.
                    const bool wpt_high = oracle->wp_pulse_stage[sel_drv] == 2u ? !final_wpt : final_wpt;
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
                            rom_oracle_sram_byte(oracle, ORACLE_HEADER_BASE + ORACLE_HEADER_SIZE * oracle->active_fdc_job);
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
        if (fdc_motor_on(oracle, drv)) {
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
                if (oracle->trk_subticks[drv] < spb) {
                    const uint32_t rem_sub = (uint32_t)(spb - oracle->trk_subticks[drv]);
                    const uint32_t cyc_to_byte = (rem_sub + spc - 1u) / spc;
                    uint32_t skip = cyc_to_byte > 1u ? cyc_to_byte - 1u : 0u;
                    if (!irq_blocked && skip >= oracle->rriot_timer_cycles) {
                        skip = oracle->rriot_timer_cycles > 1u ? oracle->rriot_timer_cycles - 1u : 0u;
                    }
                    if (oracle->via_t1_armed && skip >= oracle->via_t1c) {
                        skip = oracle->via_t1c > 1u ? oracle->via_t1c - 1u : 0u;
                    }
                    if (skip > 0u) {
                        fdc_advance_peripherals(oracle, skip);
                        oracle->fdc_cycles += skip;
                    }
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
    const uint8_t* const header = rom_oracle_sram_byte(oracle, ORACLE_HEADER_BASE + ORACLE_HEADER_SIZE * job);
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
    const bool saved_wp = disk->write_protected;
    bool wp_overridden = false;

    if (oracle->forced_result != 0u && operation == oracle->forced_operation) {
        if (oracle->forced_result == ORACLE_CHECKSUM && (operation == ORACLE_READ || operation == ORACLE_VERIFY)) {
            oracle->latched_job_fault[job] = ORACLE_CHECKSUM;
        } else if (oracle->forced_result == ORACLE_VERIFY_ERROR && operation == ORACLE_WRITE) {
            oracle->latched_job_fault[job] = ORACLE_VERIFY_ERROR;
        } else if (oracle->forced_result == ORACLE_WRITE_PROTECT &&
                   (operation == ORACLE_WRITE || operation == ORACLE_EXEC)) {
            oracle->latched_job_fault[job] = 0u;
            disk->write_protected = true;
            wp_overridden = true;
        } else {
            oracle->latched_job_fault[job] = 0u;
            synthetic_override = oracle->forced_result;
        }
    } else if (!in_retry) {
        oracle->latched_job_fault[job] = 0u;
        uint32_t dummy_off = 0u;
        const bool addressable = disk->bytes != NULL &&
                                 diskimage_sector_offset(rom_oracle_image_type(oracle), header[2], header[3], &dummy_off) &&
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
        memset(oracle->fmt_sector_failed, 0, sizeof(oracle->fmt_sector_failed));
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
        if ((*rom_oracle_sram_byte(oracle, ORACLE_JOB_BASE + job) & 0x80u) == 0u && (oracle->fdc_pins & M6502_SYNC) != 0u &&
            (M6502_GET_ADDR(oracle->fdc_pins) & 0x1fffu) == idle_pc) {
            break;
        }
        if (operation == ORACLE_EXEC && oracle->model != DOS_MODEL_4040 && disk->bytes == NULL &&
            (oracle->fdc_pins & M6502_SYNC) != 0u && (M6502_GET_ADDR(oracle->fdc_pins) & 0x1fffu) == 0x0565u) {
            if (++empty_fmt_spin > 4096u) {
                // `901887-01.bin` `$0565: LDA $40 / BMI $0565` spins forever with `SEI` set when no disk is mounted,
                // leaving `JOBS[0]` pending (`$E0 | drv`) so main DOS spins out its cycle budget in `WATJOB`.
                oracle->active_fdc_job = 0xffu;
                if (wp_overridden) {
                    disk->write_protected = saved_wp;
                }
                return;
            }
        }
        (void)fdc_step_once(oracle);
    }

    vet((*rom_oracle_sram_byte(oracle, ORACLE_JOB_BASE + job) & 0x80u) == 0u,
        "6504 controller exhausted %u steps on job %u ($%02x)", ORACLE_FDC_MAX_STEPS, job, command);
    fdc_commit_written_flux(oracle);
    if (wp_overridden) {
        disk->write_protected = saved_wp;
    }

    if (synthetic_override != 0u) {
        *rom_oracle_sram_byte(oracle, ORACLE_JOB_BASE + job) = synthetic_override;
    }
    const uint8_t final_status = *rom_oracle_sram_byte(oracle, ORACLE_JOB_BASE + job);
    oracle->last_job_op = operation;
    oracle->last_job_drive = (uint8_t)drive;
    oracle->last_job_trk = header[2];
    oracle->last_job_sec = header[3];
    oracle->last_job_status = final_status;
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


/** Commit any pending written GCR sector blocks across both drive platters (`0..1`) to backing images. */
void rom_oracle_fdc_commit_flux(rom_oracle_t* const oracle) {
    fdc_commit_written_flux(oracle);
}

/** Reset 6504 VIA/RRIOT/stepper/platter state and boot the real controller ROM (`RESET` / `CNTLRI`) to `IDLE`. */
void rom_oracle_fdc_reset(rom_oracle_t* const oracle) {
    memset(oracle->fdc_ram, 0, sizeof(oracle->fdc_ram));
    memset(oracle->latched_job_fault, 0, sizeof(oracle->latched_job_fault));
    memset(oracle->pending_wpsw, 0, sizeof(oracle->pending_wpsw));
    memset(oracle->wp_pulse_stage, 0, sizeof(oracle->wp_pulse_stage));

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

    // Reset and step the real 6504 controller CPU (`901466-04` `RESET` on 4040, or
    // `901869-01` + `CNTLRI` `$C370..$C46F` on 8050/8250) until it reaches `IDLE`.
    oracle->fdc_pins = m6502_init(&oracle->fdc_cpu, &(m6502_desc_t){.bcd_disabled = false});
    if (oracle->model == DOS_MODEL_4040) {
        vet(fdc_run_until_pc(oracle, fdc_idle_addr(oracle), 16384u), "4040 6504 RESET failed to reach IDLE");
    } else {
        vet(fdc_run_until_pc(oracle, fdc_reset_wait_addr(oracle), 4096u), "DOS 2.7 6504 failed to reach first $FC09");
        *rom_oracle_sram_byte(oracle, ORACLE_CONTROLLER_FLAG) = 0u;
        (void)fdc_step_once(oracle);
        (void)fdc_step_once(oracle);
        vet(fdc_run_until_pc(oracle, fdc_reset_wait_addr(oracle), 4096u), "DOS 2.7 6504 failed to reach second $FC09");
        memcpy(&oracle->sram[0][0x100], oracle->image->rom + 0x370u, DISKIMAGE_SECTOR_SIZE);
        *rom_oracle_sram_byte(oracle, ORACLE_CONTROLLER_FLAG) = 0u;
        vet(fdc_run_until_pc(oracle, fdc_idle_addr(oracle), 500000u), "DOS 2.7 6504 CNTLRI failed to reach IDLE");
        // Clear `bufs[0]` (`$1100`) and run one 6504 timer IRQ so `LWPT` matches initial media before `BEGIN`.
        memset(&oracle->sram[0][0x100], 0, DISKIMAGE_SECTOR_SIZE);
        fdc_run_one_timer_irq(oracle);
        *rom_oracle_sram_byte(oracle, oracle->image->addrs.wpsw) = 0u;
        *rom_oracle_sram_byte(oracle, (uint16_t)(oracle->image->addrs.wpsw + 1u)) = 0u;
    }
}

/** React to a main-6502 shared-SRAM write (`$1000` reset handshake, `JOBS[]`, or DOS 2.7 `PHASE`). */
void rom_oracle_fdc_on_sram_write(rom_oracle_t* const oracle, const uint16_t physical, const uint8_t value) {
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
                if (cur == wait_pc && *rom_oracle_sram_byte(oracle, ORACLE_CONTROLLER_FLAG) != 0u) {
                    break;
                }
                if (cur == idle_pc) {
                    if (oracle->model != DOS_MODEL_4040) {
                        memcpy(oracle->upload_snapshot[0], rom_oracle_buf_ptr(oracle, 0u), DISKIMAGE_SECTOR_SIZE);
                        oracle->page_is_6504_upload = 0x01u;
                        fdc_run_one_timer_irq(oracle);
                        *rom_oracle_sram_byte(oracle, oracle->image->addrs.wpsw) = 0u;
                        *rom_oracle_sram_byte(oracle, (uint16_t)(oracle->image->addrs.wpsw + 1u)) = 0u;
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
        for (unsigned int irqs = 0u; irqs < 16u && *rom_oracle_sram_byte(oracle, physical) != 0u; ++irqs) {
            fdc_run_one_timer_irq(oracle);
        }
    }
}

/** Flush any deferred DOS 2.7 optical WP-sensor IRQs across drives `0..1`. */
void rom_oracle_fdc_flush_pending_wpsw(rom_oracle_t* const oracle) {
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
