// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#include "pch.h"

#include "fatal.h"
#include "ieee/dos_internal.h"

// Host transport, snapshot-backed FIFO staging, and media lifecycle adapters.

/** Dedicated `.bss` snapshot cache for O(1) `LOAD` data bursts (kept off RP2040's 4 KiB stack). */
static struct {
    /** Unit whose `(count - 1)`-stepped state is currently cached, or `NULL`. */
    const dos_unit_t* owner;
    /** `owner->epoch` captured when `post_state` was staged. */
    uint32_t epoch;
    /** Logical file channel (`0..5`) staged in `post_state`. */
    uint8_t channel;
    /** Readable secondary address (`0..14`) bound to `channel`. */
    uint8_t sa;
    /** Number of previewed bytes (`>= 2`) represented by `post_state`. */
    unsigned int count;
    /** Simulated unit state after advancing `count - 1` `GET` steps without disk writes. */
    dos_unit_t post_state;
} tx_cache;

/** Call-scoped `.bss` workspace for `dos_status_stage` `GETERC` stepping and `dos_finalize` rollback. */
static dos_unit_t unit_scratch;
/** Convert decimal `dos_status_code_t` (`0..99`) into packed BCD for `dos_errmsg`. */
static uint8_t status_code_to_bcd(const dos_status_code_t code) {
    // Host enum-to-BCD adapter for `dos_status`.
    const unsigned int v = (unsigned int)code;
    vet(v < 100u, "invalid decimal status code %u", v);
    return (uint8_t)(((v / 10u) << 4u) | (v % 10u));
}

/** Reset one native unit's resources and status without changing mounted media. */
void dos_reset(dos_unit_t* const unit, const dos_model_t model) {
    // Public `dos.h` cold-reset entry point invalidating `tx_cache` and running `dos_init`.
    if (tx_cache.owner == unit) {
        tx_cache.owner = NULL;
    }
    dos_init(unit, model, 0u);
    unit->epoch = 1u;
}

/** Format a decimal `dos_status_code_t` at `(track, sector)` into `ERRBUF`. */
void dos_status(dos_unit_t* const unit, const dos_model_t model, const dos_status_code_t code, const uint8_t track,
                const uint8_t sector) {
    // Public `dos.h` wrapper around `ERRMSG` advancing `epoch` to invalidate staged snapshots.
    // Preserves active `track`/`sector` registers if formatted while cooperative work is pending.
    if (unit->model == DOS_MODEL_NONE && model != DOS_MODEL_NONE) {
        unit->model = model;
    }
    const bool preserve_ts = dos_busy(unit);
    const uint8_t saved_track = unit->track;
    const uint8_t saved_sector = unit->sector;
    unit->track = track;
    unit->sector = sector;
    dos_errmsg(unit, status_code_to_bcd(code));
    if (preserve_ts) {
        unit->track = saved_track;
        unit->sector = saved_sector;
    }
    ++unit->epoch;
}

/** Return the logical channel index (`0..5`) open on `secondary` (`0..14`), or `DOS_UNUSED`. */
uint8_t dos_find_channel(const dos_unit_t* const unit, const uint8_t secondary) {
    // Inspect `LINTAB[secondary]` without altering channel or pointer state.
    if (secondary >= DOS_CMDSA) {
        return DOS_UNUSED;
    }
    const uint8_t entry = unit->lintab[secondary];
    return entry == DOS_UNUSED ? DOS_UNUSED : (entry & 0x0fu);
}

/** Apply a decoded secondary, OPEN, or CLOSE byte after transport synchronization (`DCDE70`). */
void dos_input_address(dos_unit_t* const unit, dos_media_bank_t* const media, const dos_model_t model,
                       const uint8_t command, const bool listening) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/ieee#L64
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/ieee#L65
    //
    // `DCDE70` updates `ORGSA` and `SA`, invoking `CLOSE` immediately on `$E0 | sa`.
    // Reselecting before `UNLISTEN` clears an undispatched EOI (`cmdwat`), while
    // retaining non-EOI `BUFTAB[CBPTR]` progress for split multi-frame commands.
    ++unit->epoch;
    if (model != DOS_MODEL_NONE && unit->model == DOS_MODEL_NONE) {
        const uint8_t saved_idx = unit->unit_index;
        dos_init(unit, model, saved_idx);
    }
    if (dos_busy(unit)) {
        return;
    }
    dos_sync_wpsw_unit(unit, media);

    if (unit->cmdwat) {
        unit->cmdwat = false;
        unit->buftab[DOS_CMD_BUF] = 0u;
    }
    unit->collecting = false;
    dos_atn_begin(unit);

    const uint8_t cls = command & 0xe0u;
    if (cls == 0xe0u) {
        vet(listening, "native OPEN/CLOSE requires a routed listener");
        unit->lsnact = unit->lsnadr;
        unit->tlkact = 0u;
        unit->adrsed = 0x20u;
        unit->orgsa = command;
        unit->sa = command & 0x0fu;
        if ((command & 0xf0u) == 0xf0u) {
            unit->collecting = true;
        } else {
            (void)dos_close(unit, media, model, command & 0x0fu);
        }
        return;
    }

    vet((command & 0xf0u) == 0x60u, "invalid native secondary command $%02x", command);
    unit->adrsed = 0x20u;
    unit->orgsa = command;
    unit->sa = command & 0x0fu;
    if (listening) {
        unit->lsnact = unit->lsnadr;
        unit->tlkact = 0u;
        if ((command & 0x0fu) == DOS_CMDSA) {
            unit->collecting = true;
        }
    } else {
        unit->tlkact = unit->tlkadr;
        unit->lsnact = 0u;
    }
}

/** Accept one routed command/OPEN input byte and record EOI without dispatching (`tst2:L42..L50`). */
void dos_input_put(dos_unit_t* const unit, const uint8_t byte, const bool eoi) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tst2#L84
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tst2#L44
    //
    // Mirrors `L42..L50` (with the `4040-revision2` `tst2:87` `CMP #59` receive limit),
    // appending up to `59` bytes into `CMDBUF` and latching `CMDWAT` on EOI.
    if (!unit->collecting || dos_busy(unit)) {
        return;
    }
    ++unit->epoch;
    unit->lindx = DOS_CMDCHN;
    const uint8_t off = unit->buftab[DOS_CMD_BUF];
    if (off < DOS_CMD_CAPACITY) {
        unit->bufs[DOS_CMD_BUF][off] = byte;
        unit->buftab[DOS_CMD_BUF] = (uint8_t)(off + 1u);
    }
    if (eoi) {
        unit->cmdwat = true;
    }
}

/** Route data or collect OPEN/command input on the addressed listener (`LISTEN`). */
bool dos_listen_put(dos_unit_t* const unit, dos_media_bank_t* const media, const uint8_t byte, const bool eoi) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/ieee#L97
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/ieee#L98
    //
    // `LISTEN` checks `FNDWCH` + `(CHNRDY & 1)` (`LSN10`), `(ORGSA & $F0) == $F0` (`LSN15`),
    // or `SA == 1` (`LSN25`, which accepts and discards bytes on an unopened `SAVE` channel
    // until ATN), then latches `DATA`/`EOIFLG` and invokes `PUT` (`LSN30..LSN40`).
    if (dos_busy(unit) || unit->lsnact == 0u) {
        return false;
    }
    ++unit->epoch;

    bool can_put = false;
    if (dos_fndwch(unit) && (unit->chnrdy[unit->lindx] & 1u) != 0u) {
        can_put = true;
    } else if ((unit->orgsa & 0xf0u) == 0xf0u) {
        can_put = true;
    } else if (unit->sa == 1u) {
        // `LSN25`: unopened `SA 1` (`SAVE`) accepts and discards incoming bytes.
        return true;
    }
    if (!can_put) {
        return false;
    }

    unit->data = byte;
    unit->eoiflg = eoi ? 0x00u : DOS_EOISND;
    dos_ctx_t ctx = {.unit = unit, .media = media, .unit_index = unit->unit_index, .trap_armed = true};
    if (setjmp(ctx.cmderr_env) == 0) {
        dos_put(&ctx);
    } else {
        dos_idle_housekeeping(unit, media, unit->unit_index);
    }
    return true;
}

/** Report whether an EOI-terminated command or OPEN record awaits dispatch (`CMDWAT`). */
bool dos_input_ready(const dos_unit_t* const unit) {
    // True when an EOI-terminated `CMDBUF` frame awaits `IDLE` -> `PARSXQ` dispatch.
    return unit->cmdwat && !dos_busy(unit);
}

/** Complete `UNLISTEN` and execute any pending `CMDWAT` command or `OPEN` (`IDLE`/`VIDLE`). */
void dos_input_dispatch(dos_unit_t* const unit, dos_media_bank_t* const media, const unsigned int index) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/ieee#L42
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/ieee#L43
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/idle#L4
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/idle#L5
    //
    // Models `DCDE20` (`UNLSN` clearing `LSNACT` and `ADRSED`) followed by `IDLE`/`VIDLE`
    // clearing `CMDWAT` and invoking `PARSXQ` before `IDLE2`/`IDL1` housekeeping.
    if (dos_busy(unit)) {
        return;
    }
    ++unit->epoch;
    unit->unit_index = (uint8_t)(index & 0x07u);
    unit->lsnadr = (uint8_t)(0x28u | unit->unit_index);
    unit->tlkadr = (uint8_t)(0x48u | unit->unit_index);
    unit->collecting = false;
    dos_sync_wpsw_unit(unit, media);
    dos_atn_begin(unit);
    unit->lsnact = 0u;
    unit->adrsed = 0u;

    if (unit->cmdwat) {
        unit->cmdwat = false;
        dos_ctx_t ctx = {.unit = unit, .media = media, .unit_index = unit->unit_index, .trap_armed = true};
        if (setjmp(ctx.cmderr_env) == 0) {
            dos_parsxq(&ctx);
        }
    }
    if (!dos_busy(unit)) {
        dos_idle_housekeeping(unit, media, unit->unit_index);
    }
}

/** Start a direct, directory, ordinary-file, or REL OPEN on `secondary`. */
void dos_open(dos_unit_t* const unit, dos_media_bank_t* const media, const unsigned int index, const uint8_t secondary,
              const uint8_t* const name, const unsigned int length) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/ieee#L64
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/ieee#L65
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/open#L9
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/open#L9
    //
    // Stages up to `DOS_CMD_CAPACITY` (`59`) bytes into `CMDBUF` with `ORGSA = $F0 | sa`
    // and `CMDWAT = true`, then dispatches through `dos_input_dispatch` (`PARSXQ -> OPEN`).
    vet(!dos_busy(unit), "dos_open requires idle unit");
    if (media != NULL && index < DOS_MEDIA_UNIT_COUNT && media->units[index].model != DOS_MODEL_NONE &&
        unit->model == DOS_MODEL_NONE) {
        dos_init(unit, media->units[index].model, index);
    }
    ++unit->epoch;
    unit->unit_index = (uint8_t)(index & 0x07u);
    unit->lsnadr = (uint8_t)(0x28u | unit->unit_index);
    unit->tlkadr = (uint8_t)(0x48u | unit->unit_index);

    const unsigned int copy_len = length > DOS_CMD_CAPACITY ? DOS_CMD_CAPACITY : length;
    if (copy_len != 0u) {
        memcpy(unit->bufs[DOS_CMD_BUF], name, copy_len);
    }
    unit->buftab[DOS_CMD_BUF] = (uint8_t)copy_len;
    unit->orgsa = (uint8_t)(0xf0u | (secondary & 0x0fu));
    unit->sa = secondary & 0x0fu;
    unit->lsnact = 0u;
    unit->tlkact = 0u;
    unit->collecting = false;
    unit->cmdwat = true;
    dos_input_dispatch(unit, media, unit->unit_index);
}

/** Close `secondary` (`0..15`), returning false while `@:` `DELFIL` remains pending or on error. */
bool dos_close(dos_unit_t* const unit, dos_media_bank_t* const media, const dos_model_t model,
               const uint8_t secondary) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/ieee#L64
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/ieee#L65
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/close#L4
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/close#L5
    //
    // Executes `DCDE70 -> CLOSE` under an armed `cmderr_env` guard, returning `false`
    // if `CMDERR`/`ERROR` unwound or if an `@:` `CLSDIR` `DELFIL` yielded across slices.
    (void)model;
    if (dos_busy(unit)) {
        return false;
    }
    ++unit->epoch;
    dos_sync_wpsw_unit(unit, media);
    dos_atn_begin(unit);
    unit->orgsa = (uint8_t)(0xe0u | (secondary & 0x0fu));
    unit->sa = secondary & 0x0fu;
    // `DOS_4040/ieee#L48-L77` and `DOS_8250/ieee#L50-L78`: `DCDE70` executes `JSR CLOSE`
    // while `LSNACT == LSNADR` (before `UNLISTEN` clears `LSNACT`), which 4040 `CMDER3`
    // (`DOS_4040/erproc#L235-L269`) requires to run `LSNERR -> FRECHN` on `CLOSE` errors.
    unit->lsnact = unit->lsnadr;
    unit->tlkact = 0u;
    unit->adrsed = 0x20u;

    dos_ctx_t ctx = {.unit = unit, .media = media, .unit_index = unit->unit_index, .trap_armed = true};
    if (setjmp(ctx.cmderr_env) != 0) {
        unit->adrsed = 0u;
        dos_idle_housekeeping(unit, media, unit->unit_index);
        return false;
    }
    dos_rom_close(&ctx);
    if (dos_work_pending(unit)) {
        return false;
    }
    unit->lsnact = 0u;
    unit->adrsed = 0u;
    dos_idle_housekeeping(unit, media, unit->unit_index);
    return true;
}

/** Find the readable secondary address (`0..14`) currently bound to `channel` (`0..5`), or `DOS_UNUSED`. */
static uint8_t find_readable_sa(const dos_unit_t* const unit, const uint8_t channel) {
    // Reverse `LINTAB[0..14]` lookup for `dos_stage` and `dos_get`.
    for (uint8_t sa = 0u; sa < DOS_CMDSA; ++sa) {
        const uint8_t entry = unit->lintab[sa];
        if (entry != DOS_UNUSED && (entry & 0x80u) == 0u && (entry & 0x0fu) == channel) {
            return sa;
        }
    }
    return DOS_UNUSED;
}

/** Execute one guarded `dos_rom_get` step, returning false on `CMDERR`/`ERROR` or forbidden `WRITE`. */
static bool step_get_guarded(dos_unit_t* const unit, dos_media_bank_t* const media, const uint8_t sa,
                             const uint8_t channel, const bool forbid_writes) {
    // Runs one `TLK30` `GET` step under `setjmp`, optionally rejecting disk writes during `dos_stage`.
    unit->sa = sa;
    unit->lindx = channel;
    dos_ctx_t ctx = {
        .unit = unit,
        .media = media,
        .unit_index = unit->unit_index,
        .trap_armed = true,
        .forbid_writes = forbid_writes,
    };
    if (setjmp(ctx.cmderr_env) != 0) {
        return false;
    }
    dos_rom_get(&ctx);
    return true;
}

/** Preview up to `capacity` bytes on file channel `channel` (`0..5`) without mutating `*unit` or disk state. */
unsigned int dos_stage(dos_unit_t* const unit, dos_media_bank_t* const media, const uint8_t channel,
                       uint8_t* const output, const unsigned int capacity, bool* const eoi) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/ieee#L167
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/ieee#L168
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tst4#L14
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tst4#L12
    //
    // `TLK10` presents `CHNDAT[lindx]` and `!(CHNRDY[lindx] & EOISND)` before `TLK30`
    // advances `GET`. Snapshot-backed staging leaves `*unit` untouched at its pre-burst
    // state while stepping `tx_cache.post_state` up to `n - 1` times with `forbid_writes`
    // armed, so full-chunk consumption in `dos_get` commits in O(1) without re-reading
    // sectors while partial/abandoned previews have zero side effects.
    vet(channel < DOS_FILE_CHANNEL_COUNT && capacity <= DOS_STAGE_CAPACITY && eoi != NULL &&
            (capacity == 0u || output != NULL),
        "invalid native staging window");
    *eoi = false;
    if (capacity == 0u || dos_busy(unit)) {
        return 0u;
    }

    const uint8_t sa = find_readable_sa(unit, channel);
    if (sa == DOS_UNUSED || (unit->chnrdy[channel] & DOS_TALKER) == 0u) {
        return 0u;
    }

    output[0] = unit->chndat[channel];
    if ((unit->chnrdy[channel] & DOS_EOISND) == 0u) {
        *eoi = true;
        return 1u;
    }
    if (capacity == 1u) {
        return 1u;
    }

    tx_cache.owner = NULL;
    tx_cache.post_state = *unit;
    dos_unit_t* const sim = &tx_cache.post_state;
    sim->tlkact = sim->tlkadr;
    sim->lsnact = 0u;
    sim->adrsed = 0x20u;
    sim->orgsa = (uint8_t)(0x60u | sa);

    unsigned int n = 1u;
    bool clean_post_state = true;
    while (n < capacity) {
        if (!step_get_guarded(sim, media, sa, channel, true) || dos_busy(sim) ||
            (sim->chnrdy[channel] & DOS_TALKER) == 0u) {
            clean_post_state = false;
            break;
        }

        output[n] = sim->chndat[channel];
        const bool is_last = (sim->chnrdy[channel] & DOS_EOISND) == 0u;
        ++n;
        if (is_last) {
            *eoi = true;
            break;
        }
    }

    if (clean_post_state && n >= 2u) {
        tx_cache.owner = unit;
        tx_cache.epoch = unit->epoch;
        tx_cache.channel = channel;
        tx_cache.sa = sa;
        tx_cache.count = n;
    }
    return n;
}

/** Commit `count` consumed FIFO bytes on file channel `channel` (`0..5`). */
void dos_get(dos_unit_t* const unit, dos_media_bank_t* const media, const uint8_t channel, const unsigned int count) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/ieee#L183
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/ieee#L184
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tst4#L14
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tst4#L12
    //
    // Commits `count` NRFD-handshaken talker bytes via `TLK30` `GET`. Adopts `tx_cache.post_state`
    // in O(1) when all `tx_cache.count` previewed bytes were consumed without an intervening
    // epoch change, or replays exact `GET` steps for partial bursts and dirty-buffer flushes.
    vet(channel < DOS_FILE_CHANNEL_COUNT, "invalid native GET channel %u", channel);
    if (count == 0u || dos_busy(unit)) {
        return;
    }

    const uint8_t sa = find_readable_sa(unit, channel);
    if (sa == DOS_UNUSED) {
        // Channel was closed between `dos_stage` and `dos_get` (for example by DOS 2.7 `CLDCHN`
        // on a media transition during `dos_output_get`). Discard any cached snapshot cleanly.
        ++unit->epoch;
        if (tx_cache.owner == unit) {
            tx_cache.owner = NULL;
        }
        return;
    }

    unsigned int remaining = count;
    if (tx_cache.owner == unit && tx_cache.epoch == unit->epoch && tx_cache.channel == channel && tx_cache.sa == sa &&
        count == tx_cache.count) {
        // Fast O(1) commit for full-burst consumption: adopt the `(count - 1)`-stepped state
        // and execute only the final byte's `GET`.
        const uint32_t next_epoch = unit->epoch + 1u;
        *unit = tx_cache.post_state;
        unit->epoch = next_epoch;
        tx_cache.owner = NULL;
        remaining = 1u;
    } else {
        ++unit->epoch;
        if (tx_cache.owner == unit) {
            tx_cache.owner = NULL;
        }
    }

    unit->tlkact = unit->tlkadr;
    unit->lsnact = 0u;
    unit->adrsed = 0x20u;
    unit->orgsa = (uint8_t)(0x60u | sa);

    for (unsigned int i = 0u; i < remaining; ++i) {
        if (!step_get_guarded(unit, media, sa, channel, false)) {
            dos_idle_housekeeping(unit, media, unit->unit_index);
            return;
        }
    }
}

/** Preview up to `capacity` unread status bytes via `dos_geterc` without mutating `*unit` or `tx_cache`. */
unsigned int dos_status_stage(const dos_unit_t* const unit, uint8_t* const output, const unsigned int capacity,
                              bool* const eoi) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tst4#L81
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tst4#L71
    //
    // Previews `ERRCHN` (`CHNDAT[ERRCHN]`, `CHNRDY[ERRCHN]`) by stepping `GETERC`
    // on `.bss` `unit_scratch` while `dos_busy(unit)` is false (matching `SEI`
    // masking IEEE `TALK` while foreground `PARSXQ` is still running).
    vet(eoi != NULL && (capacity == 0u || output != NULL), "invalid status staging arguments");
    *eoi = false;
    if (capacity == 0u || dos_busy(unit)) {
        return 0u;
    }

    unit_scratch = *unit;
    unsigned int n = 0u;
    while (n < capacity && (unit_scratch.chnrdy[DOS_ERRCHN] & DOS_TALKER) != 0u) {
        output[n++] = unit_scratch.chndat[DOS_ERRCHN];
        if ((unit_scratch.chnrdy[DOS_ERRCHN] & DOS_EOISND) == 0u) {
            *eoi = true;
            break;
        }
        dos_geterc(&unit_scratch);
    }
    return n;
}

/** Advance `ERRCHN` by `count` consumed bytes, resetting to `00, OK` upon CR consumption. */
void dos_status_get(dos_unit_t* const unit, const dos_model_t model, const unsigned int count) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tst4#L81
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/erproc#L303
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tst4#L71
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/erproc#L402
    //
    // Commits `count` consumed status bytes through `GETERC`, which reloads
    // `00, OK,00,00` (`OKERR`) once the trailing CR byte with EOI is consumed.
    (void)model;
    if (count == 0u || dos_busy(unit)) {
        return;
    }
    ++unit->epoch;
    for (unsigned int i = 0u; i < count; ++i) {
        dos_geterc(unit);
    }
}

/** Return retained status progress for transport diagnostics without exposing text. */
dos_status_progress_t dos_status_progress(const dos_unit_t* const unit) {
    // Host diagnostic helper computing consumed vs. total status bytes from `dos_status_stage`.
    uint8_t scratch[DOS_STAGE_CAPACITY];
    bool dummy_eoi = false;
    const unsigned int rem = dos_status_stage(unit, scratch, sizeof(scratch), &dummy_eoi);
    const unsigned int total = unit->status_len >= rem ? unit->status_len : rem;
    return (dos_status_progress_t){.position = total - rem, .length = total};
}

/** Resolve a secondary and preview up to `capacity` bytes into `output`. */
unsigned int dos_output_stage(dos_unit_t* const unit, dos_media_bank_t* const media, const uint8_t secondary,
                              uint8_t* const output, const unsigned int capacity, bool* const eoi,
                              dos_source_t* const source) {
    // Host transport talker router selecting `ERRCHN` (`SA == 15`) or open file channel `0..5`.
    if (!dos_busy(unit)) {
        dos_sync_wpsw_unit(unit, media);
    }
    source->status = secondary == DOS_CMDSA;
    source->channel = source->status ? DOS_UNUSED : dos_find_channel(unit, secondary);
    if (source->status) {
        return dos_status_stage(unit, output, capacity, eoi);
    }
    if (source->channel == DOS_UNUSED) {
        *eoi = false;
        return 0u;
    }
    return dos_stage(unit, media, source->channel, output, capacity, eoi);
}

/** Commit actual NRFD consumption against the source captured by `dos_output_stage`. */
void dos_output_get(dos_unit_t* const unit, dos_media_bank_t* const media, const dos_model_t model,
                    const dos_source_t source, const unsigned int count) {
    // Host transport commit router matching `dos_output_stage`.
    if (!dos_busy(unit)) {
        dos_sync_wpsw_unit(unit, media);
    }
    if (source.status) {
        dos_status_get(unit, model, count);
    } else {
        dos_get(unit, media, source.channel, count);
    }
}

/** Close and drain `sa` under a `setjmp` guard, returning false on `CMDERR`/`ERROR` or stall. */
static bool finalize_close_sa_guarded(dos_unit_t* const unit, dos_media_bank_t* const media, const uint8_t sa) {
    // Runtime IEEE `CLOSE` (`dos_close`) yields across `DOS_SLICE_SECTORS` on `@:` `DELFIL`.
    // Host-initiated menu mount, diagnostic unmount, and PET hardware reset call `dos_finalize`
    // once while the bus is quiescent and require complete persistence in that transaction.
    unit->orgsa = (uint8_t)(0xe0u | sa);
    unit->sa = sa;
    unit->lsnact = 0u;
    unit->tlkact = 0u;

    dos_ctx_t ctx = {.unit = unit, .media = media, .unit_index = unit->unit_index, .trap_armed = true};
    if (setjmp(ctx.cmderr_env) != 0) {
        return false;
    }
    if (dos_clschn(&ctx, 3u)) {
        unit->bulk.u.chain.outer_sa = sa;
        while (dos_work_pending(unit) && !unit->stalled) {
            dos_ctx_t wctx = {.unit = unit, .media = media, .unit_index = unit->unit_index, .trap_armed = true};
            if (setjmp(wctx.cmderr_env) != 0) {
                return false;
            }
            dos_resume_close_delfil(&wctx);
        }
    }
    return !unit->stalled;
}

/** Flush `drv` BAM under a `setjmp` guard, returning false on `CMDERR`/`ERROR`. */
static bool finalize_mo10_guarded(dos_unit_t* const unit, dos_media_bank_t* const media, const uint8_t drv) {
    // Flushes deferred `NXDRBK` BAM updates from REL `ADDFIL` (`rel_dir_bam_dirty`) during `dos_finalize`.
    dos_ctx_t ctx = {.unit = unit, .media = media, .unit_index = unit->unit_index, .trap_armed = true};
    if (setjmp(ctx.cmderr_env) != 0) {
        return false;
    }
    dos_mo10(&ctx, drv);
    return true;
}

/** Finalize open writers, direct channels, and dirty REL BAM state before host unmount/reset. */
bool dos_finalize(dos_unit_t* const unit, dos_media_bank_t* const media) {
    // Host lifecycle boundary invoked before media replacement, unmount, or PET reset.
    // Closes published open writers, dirty `#` channels, and deferred REL BAM state,
    // flushing host storage after each step and rolling channel state back via `unit_scratch`
    // (while retaining the formatted error in `ERRBUF`) if any close or flush fails.
    if (dos_work_pending(unit)) {
        return false;
    }
    if (tx_cache.owner == unit) {
        tx_cache.owner = NULL;
    }
    const bool was_stalled = unit->stalled;
    unit->stalled = false;
    ++unit->epoch;

    for (int sa = 14; sa >= 0; --sa) {
        const uint8_t entry = unit->lintab[sa];
        if (entry == DOS_UNUSED) {
            continue;
        }
        const uint8_t lx = entry & 0x0fu;
        const uint8_t ft = (unit->filtyp[lx] >> 1u) & 0x07u;
        const bool is_rel = ft == DOS_RELTYP;
        const bool is_direct = ft == DOS_DIRTYP;
        const bool is_seq_writer = (entry & 0x80u) != 0u && ft < DOS_RELTYP;
        if (!is_rel && !is_direct && !is_seq_writer) {
            continue;
        }

        if ((is_rel || is_seq_writer) && (unit->dir_published & (1u << lx)) == 0u) {
            // An `OPNWCH` channel that stalled before `ADDFIL` (such as `RS = 0` `NULBUF`)
            // has no published directory entry (`dsec`/`dind` unset) and must not run `CLSDIR`.
            unit_scratch = *unit;
            const uint8_t drv = unit->filtyp[lx] & 1u;
            unit->sa = (uint8_t)sa;
            dos_frechn(unit);
            if (media != NULL && media->units[unit->unit_index].slots[drv].dirty &&
                dos_media_flush_unit(media, unit->unit_index) != DOS_MEDIA_OK) {
                dos_status(unit, unit->model, DOS_STATUS_WRITE_ERROR, 0u, 0u);
                goto rollback_with_error;
            }
            continue;
        }

        if (is_direct) {
            // A clean `#` channel has no file metadata to close and must not overwrite
            // `18/0` with cold uninitialized 4040 BAM RAM during host unmount/eject.
            unit->lindx = lx;
            const uint8_t act = dos_getact(unit);
            const uint8_t drv = act < DOS_PAGE_COUNT ? (unit->lstjob[act] & 1u) : 0u;
            if (unit->mdirty[drv] == 0u) {
                unit_scratch = *unit;
                unit->sa = (uint8_t)sa;
                dos_frechn(unit);
                if (media != NULL && media->units[unit->unit_index].slots[drv].dirty &&
                    dos_media_flush_unit(media, unit->unit_index) != DOS_MEDIA_OK) {
                    dos_status(unit, unit->model, DOS_STATUS_WRITE_ERROR, 0u, 0u);
                    goto rollback_with_error;
                }
                continue;
            }
        }

        unit_scratch = *unit;
        if (!finalize_close_sa_guarded(unit, media, (uint8_t)sa)) {
            goto rollback_with_error;
        }
        if (media != NULL && dos_media_flush_unit(media, unit->unit_index) != DOS_MEDIA_OK) {
            dos_status(unit, unit->model, DOS_STATUS_WRITE_ERROR, 0u, 0u);
            goto rollback_with_error;
        }
    }

    for (uint8_t drv = 0u; drv < DOS_MEDIA_SLOTS_PER_UNIT; ++drv) {
        if ((unit->rel_dir_bam_dirty & (1u << drv)) == 0u) {
            continue;
        }
        unit_scratch = *unit;
        if (!finalize_mo10_guarded(unit, media, drv)) {
            goto rollback_with_error;
        }
        if (media != NULL && dos_media_flush_unit(media, unit->unit_index) != DOS_MEDIA_OK) {
            dos_status(unit, unit->model, DOS_STATUS_WRITE_ERROR, 0u, 0u);
            goto rollback_with_error;
        }
    }
    return true;

rollback_with_error:;
    const uint8_t saved_err_ptr = unit->buftab[DOS_ERR_PTR_SLOT];
    const uint8_t saved_err_page = unit->bufpage[DOS_ERR_PTR_SLOT];
    const uint8_t saved_err_lst = unit->lstchr[DOS_ERRCHN];
    const uint8_t saved_err_dat = unit->chndat[DOS_ERRCHN];
    const uint8_t saved_err_rdy = unit->chnrdy[DOS_ERRCHN];
    const uint8_t saved_stat_len = unit->status_len;
    uint8_t saved_errbuf[DOS_STATUS_TEXT_MAX];
    memcpy(saved_errbuf, &unit->bufs[DOS_CMD_BUF][DOS_ERRBUF_OFFSET], sizeof(saved_errbuf));

    *unit = unit_scratch;
    unit->stalled = was_stalled;
    memcpy(&unit->bufs[DOS_CMD_BUF][DOS_ERRBUF_OFFSET], saved_errbuf, sizeof(saved_errbuf));
    unit->buftab[DOS_ERR_PTR_SLOT] = saved_err_ptr;
    unit->bufpage[DOS_ERR_PTR_SLOT] = saved_err_page;
    unit->lstchr[DOS_ERRCHN] = saved_err_lst;
    unit->chndat[DOS_ERRCHN] = saved_err_dat;
    unit->chnrdy[DOS_ERRCHN] = saved_err_rdy;
    unit->status_len = saved_stat_len;
    ++unit->epoch;
    return false;
}
