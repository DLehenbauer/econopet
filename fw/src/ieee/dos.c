// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#include "pch.h"

#include "dos.h"

#include <stdio.h>
#include <string.h>

#include "fatal.h"
#include "ieee/ieee_protocol.h"

// Native drive DOS layer of EconoPET's IEEE-488 support.
//
// This file implements the file/channel semantics behind decoded IEEE
// operations: filename lookup, directories, ordinary read/write channels,
// BAM allocation, persisted CLOSE, and retained error-channel status.
// dos.h defines the bounded per-unit state and the interface to this layer.
//
// Above this layer, gw/EconoPET/src/ieee.sv performs the electrical bus
// handshake and exposes byte FIFOs through SPI/Wishbone. ieee_drive.c services
// that transport, handles device addressing and listener/talker routing,
// schedules DOS work, and routes data/status streams. This layer collects and
// dispatches OPEN/command input and interprets secondary channels. The facade
// stages our output into the transmit FIFO and reports actual GET progress.
// This file does not drive bus lines, access SPI registers, or select primary
// addresses.
//
// Below this layer, dos_media.c validates and binds image pairs, selects the
// unit's drive model, guards media identities, and performs sector I/O through
// borrowed callbacks. diskimage.c supplies raw D64/D80/D82 format detection
// and track/sector geometry. The ieee_drive.c facade owns the backing files
// and coordinates mount/reset lifetimes. This DOS layer interprets directory
// entries and file links, but does not open host files or manage their handles.
//
// The adaptation strategy is to express the original ROM's DOS algorithms,
// resource limits, and externally observable byte/status behavior in ordinary
// C state and operations, not translate individual 6502 instructions. Logical
// channels and two-buffer ownership become bounded structs and allocation
// state. Sector callbacks replace controller jobs, without emulating a 6502,
// GCR hardware, or mechanical retry loops. Directory search yields between
// sectors, and FIFO staging previews data separately from committed GET
// consumption so an interrupted TALK does not consume an unsent suffix.
//
// ROM correspondence uses mist64/cbmsrc at commit
// 01bd60f162ef92212ef0cb67546ae8f42be34168. The 4040 target is DOS 2.0
// revision 2 (901468-14/-15/-16), with the approved source overlays recorded
// in tools/drive-roms/drive-emulation-roms.json rather than the unmodified
// revision-1 source (notably tst2's 59-byte receive limit, tst3:GETBUF's
// previous-job wait, block:BW20's LINDX reload before RNGET2, opchnl:OW20's
// MAPOUT call before OROW, and record:POSBUF/P80's DBLBUF swap before STRDBL).
// The 8050/8250 target is shared full-size MPI DOS 2.7 (901887-01/901888-01),
// with single- or double-sided behavior selected by the media model (excluding
// earlier DOS 2.5 and 8250LP ROMs). Each function's first implementation
// comment links its relevant pinned ROM source units. Byte-reader helpers come
// from tst2 in both builds, not the duplicate listing after the archived 4040
// opchnl unit's first .END.
//
// This is not complete ROM compatibility. Native REL and REL-dependent commands
// are implemented, but full controller-error translation and physical timing
// remain outside this layer. Bounded malformed-image policies are adaptations.
// Walkthroughs below distinguish ROM behavior from staging/resource policies
// and known incomplete paths rather than presenting all C choices as native.

_Static_assert(sizeof(dos_unit_t) <= 4096 + DOS_MEDIA_SLOTS_PER_UNIT * DISKIMAGE_SECTOR_SIZE,
               "native unit state exceeds its native budget plus two BAM sectors");
_Static_assert(DOS_FILE_CHANNEL_COUNT + 2 == DOS_CHANNEL_COUNT, "command and error channels must remain reserved");

// ROM 4040 lookup:SRCHST begins directory lookup on track 18.
#define DOS_DIRECTORY_TRACK_4040 18u

// ROM DOS_8250 begin:CONFIG sets DIRTRK to 39 for both 8050 and 8250 modes.
// lookup:SRCHST uses DIRTRK as the directory search track.
#define DOS_DIRECTORY_TRACK_8050 39u

// ROM lookup:SRCHST starts at sector 1 on either model's directory track.
#define DOS_DIRECTORY_FIRST_SECTOR 1u
#define DOS_DIRECTORY_LAST_MARKER 0xffu

// BP05 accepts PET cursor-right as a separator alongside spaces and commas.
#define DOS_BLOCK_PARAMETER_SKIP 29u
#define DOS_BLOCK_FIRST_SECONDARY 2u
#define DOS_BLOCK_PARAMETER_START 3u
#define DOS_BLOCK_MIN_COUNT 1u
#define DOS_BAM_VERSION_OFFSET 2u
#define DOS_VERSION_4040 'A'
#define DOS_VERSION_8050 'C'

// ROM lookup:SEARCH advances by 32 bytes with DIRBUF at the entry's type byte.
// C addresses the slot's beginning instead, placing the type byte at offset 2.
#define DOS_DIRECTORY_TYPE_OFFSET 2u

// ROM lookup:COMPAR/CP40 reads the first data track one byte past DIRBUF.
// Relative to the C slot pointer, that track is at offset 3.
#define DOS_DIRECTORY_TRACK_OFFSET 3u

// ROM lookup:COMPAR/CP40 reads the first data sector two bytes past DIRBUF.
// Relative to the C slot pointer, that sector is at offset 4.
#define DOS_DIRECTORY_SECTOR_OFFSET 4u

// ROM lookup:COMPAR compares the 16-byte name beginning three bytes past DIRBUF.
// Relative to the C slot pointer, the name begins at offset 5.
#define DOS_DIRECTORY_NAME_OFFSET 5u

// ROM lookup:COMPAR/CP40 extracts the on-disk closed flag before encoding FILDAT.
// C tests bit 7 of the directory type byte directly, not the encoded FILDAT.
#define DOS_FILE_CLOSED_MASK 0x80u

// ROM lookup:COMPAR/CP40 encodes the on-disk file type into FILDAT.
// C extracts the type directly from the directory byte's low three bits.
#define DOS_FILE_TYPE_MASK 7u
#define DOS_FILE_TYPE_NIBBLE_MASK 0x0fu

#define DOS_FILE_LOCKED_MASK 0x40u
#define DOS_FILE_REPLACED_MASK 0x20u
#define DOS_DIRECTORY_REPLACE_TRACK 28u
#define DOS_DIRECTORY_REPLACE_SECTOR 29u
#define DOS_DIRECTORY_BLOCKS_LOW 30u
#define DOS_DIRECTORY_BLOCKS_HIGH 31u
#define DOS_DIRECTORY_INTERLEAVE 3u
#define DOS_DATA_INTERLEAVE_4040 10u
#define DOS_DATA_INTERLEAVE_8050 5u
#define DOS_BAM_TRACK_8050 38u
#define DOS_BAM_TRACKS_PER_PART 50u
#define DOS_BAM_PART_INTERLEAVE 3u
#define DOS_DIRECTORY_LINE_SIZE 32u
#define DOS_DIRECTORY_INITIAL_FILL_SIZE 256u
#define DOS_DIRECTORY_INITIAL_FILL_ROWS (DOS_DIRECTORY_INITIAL_FILL_SIZE / DOS_DIRECTORY_LINE_SIZE)
#define DOS_DIRECTORY_PREFILL_FLAG 0x80u
#define DOS_DIRECTORY_PREFILL_COUNT_MASK 0x0fu
#define DOS_DIRECTORY_NAME_SIZE 27u
#define DOS_DIRECTORY_PATTERN_DRIVE_OFFSET DISKIMAGE_FILENAME_SIZE
#define DOS_DIRECTORY_PATTERN_LENGTH_OFFSET (DISKIMAGE_FILENAME_SIZE + 1u)
#define DOS_DIRECTORY_PATTERN_FLAGS_OFFSET (DISKIMAGE_FILENAME_SIZE + 2u)
#define DOS_DIRECTORY_PATTERN_SIZE (DISKIMAGE_FILENAME_SIZE + 3u)
#define DOS_DIRECTORY_PATTERN_OMITTED 0x01u
#define DOS_DIRECTORY_PATTERN_WILDCARD 0x02u
#define DOS_DIRECTORY_MATCHED_OFFSET (DOS_FILENAME_COUNT * DOS_DIRECTORY_PATTERN_SIZE)
#define DOS_DIRECTORY_SCANS_OFFSET (DOS_DIRECTORY_MATCHED_OFFSET + 1u)
#define DOS_DIRECTORY_WILDCARDS_OFFSET (DOS_DIRECTORY_MATCHED_OFFSET + 2u)
#define DOS_HEADER_NAME_4040 144u
#define DOS_HEADER_NAME_8050 6u
#define DOS_USER_SELECTOR_MASK 0x0fu
#define DOS_USER_WARM_RESET_INDEX 8u
#define DOS_USER_RESET_INDEX 9u
#define DOS_USER_INTERRUPT_INDEX 10u
#define DOS_SINGLETON_LAST_PHASE 4u
#define DOS_USER_BLOCK_READ_INDEX 0u
#define DOS_USER_BLOCK_WRITE_INDEX 1u
#define DOS_RENAME_TARGET 0u
#define DOS_RENAME_SOURCE 1u
#define DOS_RENAME_TARGET_FOUND (1u << DOS_RENAME_TARGET)
#define DOS_RENAME_SOURCE_FOUND (1u << DOS_RENAME_SOURCE)
#define DOS_RENAME_ALL_FOUND (DOS_RENAME_TARGET_FOUND | DOS_RENAME_SOURCE_FOUND)
#define DOS_DIRECTORY_SIDE_TRACK 21u
#define DOS_DIRECTORY_SIDE_SECTOR 22u
#define DOS_DIRECTORY_RECORD_SIZE 23u
#define DOS_INTERNAL_READ_SECONDARY 17u
#define DOS_INTERNAL_WRITE_SECONDARY 18u
#define DOS_COPY_DEFAULT_DRIVE 0x80u
#define DOS_COPY_PATTERN_INDEX 2u
#define DOS_COPY_PATTERN_FLAG 0x80u
// CPYDTD moves source text to end at 40. TRFNME overwrites bytes 3..18.
#define DOS_COPY_PATTERN_TEXT_LIMIT 21u

typedef enum {
    DOS_OPEN_REL_NONE,
    DOS_OPEN_REL_PREPARE,
    DOS_OPEN_REL_DIRECTORY,
    DOS_OPEN_REL_GROW_LINK,
    DOS_OPEN_REL_PUBLISH,
} dos_rel_open_phase_t;

typedef enum {
    DOS_COPY_SEARCH,
    DOS_COPY_MATCH_WAIT,
    DOS_COPY_APPEND,
    DOS_COPY_SOURCE,
    DOS_COPY_BYTES,
    DOS_COPY_CLOSE,
    DOS_COPY_ALL_NEXT,
    DOS_COPY_REL_CREATE,
    DOS_COPY_REL_FIRST,
    DOS_COPY_REL_FIRST_PEEK,
    DOS_COPY_REL_GET,
    DOS_COPY_REL_PEEK,
    DOS_COPY_REL_PUT,
    DOS_COPY_REL_END,
    DOS_COPY_REL_EXTEND,
    DOS_COPY_REL_WAIT,
} dos_copy_phase_t;

typedef enum {
    DOS_SCRATCH_SEARCH,
    DOS_SCRATCH_CHAIN,
    DOS_SCRATCH_BAM,
} dos_scratch_phase_t;

typedef enum {
    DOS_VALIDATE_INITIALIZE,
    DOS_VALIDATE_MAP,
    DOS_VALIDATE_SEARCH,
    DOS_VALIDATE_CHAIN,
    DOS_VALIDATE_WRITE,
    DOS_VALIDATE_RECOVER,
} dos_validate_phase_t;

#define DOS_DUPLICATE_LAST_BUFFER 10u
#define DOS_DISK_ID_OFFSET 18u
#define DOS_DISK_VERSION_OFFSET 21u

typedef enum {
    DOS_FORMAT_INITIALIZE,
    DOS_FORMAT_START,
    DOS_FORMAT_ERASE,
    DOS_FORMAT_MAP,
    DOS_FORMAT_DIRECTORY,
    DOS_FORMAT_DISK_HEADER,
    DOS_FORMAT_NEW_CHAIN,
    DOS_FORMAT_RESERVE,
    DOS_FORMAT_RELOAD,
    DOS_FORMAT_COPY_READ,
    DOS_FORMAT_COPY_WRITE,
    DOS_FORMAT_COPY_FINISH,
} dos_format_phase_t;

// Dispatch a completed command after the facade retires affected FIFO copies.
static bool command_start(dos_unit_t* unit, dos_media_bank_t* media, unsigned int index);

// Reload selected media without finalizing the channels INITIALIZE abandons.
static void initialize_work(dos_unit_t* unit, dos_media_bank_t* media);

// Search both rename names before updating only the source's directory entry.
static void rename_work(dos_unit_t* unit, dos_media_bank_t* media);

// Delete inactive unlocked entries, yielding while releasing their linked sectors.
static void scratch_work(dos_unit_t* unit, dos_media_bank_t* media);

// Copy named ordinary files through owned native internal channels.
static void copy_work(dos_unit_t* unit, dos_media_bank_t* media);

// Rebuild native allocation maps without finalizing abandoned writers.
static void validate_work(dos_unit_t* unit, dos_media_bank_t* media);

// Read one raw sector into an already owned direct page.
static void block_read_work(dos_unit_t* unit, dos_media_bank_t* media);
static void block_write_work(dos_unit_t* unit, dos_media_bank_t* media);
static void block_map_work(dos_unit_t* unit, dos_media_bank_t* media);

// PARSE searches one delimiter while retaining its bounded comma count.
static unsigned int command_delimiter(const uint8_t* bytes, unsigned int length, uint8_t delimiter,
                                      unsigned int* commas);

// Claim one shared logical channel and its two data buffers.
static uint8_t allocate_channel(dos_unit_t* unit, dos_media_ref_t reference, uint8_t secondary, unsigned int buffers);
static void directory_snapshot_work(dos_unit_t* unit, dos_media_bank_t* media);

// Service one pending REL read preparation or owned writer continuation.
static void rel_read_state(dos_unit_t* unit, dos_channel_t* channel);
static void rel_work(dos_unit_t* unit, dos_media_bank_t* media);
static void public_rel_open_work(dos_unit_t* unit, dos_media_bank_t* media);
static bool finish_public_rel_open(dos_unit_t* unit, dos_media_bank_t* media, uint8_t channel);

// Writable CLOSE retains all owned state until its storage operations succeed.
static bool finish_channel(dos_unit_t* unit, dos_media_bank_t* media, dos_channel_t* channel);

// Directory rows have their own bounded preview/GET path.
static unsigned int directory_stage(dos_unit_t* unit, dos_media_bank_t* media, dos_channel_t* channel, uint8_t* output,
                                    unsigned int capacity, bool* eoi);

// Retry a directory extension before publishing its first file entry.
static bool finish_directory_growth(dos_unit_t* unit, dos_media_bank_t* media, dos_channel_t* channel);

// Native NUMFRE is initialized once per disk and maintained by FRETS/USEDTS.
static bool free_blocks(dos_unit_t* unit, dos_media_bank_t* media, dos_media_ref_t reference, uint16_t* blocks);

// Validate recorded free counts before allocation or native MAPOUT.
static bool valid_bitmap(dos_unit_t* unit, dos_media_bank_t* media, dos_media_ref_t reference, uint8_t track,
                         const uint8_t* entry);

// Force native 4040 direct CLOSE to validate and write even an unchanged BAM.
static bool prepare_mapout_4040(dos_unit_t* unit, dos_media_bank_t* media, const dos_channel_t* channel);

// Release one logical channel and its owned buffers without executing CLOSE.
static void free_channel(dos_unit_t* unit, uint8_t channel);

// Complete ordinary or direct CLOSE persistence without releasing channel ownership on failure.
static bool finish_channel(dos_unit_t* unit, dos_media_bank_t* media, dos_channel_t* channel);

// Advance one cooperative CLSREL persistence step on channel index.
static void rel_close_work(dos_unit_t* unit, dos_media_bank_t* media, uint8_t index);

// Select the cached native BAM part containing a requested track.
static uint8_t* bam_entry(dos_unit_t* unit, dos_media_bank_t* media, dos_media_ref_t reference, uint8_t track);

// Select expanded ROM status text for supported DOS status codes.
static const char* status_text(const dos_status_code_t code, const dos_model_t model) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/erproc
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/erproc
    //
    // In both erproc units, ERRTAB associates BCD error numbers with compressed
    // strings. MOVERR (4040) or ERMOVE (DOS 2.7) expands tokens, including their
    // implied spaces. This switch stores the already-expanded spellings, so the
    // leading space in " OK" and " FILE NOT FOUND" is significant. Decimal C
    // enum values replace the ROM's BCD numbers.
    switch (code) {
    case DOS_STATUS_OK:
        return " OK";
    case DOS_STATUS_FILES_SCRATCHED:
        return " FILES SCRATCHED";
    case DOS_STATUS_READ_ERROR:
        return "READ ERROR";
    case DOS_STATUS_WRITE_ERROR:
        return " WRITE ERROR";
    case DOS_STATUS_WRITE_PROTECT:
        return " WRITE PROTECT ON";
    // ROM ERRTAB shares SYNTAX ERROR across these syntax codes.
    case DOS_STATUS_SYNTAX:
    case DOS_STATUS_INVALID_COMMAND:
    case DOS_STATUS_COMMAND_TOO_LONG:
    case DOS_STATUS_INVALID_NAME:
    case DOS_STATUS_NO_FILE:
        return "SYNTAX ERROR";
    case DOS_STATUS_NO_RECORD:
        return " RECORD NOT PRESENT";
    case DOS_STATUS_RECORD_OVERFLOW:
        return "OVERFLOW IN RECORD";
    case DOS_STATUS_FILE_TOO_LARGE:
        return " FILE TOO LARGE";
    case DOS_STATUS_FILE_OPEN:
        return " WRITE FILE OPEN";
    case DOS_STATUS_NOT_FOUND:
        return " FILE NOT FOUND";
    case DOS_STATUS_FILE_EXISTS:
        return " FILE EXISTS";
    case DOS_STATUS_TYPE_MISMATCH:
        return " FILE TYPE MISMATCH";
    case DOS_STATUS_NO_BLOCK:
        return "NO BLOCK";
    case DOS_STATUS_ILLEGAL_TRACK_SECTOR:
    case DOS_STATUS_ILLEGAL_SYSTEM_TRACK_SECTOR:
        return "ILLEGAL TRACK OR SECTOR";
    case DOS_STATUS_NO_CHANNEL:
        return "NO CHANNEL";
    case DOS_STATUS_DIRECTORY_ERROR:
        return "DIR ERROR";
    case DOS_STATUS_DISK_FULL:
        return " DISK FULL";
    // ROM ERRTAB's code 73 contains the model-specific version string.
    case DOS_STATUS_POWER_ON:
        return model == DOS_MODEL_4040 ? "CBM DOS V2" : "CBM DOS V2.7";
    // Code 74 exists in DOS 2.7 ERRTAB, not the pinned 4040 table. Using
    // it for an absent 4040 image is host policy, not native-ROM behavior.
    case DOS_STATUS_NOT_READY:
        return "DRIVE NOT READY";
    }

    // Unsupported enum values are programming errors, not ROM messages.
    fatal("unsupported native status %u", code);
}

// Publish a fresh error-channel record, starting at its first unread byte.
// Publishing replaces the retained status without consuming any bytes.
void dos_status(dos_unit_t* const unit, const dos_model_t model, const dos_status_code_t code, const uint8_t track,
                const uint8_t sector) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/erproc
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/erproc
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tst4
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tst4
    //
    // ROM erproc:ERRMSG/ERMSG2 (4040) and JERRMS/ERMSG2 (DOS 2.7) write the
    // error number, expanded message, track, and sector with comma separators.
    // BCDDEC/HEXDEC convert numbers. DOS 2.7 appends DRVNUM masked to one bit,
    // whereas 4040 ends after the sector. tst4:GETERC supplies CR and EOI.
    // Here snprintf combines formatting and that eventual CR in one record,
    // preserving the model-specific drive field and 4040's two-digit BCD wrap.
    const int length = model == DOS_MODEL_4040
                           ? snprintf(unit->status, sizeof(unit->status), "%02u,%s,%02u,%02u\r", code,
                                      status_text(code, model), track % 100u, sector % 100u)
                           : snprintf(unit->status, sizeof(unit->status), "%02u,%s,%02u,%02u,%u\r", code,
                                      status_text(code, model), track, sector, unit->selected_drive);
    // Detect internal overflow rather than publishing a truncated status.
    vet(length > 0 && (size_t)length < sizeof(unit->status), "native status overflow");

    // ROM error-buffer pointer/last-character state becomes a retained length
    // and unread position. Replacing the record restarts it without GET progress.
    unit->status_length = (uint8_t)length;
    unit->status_position = 0;
    unit->status_code = code;
}

// Remember the successful command's drive and publish a fresh OK status.
// Call only after success, not for errors or nonzero completion statuses.
static void command_end(dos_unit_t* const unit, const dos_model_t model) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/parsex
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/parsex
    //
    // ENDCMD checks ERWORD before entering SCREND with zero status and
    // track/sector. SCREND formats status and copies DRVNUM to LSTDRV.
    // C callers select this success-only path instead of testing ERWORD here.
    // LED handling, command-buffer clearing, internal-channel release, and
    // DOS 2.7's NODRV clearing are not performed by this helper.

    // Retain DRVNUM as LSTDRV for later default-drive selection. C saves it
    // before formatting status rather than after the ROM's ERRMSG call.
    unit->last_drive = unit->selected_drive;

    // Replace the retained response with model-specific OK and zero
    // track/sector, restarting its unread cursor without consuming bus data.
    dos_status(unit, model, DOS_STATUS_OK, 0, 0);
}

// Retire a failed command without changing its last-successful drive.
static void command_error(dos_unit_t* const unit, const dos_model_t model, const uint8_t secondary,
                          const dos_status_code_t code) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/erproc
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/erproc
    //
    // DOS 2.7 CMDER3 -> TLERR frees this SA's ordinary non-REL owner even
    // with no active bus role. DIRTYP exempts direct pages, and 4040's
    // idle-role path retains all owners.
    dos_status(unit, model, code, 0, 0);
    memset(unit->input.bytes, 0, DOS_COMMAND_LIMIT);
    if ((model == DOS_MODEL_8050 || model == DOS_MODEL_8250) && secondary != IEEE_COMMAND_CHANNEL) {
        const uint8_t channel = dos_find_channel(unit, secondary);
        if (channel != DOS_UNUSED && unit->channels[channel].access != DOS_ACCESS_DIRECT &&
            unit->channels[channel].file_type != DISKIMAGE_FTYPE_REL) {
            free_channel(unit, channel);
        }
    }
}

// Reset this unit's DOS resources and expose its power-on status.
// Mounted media survives. This is not a full hardware drive reset.
void dos_reset(dos_unit_t* const unit, const dos_model_t model) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/master
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/master
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/equate
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/equate
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/dskint
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/begin
    //
    // ROM 4040 dskint:INTTAB/SETERR and DOS_8250 begin:INTTAB initialize LINTAB,
    // BUF0/BUF1, LINUSE, BUFUSE, and command/error channel readiness. Ordinary
    // indices 0..5 and twelve data buffers are available, with indices 6 and 7
    // reserved for command and error channels.

    // Clearing the C state makes every ordinary allocation, cache residency,
    // cursor, and pending DOS work inactive. Zero-based structs replace the ROM's
    // sentinel values and resource bit-table initialization.
    memset(unit, 0, sizeof(*unit));

    // The ROM startup error is 73. Publish its model-specific version record.
    dos_status(unit, model, DOS_STATUS_POWER_ON, 0, 0);

    // Media bindings are outside unit and survive. RAM/ROM diagnostics,
    // peripheral initialization, head bumps, and full drive reset are not done.
}

// Select input semantics or apply OPEN/CLOSE without owning bus addressing.
void dos_input_address(dos_unit_t* const unit, dos_media_bank_t* const media, const dos_model_t model,
                       const uint8_t command, const bool listening) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/ieee
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/ieee
    //
    // DCDE retains ORGSA, masks SA, and invokes CLOSE for the close extension.
    // LISTEN accepts OPEN names even without an ordinary writable channel.
    // Primary roles and the required pause/GET fence stay in ieee_drive.c.
    dos_input_t* const input = &unit->input;
    input->secondary = command;
    input->collecting = false;
    input->complete = false;
    if (IEEE_CMD_CLASS(command) == IEEE_CMD_CLOSE_BASE) {
        vet(listening, "native OPEN/CLOSE requires a routed listener");
        if (IEEE_CMD_IS_OPEN(command)) {
            // A new OPEN replaces the collection record, not its DOS channel.
            // Resource allocation remains deferred until EOI and dispatch.
            input->collecting = true;
            input->length = 0;
        } else {
            input->length = 0;
            dos_close(unit, media, model, IEEE_CMD_CHANNEL(command));
        }
    } else {
        vet(IEEE_CMD_CLASS(command) == IEEE_CMD_SECONDARY_BASE, "invalid native secondary command");
        // Only listening on SA 15 starts command collection. Ordinary data
        // writes use dos_put rather than this collector. TALK only records SA.
        if (listening && IEEE_CMD_CHANNEL(command) == IEEE_COMMAND_CHANNEL) {
            input->collecting = true;
            input->length = 0;
        }
    }
}

// Collect routed OPEN/command bytes without executing on the EOI byte.
void dos_input_put(dos_unit_t* const unit, const uint8_t byte, const bool eoi) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tst2
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tst2
    //
    // PUT/L42 stores command/OPEN bytes until the receive pointer limit, then
    // L50 still tests EOI and L45 marks CMDWAT. The approved 4040 revision-2
    // overlay and DOS 2.7 allow 58 bytes plus one retained overflow byte.
    dos_input_t* const input = &unit->input;
    if (!input->collecting) {
        return;
    }
    if (input->length < sizeof(input->bytes)) {
        input->bytes[input->length++] = byte;
    }
    // EOI records readiness even after saturation. Execution waits for the
    // transport's ordered boundary rather than running inside byte reception.
    if (eoi) {
        input->complete = true;
    }
}

// Report a complete receive record without changing its execution state.
bool dos_input_ready(const dos_unit_t* const unit) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tst2
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tst2
    //
    // Expose CMDWAT-like readiness, not the receive buffer or its cursor.
    return unit->input.complete;
}

// Execute a completed OPEN or command request and retire its receive record.
void dos_input_dispatch(dos_unit_t* const unit, dos_media_bank_t* const media, const unsigned int index) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tst2
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tst2
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/open
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/open
    //
    // PUT defers EOI-completed input through CMDWAT, and OPEN interprets the
    // collected name. The facade has synchronized GETs and retired affected
    // FIFO copies before permitting this operation to replace their sources.
    dos_input_t* const input = &unit->input;
    if (!dos_input_ready(unit)) {
        return;
    }
    vet(!dos_work_pending(unit), "native dispatch requires its preceding job to complete");
    bool clear = true;
    if (IEEE_CMD_IS_OPEN(input->secondary) && IEEE_CMD_CHANNEL(input->secondary) != IEEE_COMMAND_CHANNEL) {
        dos_open(unit, media, index, IEEE_CMD_CHANNEL(input->secondary), input->bytes, input->length);
    } else if (input->length != 0) {
        clear = command_start(unit, media, index);
    }
    // U0 returns without CLRCB. Preserve that bounded stale-selector behavior,
    // while ordinary completions/errors clear the 58-byte CLRCB command storage.
    if (clear) {
        memset(input->bytes, 0, DOS_COMMAND_LIMIT);
    }
    input->complete = false;
    input->collecting = false;
    input->length = 0;
}

// Recognize an owned NRBUF continuation, not a clean positioning cursor.
static bool rel_nrbuf_pending(const dos_channel_t* const channel) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/rel1
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/rel1
    //
    // No direct ROM entry: recognize cooperative NRBUF work after a consumed
    // GET or NXTREC. Its tags preserve which native continuation must resume.
    return channel->rel.record.result == DOS_REL_RECORD_PENDING &&
           channel->rel.record.phase >= DOS_REL_RECORD_DIRTY_GET &&
           channel->rel.record.phase <= DOS_REL_RECORD_RESUME_NEXT;
}

// Identify a positioning owner independently of clean-reader or writer mode.
static bool rel_position_pending(const dos_channel_t* const channel) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/record
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/record
    //
    // No direct ROM entry: identify retained RECORD/SSPOS/POSBUF phases
    // without treating the channel's read/write access tag as job ownership.
    return channel->rel.record.result == DOS_REL_RECORD_PENDING &&
           channel->rel.record.phase >= DOS_REL_RECORD_POSITION_INDEX &&
           channel->rel.record.phase <= DOS_REL_RECORD_POSITION_READY;
}

// Recognize CLSREL ownership independently of a record's read/write result.
static bool rel_close_pending(const dos_channel_t* const channel) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/close
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/close
    //
    // No direct ROM entry: CLSREL's blocking operations become retained
    // close phases, including an additional host flush before release.
    return channel->closing >= DOS_CLOSE_REL_SCRUB && channel->closing <= DOS_CLOSE_REL_FLUSH;
}

// Retire a clean ADDR1 status-52 preflight rejection before subsequent RECORD/CLOSE/OPEN.
static void clear_rel_preflight(dos_channel_t* const channel) {
    // Capacity rejection in DOS_GROW_REL_START allocates no blocks and mutates
    // no pages, so later positioning, CLOSE, or re-OPEN may resume the ready cursor.
    if (channel->failed && channel->closing == DOS_GROW_REL_START &&
        channel->rel.record.lookup.media_result == DOS_MEDIA_OK) {
        channel->failed = false;
        channel->closing = DOS_CLOSE_DATA;
        channel->rel.input_phase = DOS_REL_INPUT_IDLE;
        channel->rel.record.result = DOS_REL_RECORD_READY;
    }
}

// Creation owns its allocations even when a failed job is not runnable.
static bool rel_create_pending(const dos_channel_t* const channel) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/opchnl
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/opchnl
    //
    // No direct ROM entry: OPNWCH/OW20/OW21 creation owns its pages and
    // allocations across yields and host failures, even when not runnable.
    return channel->rel.record.phase >= DOS_REL_RECORD_CREATE_SIDE &&
           channel->rel.record.phase <= DOS_REL_RECORD_CREATE_READY;
}

// ADDREL owns the cursor through SSEND, NEWSS and final repositioning.
static bool rel_growth_pending(const dos_channel_t* const channel) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/addrel
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/addrel
    //
    // No direct ROM entry: ADDREL's SSEND-through-POSITN lifetime is encoded
    // in the channel's tagged continuation, not a second unit command job.
    return channel->closing >= DOS_GROW_REL_END && channel->closing <= DOS_GROW_REL_POSITION;
}

// Do not let another API discard a retained native metadata mutation.
static bool rel_owned_job_pending(const dos_channel_t* const channel) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/close
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/close
    //
    // No direct ROM entry: combine retained creation, ADDREL and CLSREL
    // ownership so another host API cannot abandon a partially applied job.
    return rel_close_pending(channel) || rel_create_pending(channel) || rel_growth_pending(channel);
}

// Failed owners retain their job but require an explicit retry, never polling.
static bool rel_write_pending(const dos_channel_t* const channel) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/rel2
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/rel2
    //
    // No direct ROM entry: query runnable CLREC/WRTREL/NRBUF continuations.
    // Failed host jobs keep ownership but require explicit retry, not polling.
    return channel->allocated && channel->file_type == DISKIMAGE_FTYPE_REL && channel->access == DOS_ACCESS_MODIFY &&
           !channel->failed &&
           ((channel->rel_write & (DOS_REL_WRITE_PADDING | DOS_REL_WRITE_READBACK | DOS_REL_WRITE_EOI)) ||
            channel->rel.record.result == DOS_REL_RECORD_NEEDS_WRITEBACK || rel_nrbuf_pending(channel));
}

// Report runnable unit commands or channel-owned REL work to the facade.
// Failed channels retain their state but do not request automatic retries.
bool dos_work_pending(const dos_unit_t* const unit) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/open
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/open
    //
    // Keep job representation out of the transport scheduler.
    // This scheduler query has no independent ROM entry.
    if (unit->open.pending || unit->initialize.pending || unit->directory_work.phase != DOS_DIRECTORY_WORK_IDLE ||
        unit->command != DOS_COMMAND_IDLE) {
        return true;
    }
    for (unsigned int index = 0; index < DOS_FILE_CHANNEL_COUNT; ++index) {
        const dos_channel_t* const channel = &unit->channels[index];
        if (channel->allocated && channel->file_type == DISKIMAGE_FTYPE_REL && !channel->failed &&
            ((channel->rel.record.result == DOS_REL_RECORD_PENDING && !(channel->rel_write & DOS_REL_WRITE_FINISHED)) ||
             rel_write_pending(channel) || rel_position_pending(channel) || rel_owned_job_pending(channel) ||
             channel->rel.input_phase != DOS_REL_INPUT_IDLE)) {
            return true;
        }
    }
    return false;
}

// Resolve an already-decoded ordinary secondary address to a logical index.
// Return DOS_UNUSED if it is not open. dos_output_stage handles status routing.
uint8_t dos_find_channel(const dos_unit_t* const unit, const uint8_t secondary) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tst2
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tst2
    //
    // ROM tst2:FNDRCH indexes LINTAB by SA, rejects an unavailable read channel,
    // and extracts LINDX. Scan the six allocated C records for the saved SA
    // instead. Unlike FNDRCH, this does not mask raw command bytes or remap
    // command SA 15 to the error channel. dos_output_stage does that decoding.
    for (uint8_t channel = 0; channel < DOS_FILE_CHANNEL_COUNT; ++channel) {
        if (unit->channels[channel].allocated && unit->channels[channel].secondary == secondary) {
            return channel;
        }
    }

    // Represent the ROM's unavailable-channel result with an explicit sentinel.
    return DOS_UNUSED;
}

// Release one allocated channel and all its owned data/side buffers.
// The caller must supply an allocated channel with valid buffer indices.
static void free_channel(dos_unit_t* const unit, const uint8_t channel) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tst3
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tst3
    //
    // ROM tst3:FRECHN invalidates LINTAB, RELBUF returns BUF0/BUF1 (and SS for
    // REL files) through FREBUF, and RELINX frees LINDX.
    dos_channel_t* const state = &unit->channels[channel];
    vet(channel < DOS_CHANNEL_COUNT && state->allocated, "free_channel requires an allocated channel");

    if (unit->directory_work.phase != DOS_DIRECTORY_WORK_IDLE && unit->directory_work.channel == channel) {
        unit->directory_work = (dos_directory_work_t){0};
    }

    // Return all owned buffers to the C pool and invalidate cached contents,
    // corresponding to RELBUF/FREBUF without the ROM's rotating bitmap.
    for (unsigned int index = 0; index < count_of(state->buffers); ++index) {
        if (state->buffers[index] == DOS_UNUSED) {
            continue;
        }
        unit->buffer_use &= (uint16_t)~(1u << state->buffers[index]);
        unit->buffers[state->buffers[index]].resident = false;
    }

    // Clearing allocated replaces LINTAB invalidation and LINUSE release.
    if (state->file_type != DISKIMAGE_FTYPE_REL && state->directory != DOS_DIRECTORY_NONE) {
        unit->directory_internal = 0;
    }
    if (unit->open.rel_phase != 0 && unit->open.append_channel == channel + 1u) {
        unit->open.pending = false;
        unit->open.rel_phase = 0;
        unit->open.append_channel = 0;
    }
    *state = (dos_channel_t){0};
}

/**
 * Release open data channels whose active buffer page last ran a job on drive.
 *
 * Models INITDR's CLDCHN sweep across secondary addresses below the command channel.
 */
static void free_drive_channels(dos_unit_t* const unit, const uint8_t drive) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tst2
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tst2
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tst3
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tst3
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/getact
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/getact
    //
    // INITDR begins with CLDCHN, which checks GETACT's active-page LSTJOB
    // drive bit for channels below the command channel and calls FRECHN.
    // Sweep secondary addresses 14 down to 0 and free channels bound to the initialized drive.
    for (uint8_t candidate = IEEE_COMMAND_CHANNEL; candidate-- > IEEE_LOAD_CHANNEL;) {
        const uint8_t owner = dos_find_channel(unit, candidate);
        if (owner != DOS_UNUSED) {
            const dos_channel_t* const state = &unit->channels[owner];
            const uint8_t active = state->file_type == DISKIMAGE_FTYPE_REL ? state->rel.record.active : state->active;
            if (active < DOS_CHANNEL_BUFFER_COUNT && state->buffers[active] < DOS_BUFFER_COUNT) {
                const uint16_t page = (uint16_t)(1u << state->buffers[active]);
                if (((unit->buffer_drives & page) != 0) == (drive != 0)) {
                    free_channel(unit, owner);
                }
            }
        }
    }
}

// Select CLSALL's highest remaining data secondary, or one explicit owner.
static uint8_t close_channel(const dos_unit_t* const unit, const uint8_t secondary) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/close
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/close
    //
    // CLSALL/CLS20 visits SA 14 down to zero. This host selector skips absent
    // owners so cooperative CLOSE resumes at the highest remaining secondary.
    if (secondary != IEEE_COMMAND_CHANNEL) {
        return dos_find_channel(unit, secondary);
    }
    for (uint8_t candidate = IEEE_COMMAND_CHANNEL; candidate-- > IEEE_LOAD_CHANNEL;) {
        const uint8_t index = dos_find_channel(unit, candidate);
        if (index != DOS_UNUSED) {
            return index;
        }
    }
    return DOS_UNUSED;
}

// Advance ordered CLOSE/CLSALL across remaining channels until completion, yield, or failure.
static bool close_step(dos_unit_t* const unit, dos_media_bank_t* const media, const dos_model_t model,
                       const uint8_t secondary) {
    uint8_t channel;
    while ((channel = close_channel(unit, secondary)) != DOS_UNUSED) {
        dos_channel_t* const state = &unit->channels[channel];
        if (state->file_type == DISKIMAGE_FTYPE_REL) {
            if (unit->command == DOS_COMMAND_CLOSE && unit->close.channel == channel) {
                if (state->failed) {
                    unit->command = DOS_COMMAND_IDLE;
                    return false;
                }
                rel_close_work(unit, media, channel);
                return false;
            }
            if (!finish_public_rel_open(unit, media, channel)) {
                unit->command = DOS_COMMAND_IDLE;
                return false;
            }
            clear_rel_preflight(state);
            if (state->rel.input_phase != DOS_REL_INPUT_IDLE ||
                (rel_owned_job_pending(state) && !(rel_close_pending(state) && state->failed))) {
                unit->command = DOS_COMMAND_IDLE;
                return false;
            }
            // Explicit CLOSE 0 is FRECHN, not CLSCHN. CLSALL still uses
            // CLSCHN for its final secondary zero.
            if (secondary != IEEE_LOAD_CHANNEL && state->rel.record.result != DOS_REL_RECORD_IDLE) {
                if (!(state->failed ? dos_rel_channel_retry_close(unit, channel)
                                    : dos_rel_channel_close(unit, channel))) {
                    unit->command = DOS_COMMAND_IDLE;
                    return false;
                }
                const bool continuing = unit->command == DOS_COMMAND_CLOSE;
                unit->close.secondary = secondary;
                unit->close.model = model;
                unit->close.channel = channel;
                unit->command = DOS_COMMAND_CLOSE;
                if (continuing) {
                    rel_close_work(unit, media, channel);
                }
                return false;
            }
        } else {
            // Explicit CLOSE 0 enters FRECHN directly, unlike a CLSALL visit.
            if (secondary != IEEE_LOAD_CHANNEL && state->access == DOS_ACCESS_DIRECT && model == DOS_MODEL_4040 &&
                state->closing == DOS_CLOSE_DATA && !prepare_mapout_4040(unit, media, state)) {
                unit->command = DOS_COMMAND_IDLE;
                return false;
            }
            if (secondary != IEEE_LOAD_CHANNEL && state->access != DOS_ACCESS_READ &&
                !finish_channel(unit, media, state)) {
                unit->command = DOS_COMMAND_IDLE;
                return false;
            }
        }
        free_channel(unit, channel);
    }

    // CLOSE 0/1 bypass ENDCMD, so a SAVE warning survives its CLOSE.
    if (secondary > IEEE_SAVE_CHANNEL) {
        command_end(unit, model);
        memset(unit->input.bytes, 0, DOS_COMMAND_LIMIT);
    }
    unit->command = DOS_COMMAND_IDLE;
    return true;
}

// Close one secondary or continue CLSALL in native descending-SA order.
bool dos_close(dos_unit_t* const unit, dos_media_bank_t* const media, const dos_model_t model,
               const uint8_t secondary) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/close
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/close
    //
    // ROM close:CLS10/CLSCHN close one ordinary channel. CLSALL iterates the
    // data secondaries for SA 15. Select the matching allocated C record or
    // all data records, then release their resources through free_channel.
    // Missing records need no release. Command/error storage is not released.
    // Ordinary writers persist synchronously. CLSREL retains a cooperative
    // command owner until native jobs and host durability have completed.
    if (unit->command != DOS_COMMAND_IDLE) {
        return false;
    }
    return close_step(unit, media, model, secondary);
}

// Claim the highest-numbered free data buffer from the shared unit pool.
// Return DOS_UNUSED when the pool is exhausted.
static uint8_t get_buffer(dos_unit_t* const unit) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tst3
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tst3
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/dskint
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/begin
    //
    // ROM tst3:GETBUF (DOS 2.7 JGETBF) rotates BUFUSE from index 15 down and
    // claims the first free entry. Startup reserves 12..15, leaving 11..0.
    // Scan only those twelve C data entries and set the chosen ownership bit.
    for (unsigned int index = DOS_BUFFER_COUNT; index-- > 0;) {
        if (!(unit->buffer_use & (1u << index))) {
            unit->buffer_use |= (uint16_t)(1u << index);

            // ROM GETBU4 clears the job and saves DRVNUM. The approved 4040
            // overlay and DOS 2.7 first wait for its old job to finish.
            // C reads are synchronous, so no job remains. Invalidate residency
            // so the previous owner's bytes cannot satisfy the next request.
            unit->buffers[index].resident = false;
            unit->buffers[index].failed = false;
            unit->buffer_writes &= (uint16_t)~(1u << index);
            if (unit->selected_drive != 0) {
                unit->buffer_drives |= (uint16_t)(1u << index);
            } else {
                unit->buffer_drives &= (uint16_t)~(1u << index);
            }
            return (uint8_t)index;
        }
    }

    // Replace the ROM's negative no-buffer result with an explicit sentinel.
    return DOS_UNUSED;
}

// Record a native data page's last job drive, independent of its allocation drive.
// Return its pool bit, or zero for storage outside the unit's data-page pool.
static uint16_t remember_buffer_drive(dos_unit_t* const unit, const dos_media_ref_t reference,
                                      const uint8_t* const bytes) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tsutil
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tsutil
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/jobs
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/jobs
    //
    // RDAB/WRTAB enter SJ10, which stores DRVNUM in the active page's LSTJOB.
    // SETLJB uses LSTJOB bit 0 to select the job's drive. The job wrappers
    // separately retain the READ/WRITE distinction needed by TSTWRT.
    // This pointer-to-page lookup is a host adaptation with no direct ROM entry.

    // Match the page's base address exactly. Temporary sector arrays and BAM
    // storage have no entry in this pool and require no data-page bookkeeping.
    for (unsigned int buffer = 0; buffer < DOS_BUFFER_COUNT; ++buffer) {
        if (bytes == unit->buffers[buffer].bytes) {
            // Replace only this page's drive bit, preserving all other pages.
            const uint16_t bit = 1u << buffer;
            unit->buffer_drives = (unit->buffer_drives & (uint16_t)~bit) | (reference.slot != 0 ? bit : 0);
            return bit;
        }
    }
    return 0;
}

// Record the target drive for a pooled data page, then attempt one sector read.
// Return the media result unchanged, leaving status reporting to the caller.
static dos_media_result_t read_sector(dos_unit_t* const unit, dos_media_bank_t* const media,
                                      const dos_media_ref_t reference, const uint8_t track, const uint8_t sector,
                                      uint8_t* const bytes) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tsutil
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tsutil
    //
    // RDAB sets READ and enters SJ10 to save DRVNUM before submitting the
    // controller job. This synchronous host wrapper has no direct ROM entry
    // and does not reproduce controller scheduling or retry loops.

    // Record the attempted drive before I/O, even if media validation or the
    // read fails. Buffers outside the data-page pool leave the bitset unchanged.
    unit->buffer_writes &= (uint16_t)~remember_buffer_drive(unit, reference, bytes);

    // Delegate identity/geometry checks and the backing-store callback without
    // publishing cache residency, advancing a channel, or translating errors.
    return dos_media_read(media, reference, track, sector, bytes);
}

// Make the requested sector resident in the channel's active data buffer.
// Reset its payload cursor. Return false on failure for the caller to report.
static bool load_buffer(dos_unit_t* const unit, dos_media_bank_t* const media, dos_channel_t* const channel,
                        const uint8_t track, const uint8_t sector) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tst2
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tst2
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/opchnl
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/opchnl
    //
    // ROM tst2:STRDBL/RDBUF/SETHDR attach track, sector, and drive identity to
    // an active buffer job and wait before using its bytes. Select the active
    // C buffer and reuse it only when resident at the requested coordinates.
    dos_buffer_t* const buffer = &unit->buffers[channel->buffers[channel->active]];
    if (!buffer->resident || buffer->track != track || buffer->sector != sector) {
        // Read through the saved media reference, which rejects remounted
        // images before I/O (a host lifetime rule, not a ROM field). This
        // callback does not reproduce controller retries, prefetch timing,
        // disk-ID checks, or exact controller-error translation.
        if (read_sector(unit, media, channel->media, track, sector, buffer->bytes) != DOS_MEDIA_OK) {
            return false;
        }

        // Publish cache coordinates only after the sector read succeeds.
        buffer->track = track;
        buffer->sector = sector;
        buffer->resident = true;
        buffer->failed = false;
    } else if (buffer->failed) {
        return false;
    }

    // ROM opchnl:INTPNT sets data pointers to 2, past the sector link.
    // Reset the C payload position on both cache hits and misses.
    channel->position = DISKIMAGE_SECTOR_LINK_SIZE;
    return true;
}

// Select the native directory/header track for the mounted drive model.
static uint8_t directory_track(const dos_model_t model) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/lookup
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/begin
    //
    // 4040 SRCHST uses track 18. DOS 2.7 CONFIG sets DIRTRK to 39 for
    // both hardware modes, so the 8250 shares the 8050 directory location.
    return model == DOS_MODEL_4040 ? DOS_DIRECTORY_TRACK_4040 : DOS_DIRECTORY_TRACK_8050;
}

// Translate a backing-store failure without releasing the failed operation.
static bool storage_error(dos_unit_t* const unit, dos_media_bank_t* const media, const dos_media_ref_t reference,
                          const dos_media_result_t result, const bool writing, const uint8_t track,
                          const uint8_t sector) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/erproc
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/erproc
    //
    // Success must not overwrite retained status. Host failures use a bounded
    // write-protect/read/write mapping, not the ROM's controller error decoding.
    if (result == DOS_MEDIA_OK) {
        return true;
    }
    // Retain the failed drive and coordinates without releasing buffers or
    // advancing the caller's persistence phase, allowing an in-place retry.
    unit->selected_drive = reference.slot;
    dos_status(unit, media->units[reference.unit].model,
               result == DOS_MEDIA_READ_ONLY ? DOS_STATUS_WRITE_PROTECT
               : writing                     ? DOS_STATUS_WRITE_ERROR
                                             : DOS_STATUS_READ_ERROR,
               track, sector);
    return false;
}

// Check the cached BAM's DOS version before allowing a sector write.
// Return false with retained status for stale media, BAM failure, or a foreign version.
static bool write_version(dos_unit_t* const unit, dos_media_bank_t* const media, const dos_media_ref_t reference,
                          const uint8_t track, const uint8_t sector) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/jobs
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/jobs
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tst2
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tst2
    //
    // SETJOB/SJB2/SJB3 read the selected drive's BAM0/1+2 for WRITE jobs.
    // Zero bypasses the version comparison, otherwise VERNUM must match.
    // This helper extracts that gate, not SETJOB's geometry checks or job setup.
    const dos_model_t model = media->units[reference.unit].model;
    dos_bam_t* const bam = &unit->bam[reference.slot];
    dos_media_ref_t current = {0};

    // Media generations are a host lifetime guard. Reject a stale reference
    // before consulting cached bytes from a removed or replacement image.
    if (dos_media_reference(media, reference.unit, reference.slot, &current) != DOS_MEDIA_OK ||
        current.identity != reference.identity) {
        return storage_error(unit, media, reference, DOS_MEDIA_STALE, true, track, sector);
    }
    if (bam->media.identity != reference.identity || !bam->buffer.resident) {
        // Lazy loading is a host adaptation. 4040 INITDR leaves its single
        // BAM resident. DOS 2.7 INITDR first reads the directory header, then
        // NF05/NF10 use SETMAP through the final track, leaving the last BAM
        // part cached. Select that part only when this image has no valid cache.
        const uint8_t last_track = model == DOS_MODEL_4040   ? DISKIMAGE_D64_TRACK_COUNT
                                   : model == DOS_MODEL_8050 ? DISKIMAGE_D80_TRACK_COUNT
                                                             : DISKIMAGE_D82_TRACK_COUNT;
        if (bam_entry(unit, media, reference, last_track) == NULL) {
            return false;
        }
    }

    // Test the currently resident page, not a freshly read disk header.
    // SJB3/SJB4 accept an unspecified zero version as well as the model's own.
    const uint8_t version = bam->buffer.bytes[DOS_BAM_VERSION_OFFSET];
    if (version != 0 && version != (model == DOS_MODEL_4040 ? DOS_VERSION_4040 : DOS_VERSION_8050)) {
        // VNERR calls HED2TS before reporting 73, preserving the rejected
        // job's coordinates. The text matches startup, but not its 00,00 fields.
        dos_status(unit, model, DOS_STATUS_POWER_ON, track, sector);
        return false;
    }
    return true;
}

// Write a native sector, retaining its caller-owned bytes after any failure.
static bool write_sector(dos_unit_t* const unit, dos_media_bank_t* const media, const dos_media_ref_t reference,
                         const uint8_t track, const uint8_t sector, const uint8_t* const bytes) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tsutil
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tsutil
    //
    // WRTOUT/WRTAB submit controller writes. The C media callback completes
    // synchronously and storage_error publishes a host-policy failure.
    // This wrapper neither owns the source buffer nor releases it on failure.
    const uint16_t bit = remember_buffer_drive(unit, reference, bytes);
    if (!write_version(unit, media, reference, track, sector)) {
        return false;
    }
    unit->buffer_writes |= bit;
    return storage_error(unit, media, reference, dos_media_write(media, reference, track, sector, bytes), true, track,
                         sector);
}

// SCRBAM/MAPOUT write a dirty BAM before replacing its sole per-drive cache.
static bool flush_bam(dos_unit_t* const unit, dos_media_bank_t* const media, dos_bam_t* const bam) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/close
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/map
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/frets
    //
    // 4040 MAPOUT checks every track. DOS 2.7 SETMAP scrubs a dirty BAM
    // before loading another part, and MAPOUT validates its recorded range.
    if (bam->dirty) {
        const dos_model_t model = media->units[bam->media.unit].model;
        const unsigned int low = model == DOS_MODEL_4040 ? 1u : bam->buffer.bytes[4];
        const unsigned int high = model == DOS_MODEL_4040 ? DISKIMAGE_D64_TRACK_COUNT + 1u : bam->buffer.bytes[5];
        if (low == 0 || high <= low || high - low > DOS_BAM_TRACKS_PER_PART) {
            dos_status(unit, model, DOS_STATUS_DIRECTORY_ERROR, bam->buffer.track, bam->buffer.sector);
            return false;
        }
        // Validate each count/bitmap pair before publishing allocation changes.
        for (unsigned int track = low; track < high; ++track) {
            const uint8_t* const entry =
                bam->buffer.bytes + (model == DOS_MODEL_4040 ? track * 4u : 6u + (track - low) * 5u);
            if (!valid_bitmap(unit, media, bam->media, (uint8_t)track, entry)) {
                return false;
            }
        }
        if (!write_sector(unit, media, bam->media, bam->buffer.track, bam->buffer.sector, bam->buffer.bytes)) {
            return false;
        }
    }
    // Retaining dirty until a successful write is a host retry policy.
    bam->dirty = false;
    return true;
}

// SETMAP/MBAM follow the DOS 2.7 BAM links and select a track's count/bitmap.
static uint8_t* bam_entry(dos_unit_t* const unit, dos_media_bank_t* const media, const dos_media_ref_t reference,
                          const uint8_t track) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tstfnd
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/frets
    //
    // SETBMP/AVAIL address the fixed 4040 BAM. SETMAP/MBAM select a DOS 2.7
    // part by its low/high track bounds and multiply by its five-byte stride.
    const dos_model_t model = media->units[reference.unit].model;
    dos_media_ref_t current;
    // Media identities are a host lifetime guard, not an on-disk ROM field.
    if (dos_media_reference(media, reference.unit, reference.slot, &current) != DOS_MEDIA_OK ||
        current.identity != reference.identity) {
        storage_error(unit, media, reference, DOS_MEDIA_STALE, false, track, 0);
        return NULL;
    }
    dos_bam_t* const bam = &unit->bam[reference.slot];
    if (model != DOS_MODEL_4040 && bam->buffer.resident && bam->media.identity == reference.identity) {
        const unsigned int low = bam->buffer.bytes[4], high = bam->buffer.bytes[5];
        if (low != 0 && low < high && high - low <= DOS_BAM_TRACKS_PER_PART && track >= low && track < high) {
            return bam->buffer.bytes + 6u + (track - low) * 5u;
        }
    }
    // Start at the first BAM and follow links only when the cached part
    // cannot serve this track. Bound traversal as a corrupt-image safeguard.
    uint8_t bam_track = model == DOS_MODEL_4040 ? DOS_DIRECTORY_TRACK_4040 : DOS_BAM_TRACK_8050;
    uint8_t bam_sector = 0;
    for (unsigned int part = 0; part < 4; ++part) {
        if (!bam->buffer.resident || bam->media.identity != reference.identity || bam->buffer.track != bam_track ||
            bam->buffer.sector != bam_sector) {
            if (!flush_bam(unit, media, bam)) {
                return NULL;
            }
            uint8_t bytes[DISKIMAGE_SECTOR_SIZE];
            if (!storage_error(unit, media, reference,
                               read_sector(unit, media, reference, bam_track, bam_sector, bytes), false, bam_track,
                               bam_sector)) {
                return NULL;
            }
            // Preserve the old cache on failed reads, publishing only a full
            // successful replacement after its dirty predecessor was flushed.
            memcpy(bam->buffer.bytes, bytes, sizeof(bytes));
            bam->buffer.track = bam_track;
            bam->buffer.sector = bam_sector;
            bam->buffer.resident = true;
            bam->media = reference;
        }
        if (model == DOS_MODEL_4040) {
            if (track != 0 && track <= DISKIMAGE_D64_TRACK_COUNT) {
                return bam->buffer.bytes + track * 4u;
            }
            break;
        }
        const unsigned int low = bam->buffer.bytes[4], high = bam->buffer.bytes[5];
        if (low != 0 && low < high && high - low <= DOS_BAM_TRACKS_PER_PART && track >= low && track < high) {
            return bam->buffer.bytes + 6u + (track - low) * 5u;
        }
        // RDBAM/RDNBAM use the part's link. A directory link is not a BAM.
        bam_track = bam->buffer.bytes[0];
        bam_sector = bam->buffer.bytes[1];
        if (bam_track == 0 || (bam_track == directory_track(model) && bam_sector == DOS_DIRECTORY_FIRST_SECTOR)) {
            break;
        }
    }
    dos_status(unit, model, DOS_STATUS_DIRECTORY_ERROR, track, 0);
    return NULL;
}

// AVCK compares the recorded count with all bits, including padding bits.
static bool valid_bitmap(dos_unit_t* const unit, dos_media_bank_t* const media, const dos_media_ref_t reference,
                         const uint8_t track, const uint8_t* const entry) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tstfnd
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tstfnd
    //
    // AVCK counts every bit in the model's three or four bitmap bytes,
    // rather than restricting the count to geometrically valid sectors.
    const dos_model_t model = media->units[reference.unit].model;
    const unsigned int width = model == DOS_MODEL_4040 ? 3u : 4u;
    unsigned int count = 0;
    for (unsigned int index = 1; index <= width; ++index) {
        for (uint8_t bits = entry[index]; bits != 0; bits &= (uint8_t)(bits - 1u)) {
            ++count;
        }
    }
    // A mismatched recorded count is DIR ERROR, not an allocation hint.
    if (count == entry[0]) {
        return true;
    }
    dos_status(unit, model, DOS_STATUS_DIRECTORY_ERROR, track, 0);
    return false;
}

// FRETS/USEDTS update one native BAM bit and its free count together.
static bool mark_sector(dos_unit_t* const unit, dos_media_bank_t* const media, const dos_media_ref_t reference,
                        const uint8_t track, const uint8_t sector, const bool available) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/frets
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tst2
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/frets
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tst2
    //
    // FRETS sets a free bit and USEDTS clears it. Their count changes occur
    // only on an actual transition, making repeated release/claim idempotent.
    uint8_t* const entry = bam_entry(unit, media, reference, track);
    unsigned int sectors;
    const diskimage_type_t type = media->units[reference.unit].slots[reference.slot].io.image.type;
    if (entry == NULL || !diskimage_track_sectors(type, track, &sectors) || sector >= sectors) {
        return false;
    }
    const uint8_t mask = (uint8_t)(1u << (sector & 7u));
    uint8_t* const byte = entry + 1u + sector / 8u;
    if (((*byte & mask) != 0) != available) {
        *byte ^= mask;
        entry[0] = (uint8_t)(available ? entry[0] + 1u : entry[0] - 1u);
        unit->bam[reference.slot].dirty = true;
        // Maintain the cached NUMFRE total only for data tracks. DOS 2.7
        // also reports its low-free-block warning during allocation.
        if (track != directory_track(media->units[reference.unit].model) && unit->free_blocks_valid[reference.slot]) {
            uint16_t* const count = &unit->free_blocks[reference.slot];
            *count = available ? *count + 1u : *count - 1u;
            if (!available && media->units[reference.unit].model != DOS_MODEL_4040 && *count < 3u) {
                dos_status(unit, media->units[reference.unit].model, DOS_STATUS_DISK_FULL, 0, 0);
            }
        }
    }
    return true;
}

// GETSEC/FNDNXT select a free sector from the requested rotational position.
static bool allocate_on_track(dos_unit_t* const unit, dos_media_bank_t* const media, const dos_media_ref_t reference,
                              const uint8_t track, const unsigned int start, uint8_t* const sector) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tstfnd
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tstfnd
    //
    // AVAIL/AVCK and GETSEC validate the bitmap before FNDNXT claims a bit.
    // Scan from the interleave-selected position, wrapping once at track end.
    uint8_t* const entry = bam_entry(unit, media, reference, track);
    if (entry == NULL || !valid_bitmap(unit, media, reference, track, entry)) {
        return false;
    }
    unsigned int sectors;
    if (!diskimage_track_sectors(media->units[reference.unit].slots[reference.slot].io.image.type, track, &sectors)) {
        return false;
    }
    for (unsigned int index = 0; index < sectors; ++index) {
        const unsigned int candidate = (start + index) % sectors;
        if (entry[1u + candidate / 8u] & (1u << (candidate & 7u))) {
            *sector = (uint8_t)candidate;
            return mark_sector(unit, media, reference, track, *sector, false);
        }
    }
    // Distinguish a full track from a count claiming nonexistent free bits.
    dos_status(unit, media->units[reference.unit].model,
               entry[0] == 0 ? DOS_STATUS_DISK_FULL : DOS_STATUS_DIRECTORY_ERROR, 0, 0);
    return false;
}

// INTTS alternates outwards for a new file, NXTTS fills tracks away from DIRTRK.
static bool allocate_sector(dos_unit_t* const unit, dos_media_bank_t* const media, const dos_media_ref_t reference,
                            uint8_t* const track, uint8_t* const sector, const bool initial) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tstfnd
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tstfnd
    //
    // INTTS (JINTTS in DOS 2.7) searches below then above DIRTRK at each
    // distance. NXTTS/JNXTTS instead keep filling tracks away from DIRTRK.
    const dos_model_t model = media->units[reference.unit].model;
    const unsigned int tracks = model == DOS_MODEL_4040   ? DISKIMAGE_D64_TRACK_COUNT
                                : model == DOS_MODEL_8050 ? DISKIMAGE_D80_TRACK_COUNT
                                                          : DISKIMAGE_D82_TRACK_COUNT;
    const uint8_t directory = directory_track(model);
    uint16_t count;
    if (!free_blocks(unit, media, reference, &count)) {
        return false;
    }
    unsigned int candidate = *track;
    unsigned int previous_sector = *sector;
    for (unsigned int step = 0; step < tracks * 2u; ++step) {
        if (initial) {
            // Never allocate file data on the directory track itself.
            const unsigned int distance = step / 2u + 1u;
            if ((step & 1u) == 0) {
                if (distance >= directory) {
                    continue;
                }
                candidate = directory - distance;
            } else {
                candidate = directory + distance;
                if (candidate > tracks) {
                    if (model != DOS_MODEL_4040) {
                        // JINTTS/ITS2 reaches MAXTRK through CMDER2, retaining
                        // the lookup sector instead of CMDERR's zero fields.
                        dos_status(unit, model, DOS_STATUS_ILLEGAL_SYSTEM_TRACK_SECTOR, (uint8_t)candidate, *sector);
                        return false;
                    }
                    continue;
                }
            }
        }
        uint8_t* const entry = bam_entry(unit, media, reference, (uint8_t)candidate);
        if (entry == NULL) {
            return false;
        }
        if (entry[0] != 0) {
            unsigned int start = 0;
            if (!initial) {
                // FNDNXT adds SECINC and applies its subtract/decrement wrap
                // before searching for a free sector on this track.
                unsigned int sectors;
                if (!diskimage_track_sectors(media->units[reference.unit].slots[reference.slot].io.image.type,
                                             candidate, &sectors)) {
                    return false;
                }
                start =
                    previous_sector + (model == DOS_MODEL_4040 ? DOS_DATA_INTERLEAVE_4040 : DOS_DATA_INTERLEAVE_8050);
                if (start > sectors) {
                    start -= sectors;
                    if (start != 0) {
                        --start;
                    }
                }
            }
            *track = (uint8_t)candidate;
            return allocate_on_track(unit, media, reference, *track, start, sector);
        }
        if (!initial) {
            // Crossing a disk edge resumes on the other side of DIRTRK,
            // resetting the previous sector used to calculate interleave.
            if (candidate < directory) {
                candidate = candidate == 1 ? directory + 1u : candidate - 1u;
                if (candidate == directory + 1u) {
                    previous_sector = 0;
                }
            } else {
                ++candidate;
                if (candidate > tracks) {
                    candidate = directory - 1u;
                    previous_sector = 0;
                }
            }
        }
    }
    dos_status(unit, model, DOS_STATUS_DISK_FULL, 0, 0);
    return false;
}

// COMPAR treats '*' as an immediate suffix match and '?' as one filename byte.
static bool name_matches(const uint8_t* const pattern, const unsigned int pattern_length, const uint8_t* const name) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/lookup
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/lookup
    //
    // COMPAR/FNDLMT compare exact PETSCII bytes up to LIMIT (<= 16), then CP34
    // requires the next directory byte to be $A0 when LIMIT < 16.
    vet(pattern_length <= DISKIMAGE_FILENAME_SIZE, "invalid DOS pattern length");
    for (unsigned int index = 0; index < pattern_length; ++index) {
        if (pattern[index] == '*') {
            return true;
        }
        if (pattern[index] == name[index]) {
            continue;
        }
        if (pattern[index] == '?' && name[index] != DISKIMAGE_FILENAME_PADDING) {
            continue;
        }
        return false;
    }
    return pattern_length == DISKIMAGE_FILENAME_SIZE || name[pattern_length] == DISKIMAGE_FILENAME_PADDING;
}

// NUMFRE totals native data-track counts, excluding the directory track only.
static bool free_blocks(dos_unit_t* const unit, dos_media_bank_t* const media, const dos_media_ref_t reference,
                        uint16_t* const blocks) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/lstdir
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/map
    //
    // 4040 NUMFRE sums BAM counts except track 18. DOS 2.7 NUMFRE returns
    // maintained NDBL/NDBH totals. C lazily sums each model's data tracks,
    // then mark_sector maintains that total for subsequent calls.
    const dos_model_t model = media->units[reference.unit].model;
    const unsigned int tracks = model == DOS_MODEL_4040   ? DISKIMAGE_D64_TRACK_COUNT
                                : model == DOS_MODEL_8050 ? DISKIMAGE_D80_TRACK_COUNT
                                                          : DISKIMAGE_D82_TRACK_COUNT;
    if (unit->free_blocks_valid[reference.slot]) {
        *blocks = unit->free_blocks[reference.slot];
        return true;
    }
    *blocks = 0;
    for (unsigned int track = 1; track <= tracks; ++track) {
        if (track == directory_track(model)) {
            continue;
        }
        const uint8_t* const entry = bam_entry(unit, media, reference, (uint8_t)track);
        if (entry == NULL) {
            return false;
        }
        *blocks += entry[0];
    }
    // Publish the cache only after every required BAM part was readable.
    unit->free_blocks[reference.slot] = *blocks;
    unit->free_blocks_valid[reference.slot] = true;
    return true;
}

// Select the starting drive for INITIALIZE/VALIDATE and report an omitted selector.
// The caller supplies retained command storage with its command byte at offset 0.
static uint8_t initialize_drive(const uint8_t* const bytes, const unsigned int length, const uint8_t last_drive,
                                bool* const both) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/parsex
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/parsex
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/setdrv
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/setdrv
    //
    // SIMPRS uses PARSE to find ':' and backs its returned pointer up to the
    // preceding character. Without a colon, FILTBL stays at the command byte.
    // SETANY/TST0V1 try that character, then the final command character.

    // PARSE stops collecting separators at MXFILS-1, so a later colon must
    // not override the default starting position after the filename limit.
    unsigned int start = 0, commas = 0;
    for (unsigned int position = 0; position < length; ++position) {
        if (bytes[position] == ':') {
            start = position - 1u;
            break;
        }
        if (bytes[position] == ',' && ++commas == DOS_FILENAME_COUNT - 1u) {
            break;
        }
    }
    // Preserve the initial command-buffer read even for zero logical length.
    // Explicit '0'/'1' at the first candidate takes precedence over the suffix.
    const uint8_t first = bytes[start], last = length == 0 ? first : bytes[length - 1u];

    // SETANY sets IMAGE to $FF and uses LSTDRV when neither candidate is a
    // drive digit. C exposes that omission through both: INITIALIZE uses it
    // to visit both drives, while VALIDATE uses only the returned starting drive.
    *both = first != '0' && first != '1' && last != '0' && last != '1';
    return first == '0' || first == '1' ? first - '0' : last == '0' || last == '1' ? last - '0' : last_drive;
}

// Advance past SETDRV's '<x>:' (SD40) or ':' prefix, updating drive on '0:'/'1:'
// and returning true when an explicit colon prefix cleared default-drive bit 7.
static bool set_drive(const uint8_t* const bytes, const unsigned int length, unsigned int* const start,
                      uint8_t* const drive) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/setdrv
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/setdrv
    //
    // SETDRV tests CMDBUF+1,X (SD40) before CMDBUF,X, so '::FILE' consumes both
    // colons and retains the inherited drive without setting bit 7.
    if (*start + 1u < length && bytes[*start + 1u] == ':') {
        if (bytes[*start] == '0' || bytes[*start] == '1') {
            *drive = bytes[*start] - '0';
        }
        *start += 2u;
        return true;
    }
    if (*start < length && bytes[*start] == ':') {
        ++*start;
        return true;
    }
    return false;
}

// Copy a command name into a sixteen-byte, $A0-padded field and return its length.
// The caller must provide readable retained storage at start, even at logical EOF.
static unsigned int command_name(const uint8_t* const bytes, const unsigned int length, unsigned int start,
                                 uint8_t name[DISKIMAGE_FILENAME_SIZE]) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/trnsfr
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/trnsfr
    //
    // FNDLMT/FL05 scan until comma, equals, sixteen bytes, or CMDSIZ.
    // TRNAME/TRCMBF copy the bounded name and pad its remaining field with $A0.
    // C combines scanning/copying and initializes padding before the scan.
    vet(start < DOS_COMMAND_RECEIVE_CAPACITY, "command_name start exceeds retained command storage");
    memset(name, DISKIMAGE_FILENAME_PADDING, DISKIMAGE_FILENAME_SIZE);
    unsigned int used = 0;

    // FL05 reads before checking CMDSIZ. Keep the do/while ordering so a
    // starting byte at logical EOF is still inspected, not silently skipped.
    do {
        const uint8_t byte = bytes[start++];
        if (byte == ',' || byte == '=') {
            // Delimiters end the name without entering the padded field.
            break;
        }
        name[used++] = byte;
    } while (used < DISKIMAGE_FILENAME_SIZE && start < length);
    return used;
}

// Validate RENAME's two unpatterned names and reserve its cooperative scan pages.
// Queue directory work only after parsing, media binding, and resource checks.
static void rename_start(dos_unit_t* const unit, dos_media_bank_t* const media, const unsigned int index,
                         const unsigned int length) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/rename
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/rename
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/parsex
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/parsex
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/setdrv
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/setdrv
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/romtbl
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/romtbl
    //
    // TAGCMD checks STRUCT before RENAME calls ALLDRS/LOOKUP/CHKIO.
    // C extracts that parsing and drive setup here, deferring lookup and
    // in-place directory publication to rename_work without sector I/O now.
    const dos_model_t model = media->units[index].model;
    const uint8_t* const bytes = unit->input.bytes;

    // TAGCMD requires a colon before any comma (NOFILE/34). Once that
    // structure exists, a missing equals is a distinct BADSYN/30 failure.
    unsigned int colon = 0;
    while (colon < length && bytes[colon] != ':' && bytes[colon] != ',') {
        ++colon;
    }
    if (colon == length || bytes[colon] != ':') {
        dos_status(unit, model, DOS_STATUS_NO_FILE, 0, 0);
        return;
    }
    unsigned int equals = colon + 1u;
    while (equals < length && bytes[equals] != '=') {
        ++equals;
    }
    if (equals == length) {
        dos_status(unit, model, DOS_STATUS_SYNTAX, 0, 0);
        return;
    }
    // PARSE's shifted CR terminates structural scanning of the second stream.
    for (unsigned int position = 0; position < length; ++position) {
        const uint8_t byte = bytes[position];
        if (position > equals && byte == 0x8d) {
            break;
        }
        if (byte == ',' || byte == '*' || byte == '?') {
            dos_status(unit, model, DOS_STATUS_SYNTAX, 0, 0);
            return;
        }
    }
    // ALLDRS inherits LSTDRV for the target. SETDRV consumes a two-byte
    // selector plus ':' (SD40) or a single ':', retaining inherited drive.
    const uint8_t selector = bytes[colon - 1u];
    const uint8_t target = selector == '0' || selector == '1' ? selector - '0' : unit->last_drive;
    uint8_t source = target;
    unsigned int start = equals + 1u;
    (void)set_drive(bytes, length, &start, &source);
    // RENAME binds the source disk, with differing prefixes widening target
    // collision checks rather than moving the file to the destination disk.
    dos_rename_work_t work = {
        .source_drive = source,
        .track = directory_track(model),
        .sector = DOS_DIRECTORY_FIRST_SECTOR,
        .both_drives = target != source,
        .pending = true,
    };
    // Retain the zero-length target marker so rename_work can reproduce
    // TRNAME's native empty-target spill instead of sanitizing the request.
    work.lengths[DOS_RENAME_TARGET] = (uint8_t)command_name(bytes, length, colon + 1u, work.names[DOS_RENAME_TARGET]);
    work.empty_target = work.lengths[DOS_RENAME_TARGET] == 0;
    work.lengths[DOS_RENAME_SOURCE] = (uint8_t)command_name(bytes, length, start, work.names[DOS_RENAME_SOURCE]);
    unit->selected_drive = source;
    if (dos_media_reference(media, index, source, &work.media[source]) != DOS_MEDIA_OK) {
        dos_status(unit, model, DOS_STATUS_NOT_READY, 0, 0);
        return;
    }
    // A differing destination prefix checks both disks, but never moves the file.
    dos_media_reference(media, index, source ^ 1u, &work.media[source ^ 1u]);

    // Host resource policy probes an available logical index but publishes
    // no channel for this job. Only the two scratch pages are actually claimed.
    unsigned int internal = 0;
    while (internal < DOS_FILE_CHANNEL_COUNT &&
           (unit->channels[internal].allocated || unit->directory_internal == internal + 1u)) {
        ++internal;
    }
    work.scratch[0] = get_buffer(unit);
    work.scratch[1] = get_buffer(unit);
    if (internal == DOS_FILE_CHANNEL_COUNT || work.scratch[0] == DOS_UNUSED || work.scratch[1] == DOS_UNUSED) {
        // Roll back only successful claims, leaving peer owners untouched.
        for (unsigned int buffer = 0; buffer < count_of(work.scratch); ++buffer) {
            if (work.scratch[buffer] != DOS_UNUSED) {
                unit->buffer_use &= (uint16_t)~(1u << work.scratch[buffer]);
            }
        }
        dos_status(unit, model, DOS_STATUS_NO_CHANNEL, 0, 0);
        return;
    }
    // Publish the fully reserved job. OK is its working status, not proof
    // that either name exists or the rename has reached persistent storage.
    unit->rename = work;
    unit->command = DOS_COMMAND_RENAME;
    dos_status(unit, model, DOS_STATUS_OK, 0, 0);
}

// Parse SCRATCH's pattern group/type filter and reserve its cooperative work.
// Defer matching, active/locked checks, deletion, and allocation release.
static void scratch_start(dos_unit_t* const unit, dos_media_bank_t* const media, const unsigned int index,
                          const unsigned int length) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/parsex
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/parsex
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/setdrv
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/setdrv
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/lookup
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/lookup
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/scrtch
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/scrtch
    //
    // TAGCMD supplies pattern groups. SCRTCH calls FS1SET, ALLDRS, and
    // OPTSCH before iterating matches. C retains this setup in a bounded job
    // rather than deleting entries synchronously inside command dispatch.
    const dos_model_t model = media->units[index].model;
    const uint8_t* const bytes = unit->input.bytes;
    unsigned int colon = 0;
    while (colon < length && bytes[colon] != ':' && bytes[colon] != ',') {
        ++colon;
    }
    if (colon == length || bytes[colon] != ':') {
        dos_status(unit, model, DOS_STATUS_NO_FILE, 0, 0);
        return;
    }
    dos_scratch_work_t work = {
        .length = length,
        .names = 1,
        .track = directory_track(model),
        .sector = DOS_DIRECTORY_FIRST_SECTOR,
        .pending = true,
    };
    // Keep private command storage: dispatch may clear the input buffer
    // before scratch_work resumes matching names from these saved offsets.
    memcpy(work.command, bytes, sizeof(work.command));
    work.starts[0] = colon + 1u;
    // PARSE's pattern flag includes the command prefix preceding the colon.
    unsigned int name = 0;
    for (unsigned int position = 0; position < length; ++position) {
        const uint8_t byte = bytes[position];
        if (byte == '*' || byte == '?') {
            work.patterns |= 1u << name;
        }
        if (position <= colon) {
            continue;
        }
        if (byte == '=') {
            // FS1SET consumes only the first type character. Unknown types
            // disable filtering, while TAGCMD rejects a patterned/grouped FS2.
            for (unsigned int tail = position + 1u; tail < length && bytes[tail] != 0x8d; ++tail) {
                if (bytes[tail] == ',' || bytes[tail] == '*' || bytes[tail] == '?') {
                    dos_status(unit, model, DOS_STATUS_SYNTAX, 0, 0);
                    return;
                }
            }
            const char* const types = "DSPUR";
            const char* const type = bytes[position + 1u] == 0 ? NULL : strchr(types, bytes[position + 1u]);
            work.type = type == NULL ? 0 : (uint8_t)(type - types);
            break;
        }
        if (byte == ',') {
            // PARSE's MXFILS bound retains five starts, then stops scanning.
            work.starts[work.names++] = position + 1u;
            if (++name == DOS_FILENAME_COUNT - 1u) {
                break;
            }
        }
    }
    // ALLDRS carries each resolved drive into the next pattern. A missing
    // group prefix keeps the default flag so LOOKUP can match on a peer.
    const uint8_t selector = bytes[colon - 1u];
    uint8_t drive = selector == '0' || selector == '1' ? selector - '0' : unit->last_drive;
    unsigned int mask = 0;
    for (unsigned int pattern = 0; pattern < work.names; ++pattern) {
        unsigned int start = work.starts[pattern];
        bool omitted = false;
        if (pattern != 0 && !set_drive(bytes, length, &start, &drive)) {
            omitted = true;
            work.defaults |= 1u << pattern;
        }
        work.starts[pattern] = start;
        work.drives[pattern] = drive;
        mask |= 1u << (drive + (omitted ? 2u : 0u));
    }
    // SCHTBL encodes the optimal start drive and zero, one, or two toggles.
    work.drive = mask < 4u    ? (mask == 3u ? work.drives[0] : mask - 1u)
                 : mask < 8u  ? 0
                 : mask < 12u ? 1
                              : work.drives[0];
    work.scans = mask < 3u ? 0 : mask < 12u ? 1 : 2;
    unit->selected_drive = work.drive;

    // Host media identities bind deferred traversal to these image instances.
    // No disk sectors are read while choosing the initial available drive.
    for (unsigned int slot = 0; slot < DOS_MEDIA_SLOTS_PER_UNIT; ++slot) {
        work.media[slot] = (dos_media_ref_t){.unit = index, .slot = slot};
        dos_media_reference(media, index, slot, &work.media[slot]);
    }
    if (work.media[work.drive].identity == 0) {
        // DOS 2.7 OPTSCH omits an absent peer during a multi-drive search.
        if (work.scans != 0 && work.media[work.drive ^ 1u].identity != 0) {
            work.drive ^= 1u;
            work.scans = 0;
            unit->selected_drive = work.drive;
        } else {
            dos_status(unit, model, DOS_STATUS_NOT_READY, 0, 0);
            return;
        }
    }

    // As with RENAME, probe logical capacity without publishing a channel,
    // then reserve two shared pages for directory and chain traversal.
    unsigned int internal = 0;
    while (internal < DOS_FILE_CHANNEL_COUNT &&
           (unit->channels[internal].allocated || unit->directory_internal == internal + 1u)) {
        ++internal;
    }
    work.buffers[0] = get_buffer(unit);
    work.buffers[1] = get_buffer(unit);
    if (internal == DOS_FILE_CHANNEL_COUNT || work.buffers[0] == DOS_UNUSED || work.buffers[1] == DOS_UNUSED) {
        // Undo partial reservations before reporting NO CHANNEL.
        for (unsigned int buffer = 0; buffer < count_of(work.buffers); ++buffer) {
            if (work.buffers[buffer] != DOS_UNUSED) {
                unit->buffer_use &= (uint16_t)~(1u << work.buffers[buffer]);
            }
        }
        dos_status(unit, model, DOS_STATUS_NO_CHANNEL, 0, 0);
        return;
    }
    // The worker, not this setup path, publishes the FILES SCRATCHED count.
    unit->scratch = work;
    unit->command = DOS_COMMAND_SCRATCH;
    dos_status(unit, model, DOS_STATUS_OK, 0, 0);
}

// Bind media and reserve COPY's internal reader for named or all-files work.
// Require the caller's parsed descriptors, initial drive, and phase to be set.
static void copy_queue(dos_unit_t* const unit, dos_media_bank_t* const media, const unsigned int index,
                       dos_copy_work_t* const work) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/rename
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/rename
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/lookup
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/lookup
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tst3
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tst3
    //
    // COPY uses LOOKUP before CY opens its internal channels. This host
    // setup helper has no direct ROM entry: it captures image generations and
    // reserves a GETRCH-style two-page reader for cooperative lookup/copy.
    const dos_model_t model = media->units[index].model;
    for (unsigned int slot = 0; slot < DOS_MEDIA_SLOTS_PER_UNIT; ++slot) {
        work->media[slot] = (dos_media_ref_t){.unit = index, .slot = slot};
        dos_media_reference(media, index, slot, &work->media[slot]);
    }
    unit->selected_drive = work->drive;

    // The target disk must exist. Whole-drive file copy also requires the
    // fixed source disk, whereas named lookup can search an available peer.
    if (work->media[work->files[0].drive].identity == 0 ||
        (work->all_files && work->media[work->drive].identity == 0)) {
        dos_status(unit, model, DOS_STATUS_NOT_READY, 0, 0);
        return;
    }
    // Host absent-image policy narrows the lookup cursor to the present disk.
    if (work->media[work->drive].identity == 0) {
        work->drive ^= 1u;
        work->scans = 0;
    }
    // Allocate before publishing the job. allocate_channel rolls back partial
    // page claims, so failure leaves no queued work or abandoned reader.
    work->reader = allocate_channel(unit, work->media[work->drive], DOS_INTERNAL_READ_SECONDARY, 2);
    if (work->reader == DOS_UNUSED) {
        dos_status(unit, model, DOS_STATUS_NO_CHANNEL, 0, 0);
        return;
    }
    // This internal reader is owned but not bus-ready. No source sector or
    // destination file has been opened yet, and OK is only the working status.
    unit->channels[work->reader].ready = false;
    unit->copy = *work;
    unit->command = DOS_COMMAND_COPY;
    dos_status(unit, model, DOS_STATUS_OK, 0, 0);
}

// Parse named/concatenating COPY or directory-pattern file copy and queue it.
// Capture names and drive-search state without copying data during dispatch.
static void copy_start(dos_unit_t* const unit, dos_media_bank_t* const media, const unsigned int index,
                       const unsigned int length) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/copysetup
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/copysetup
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/parsex
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/parsex
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/copyall
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/copyall
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/setdrv
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/setdrv
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/lookup
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/lookup
    //
    // DSKCPY uses PRSEQ/MOVLP2 without a colon, otherwise TAGCMD/ALLDRS
    // selects named COPY or CPYDTD. C retains descriptors for cooperative lookup/copy
    // rather than rewriting CMDBUF and using the ROM's stacked iterator.
    const dos_model_t model = media->units[index].model;
    if (unit->open.rel_phase != DOS_OPEN_REL_NONE) {
        dos_status(unit, model, DOS_STATUS_NO_CHANNEL, 0, 0);
        return;
    }
    const uint8_t* const bytes = unit->input.bytes;
    unsigned int commas;
    const unsigned int after_colon = command_delimiter(bytes, length, ':', &commas);
    unsigned int equals = 0;
    if (after_colon == 0) {
        // PRSEQ restarts Y, but retains PARSE's comma-table index. Only the
        // bytes immediately beside the first '=' select drives. Prefixes
        // and suffixes are not filenames, and the source byte can be stale.
        while (equals < length && bytes[equals] != '=') {
            if (bytes[equals] == ',' && ++commas >= DOS_FILENAME_COUNT - 1u) {
                equals = length;
                break;
            }
            ++equals;
        }
        if (equals == 0 || equals == length || (bytes[equals - 1u] != '0' && bytes[equals - 1u] != '1') ||
            (bytes[equals + 1u] != '0' && bytes[equals + 1u] != '1') || bytes[equals - 1u] == bytes[equals + 1u]) {
            dos_status(unit, model, DOS_STATUS_SYNTAX, 0, 0);
            return;
        }
        // PRSEQ requires distinct ASCII 0/1 selectors. MOVLP2 copies files
        // by name in directory order, not a sector-for-sector disk image.
        dos_copy_work_t work = {
            .count = 2,
            .drive = bytes[equals + 1u] - '0',
            .reader = DOS_UNUSED,
            .writer = DOS_UNUSED,
            .phase = DOS_COPY_ALL_NEXT,
            .pending = true,
            .all_files = true,
            .all_track = directory_track(model),
            .all_sector = DOS_DIRECTORY_FIRST_SECTOR,
        };
        work.files[0].drive = bytes[equals - 1u] - '0';
        work.files[1].drive = work.drive;
        memset(work.files[DOS_COPY_PATTERN_INDEX].name, DISKIMAGE_FILENAME_PADDING, DISKIMAGE_FILENAME_SIZE);
        work.files[DOS_COPY_PATTERN_INDEX].name[0] = '*';
        work.files[DOS_COPY_PATTERN_INDEX].length = 1;
        copy_queue(unit, media, index, &work);
        return;
    }
    // TAGCMD permits one target before '=' and a bounded source group after
    // it, but no comma before the required colon.
    const unsigned int colon = after_colon - 1u;
    if (commas != 0) {
        dos_status(unit, model, DOS_STATUS_NO_FILE, 0, 0);
        return;
    }
    equals = colon + 1u;
    while (equals < length && bytes[equals] != '=') {
        ++equals;
    }
    if (equals == length) {
        dos_status(unit, model, DOS_STATUS_SYNTAX, 0, 0);
        return;
    }
    // Match the parsed group boundary: shifted CR terminates the source
    // list, and text past its table capacity is not checked as another name.
    // CPYDTD accepts exactly one source when the destination begins '*'.
    const bool pattern_copy = bytes[colon + 1u] == '*';
    unsigned int sources = 1;
    for (unsigned int position = 0; position < length; ++position) {
        if (position > equals && bytes[position] == 0x8d) {
            break;
        }
        if (position > equals && bytes[position] == ',') {
            if (pattern_copy) {
                dos_status(unit, model, DOS_STATUS_SYNTAX, 0, 0);
                return;
            }
            if (++sources == DOS_FILENAME_COUNT) {
                break;
            }
        }
        if ((!pattern_copy && (bytes[position] == '*' || bytes[position] == '?')) ||
            (position < equals && bytes[position] == ',')) {
            dos_status(unit, model, DOS_STATUS_SYNTAX, 0, 0);
            return;
        }
    }
    dos_copy_work_t work = {
        .count = 1,
        .reader = DOS_UNUSED,
        .writer = DOS_UNUSED,
        .track = directory_track(model),
        .sector = DOS_DIRECTORY_FIRST_SECTOR,
        .pending = true,
    };
    // ALLDRS starts from LSTDRV. Descriptor zero is the target, followed by
    // source descriptors with command_name's bounded, padded names.
    const uint8_t selector = bytes[colon - 1u];
    uint8_t drive = selector == '0' || selector == '1' ? selector - '0' : unit->last_drive;
    work.files[0].drive = drive;
    work.files[0].length = (uint8_t)command_name(bytes, length, colon + 1u, work.files[0].name);
    work.empty_target = work.files[0].length == 0;
    unsigned int mask = 1u << drive;
    unsigned int start = equals + 1u;
    do {
        dos_copy_file_t* const file = &work.files[work.count++];
        // SETDRV consumes '<x>:' (SD40) or ':', retaining the inherited drive
        // on invalid selectors, whereas no prefix sets the default-drive flag.
        const bool omitted = !set_drive(bytes, length, &start, &drive);
        // Empty or overlapping CPYDTD relocation corrupts native command RAM.
        // Reject these unaccepted cases instead of silently normalizing them.
        if (pattern_copy && (start >= length || length - start > DOS_COPY_PATTERN_TEXT_LIMIT)) {
            dos_status(unit, model, DOS_STATUS_SYNTAX, 0, 0);
            return;
        }
        file->drive = drive | (omitted ? DOS_COPY_DEFAULT_DRIVE : 0);
        file->length = (uint8_t)command_name(bytes, length, start, file->name);
        mask |= 1u << (drive + (omitted ? 2u : 0u));
        while (start < length && bytes[start] != ',' && bytes[start] != 0x8d) {
            ++start;
        }
        if (start == length || bytes[start] != ',') {
            break;
        }
        ++start;
    } while (work.count < DOS_FILENAME_COUNT);
    if (pattern_copy) {
        // DOS 2.7 compares the complete ALLDRS bytes, including the default
        // flag. The 4040 lacks that explicit same-drive rejection.
        if (model != DOS_MODEL_4040 && work.files[0].drive == work.files[1].drive) {
            dos_status(unit, model, DOS_STATUS_SYNTAX, 0, 0);
            return;
        }
        memcpy(work.files[DOS_COPY_PATTERN_INDEX].name, work.files[1].name, DISKIMAGE_FILENAME_SIZE);
        work.files[DOS_COPY_PATTERN_INDEX].length = work.files[1].length;
        work.files[DOS_COPY_PATTERN_INDEX].type = DOS_COPY_PATTERN_FLAG;
        work.files[1].drive &= 1u;
        work.drive = work.files[1].drive;
        work.phase = DOS_COPY_ALL_NEXT;
        work.all_files = true;
        work.all_track = directory_track(model);
        work.all_sector = DOS_DIRECTORY_FIRST_SECTOR;
        copy_queue(unit, media, index, &work);
        return;
    }
    // OPTSCH/SCHTBL combine explicit drives in the low two mask bits and
    // defaulted drives in the next two, choosing the start and remaining scans.
    work.drive = mask < 4u    ? (mask == 3u ? work.files[0].drive : mask - 1u)
                 : mask < 8u  ? 0
                 : mask < 12u ? 1
                              : work.files[0].drive;
    work.scans = mask < 3u ? 0 : mask < 12u ? 1 : 2;
    copy_queue(unit, media, index, &work);
}

// Parse block parameters into retained low bytes, defaulting omitted values to zero.
// Return false for table overflow or an unsupported scratch-dependent retained value.
static bool block_parameters(const uint8_t* const input, const unsigned int length, unsigned int cursor,
                             uint8_t* const values, const unsigned int retained) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/block
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/block
    //
    // BP05 skips separators, ASCHEX shifts three digit slots, and AH40 stores
    // low/high results in FILSEC/FILTRK. Callers here consume only low bytes.
    // Partial output on false is not usable, and callers report syntax status.
    memset(values, 0, retained);
    unsigned int parameters = 0;
    uint8_t hundreds = 0;
    bool numeric_seen = false;
    while (cursor < length) {
        if (input[cursor] == ' ' || input[cursor] == DOS_BLOCK_PARAMETER_SKIP || input[cursor] == ',') {
            ++cursor;
            continue;
        }
        // AH10 accepts $30..$3F, not just decimal ASCII. Retain the last
        // three low nibbles, then weight them by DECTAB's 1/10/100.
        uint8_t digits[3] = {0, 0, hundreds};
        const unsigned int start = cursor;
        while (cursor < length && input[cursor] >= '0' && input[cursor] < '@') {
            digits[2] = digits[1];
            digits[1] = digits[0];
            digits[0] = input[cursor++] & 0x0fu;
        }
        if (parameters < retained) {
            // A preceding numeric field determines retained TEMP+2. Before
            // the first one, it still depends on unmodeled caller scratch RAM.
            if (cursor == start && !numeric_seen) {
                return false;
            }
            values[parameters] = (uint8_t)(digits[0] + 10u * digits[1] + 100u * digits[2]);
        }
        hundreds = digits[2];
        numeric_seen |= cursor != start;
        // Even ignored extra values count toward BP20's four-value limit.
        if (++parameters == DOS_FILENAME_COUNT) {
            return false;
        }
        // BP10 also consumes the character which stopped ASCHEX.
        if (cursor < length) {
            ++cursor;
        }
    }
    return true;
}

// Return the position after a delimiter, or zero at EOF/the fourth preceding comma.
// Also return the preceding comma count for callers retaining PARSE's table index.
static unsigned int command_delimiter(const uint8_t* const bytes, const unsigned int length, const uint8_t delimiter,
                                      unsigned int* const commas) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/parsex
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/parsex
    //
    // PR10 increments Y before returning a match. PR25 bounds the comma
    // table at MXFILS-1, and PR30 returns Y=0 when no delimiter is reached.
    // This helper extracts only that scan, not PARSE's pattern/table updates.
    *commas = 0;
    for (unsigned int cursor = 0; cursor < length; ++cursor) {
        if (bytes[cursor] == delimiter) {
            return cursor + 1u;
        }
        if (bytes[cursor] == ',' && ++*commas == DOS_FILENAME_COUNT - 1u) {
            break;
        }
    }
    return 0;
}

// Validate block commands, queue storage work, or position a direct page in RAM.
// Use user_operation for U1/U2 aliases without parsing a B-* operation letter.
static void block_start(dos_unit_t* const unit, dos_media_bank_t* const media, const unsigned int index,
                        const unsigned int length, const uint8_t user_operation) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/block
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/block
    //
    // BLOCK selects a subcommand, BLKPAR parses parameters, and BUFTST/BLKTST
    // select a channel and coordinates. BLKPTR completes in RAM, while C
    // defers BLKRD/UBLKRD/BLKWT/UBLKWT and map operations to scheduled workers.
    const dos_model_t model = media->units[index].model;
    const uint8_t* const bytes = unit->input.bytes;
    unsigned int commas;
    uint8_t operation = user_operation;
    if (user_operation == 0) {
        // BLOCK accepts a longer prefix but uses the first '-' and rejects
        // any preceding comma. Missing/unknown operations give BADCMD.
        const unsigned int delimiter = command_delimiter(bytes, length, '-', &commas);
        if (delimiter == 0) {
            dos_status(unit, model, DOS_STATUS_INVALID_COMMAND, 0, 0);
            return;
        }
        if (commas != 0) {
            dos_status(unit, model, DOS_STATUS_SYNTAX, 0, 0);
            return;
        }
        if (delimiter >= length) {
            dos_status(unit, model, DOS_STATUS_INVALID_COMMAND, 0, 0);
            return;
        }
        operation = bytes[delimiter];
        if (operation != 'R' && operation != 'W' && operation != 'P' && operation != 'A' && operation != 'F') {
            // Arbitrary code execution remains explicitly excluded.
            const bool known = operation == 'E';
            dos_status(unit, model, known ? DOS_STATUS_SYNTAX : DOS_STATUS_INVALID_COMMAND, 0, 0);
            return;
        }
    }
    // BLKPAR starts after the first colon, or at byte index 3 without one.
    // A/F use drive,track,sector without a channel. P uses channel,offset.
    // Read/write commands retain all four values, including their channel.
    const unsigned int colon = command_delimiter(bytes, length, ':', &commas);
    const bool mapping = operation == 'A' || operation == 'F';
    uint8_t parameters[DOS_FILENAME_COUNT - 1u];
    if (!block_parameters(bytes, length, colon != 0 ? colon : DOS_BLOCK_PARAMETER_START, parameters,
                          mapping            ? 3u
                          : operation != 'P' ? count_of(parameters)
                                             : 2u)) {
        dos_status(unit, model, DOS_STATUS_SYNTAX, 0, 0);
        return;
    }
    dos_channel_t* state = NULL;
    const uint8_t secondary = parameters[0];
    const uint8_t channel = dos_find_channel(unit, secondary);
    if (!mapping) {
        // BUFTST uses the byte-sized (SA - 2) < BAMJOB test, excluding SA 14.
        if ((uint8_t)(secondary - DOS_BLOCK_FIRST_SECONDARY) >= DOS_BUFFER_COUNT || channel == DOS_UNUSED ||
            unit->channels[channel].access == DOS_ACCESS_WRITE || unit->channels[channel].access == DOS_ACCESS_APPEND) {
            dos_status(unit, model, DOS_STATUS_NO_CHANNEL, 0, 0);
            return;
        }
        state = &unit->channels[channel];
        if (state->file_type == DISKIMAGE_FTYPE_REL ||
            (state->access != DOS_ACCESS_DIRECT && operation != 'P' && state->directory != DOS_DIRECTORY_NONE)) {
            // Formatted LOAD listings and open REL channels remain explicit
            // host-policy exclusions because their cursors are not raw pages.
            dos_status(unit, model, DOS_STATUS_SYNTAX, 0, 0);
            return;
        }
    }
    if (operation != 'P') {
        // BLKTST folds the drive to bit zero. Validate against model geometry
        // before scheduling, without consulting the image or changing its BAM.
        const unsigned int drive_index = mapping ? 0u : 1u;
        const uint8_t drive = parameters[drive_index] & 1u, track = parameters[drive_index + 1u],
                      sector = parameters[drive_index + 2u];
        unit->selected_drive = drive;
        const diskimage_type_t type = model == DOS_MODEL_4040   ? diskimage_type_d64
                                      : model == DOS_MODEL_8050 ? diskimage_type_d80
                                      : model == DOS_MODEL_8250 ? diskimage_type_d82
                                                                : diskimage_type_none;
        if (type == diskimage_type_none) {
            dos_status(unit, model, DOS_STATUS_NOT_READY, 0, 0);
            return;
        }
        unsigned int sectors;
        if (!diskimage_track_sectors(type, track, &sectors) || sector >= sectors) {
            // 4040 erproc:HEXDEC retains two BCD digits. DOS 2.7 emits hundreds.
            dos_status(unit, model, DOS_STATUS_ILLEGAL_TRACK_SECTOR, model == DOS_MODEL_4040 ? track % 100u : track,
                       model == DOS_MODEL_4040 ? sector % 100u : sector);
            return;
        }
        // Capture the host media generation for deferred work. OK here is
        // the command's working status, not proof that its I/O has completed.
        dos_media_ref_t reference = {.unit = index, .slot = drive};
        dos_media_reference(media, index, drive, &reference);
        if (mapping) {
            unit->block_map = (dos_block_map_work_t){
                .media = reference, .track = track, .sector = sector, .allocate = operation == 'A'};
            unit->command = DOS_COMMAND_BLOCK_MAP;
            dos_status(unit, model, DOS_STATUS_OK, 0, 0);
            return;
        }
        // Keep U1/U2 raw-page semantics distinct from B-R/B-W count-byte
        // handling. No storage job is issued at this dispatch boundary.
        unit->block = (dos_block_work_t){
            .media = reference, .channel = channel, .track = track, .sector = sector, .raw = user_operation != 0};
        unit->command = operation == 'W' ? DOS_COMMAND_BLOCK_WRITE : DOS_COMMAND_BLOCK_READ;
        dos_status(unit, model, DOS_STATUS_OK, 0, 0);
        return;
    }
    if (state->access != DOS_ACCESS_DIRECT) {
        // Ordinary readers need lazy-to-native active-page cursor conversion,
        // which may require reading a successor before BLKPTR can be applied.
        unit->block = (dos_block_work_t){.channel = channel, .offset = parameters[1]};
        unit->command = DOS_COMMAND_READ_POINTER;
        dos_status(unit, model, DOS_STATUS_OK, 0, 0);
        return;
    }
    // BLKPTR/GETPRE prepare the byte without incrementing. RNGET2 can set
    // EOI at LSTCHR, but positioning elsewhere does not clear an existing EOI.
    // B-P leaves drive selection unchanged and issues no sector I/O here.
    state->position = parameters[1];
    state->direct_byte = unit->buffers[state->buffers[state->active]].bytes[state->position];
    if (state->position == state->direct_last) {
        state->direct_eoi = true;
    }
    command_end(unit, model);
}

// Consume a deferred DOS 2.7 reload flag by invalidating host metadata caches.
// Leave actual sector reads to the next lazy metadata consumer.
static void auto_initialize(dos_unit_t* const unit, const uint8_t drive) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/begin
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/romtbl
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/lookup
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tst2
    //
    // CONFIG/CONF10 copies MSCCOM's WPSW flags. JAUTOI consumes the selected
    // flag and calls INITDR after a successful trial, without MAPOUT.
    // This host helper has no direct ROM entry: it implements only deferred
    // cache invalidation, not the physical trial or INITDR's channel sweep.
    if (unit->bam[drive].reinitialize) {
        // Discard dirty cached allocation state without flushing it. Clearing
        // the entire cache also consumes the flag, making this a one-shot step.
        unit->bam[drive] = (dos_bam_t){0};
        unit->free_blocks[drive] = 0;
        unit->free_blocks_valid[drive] = false;
    }
}

// NMI/DIAGOK reinitialize channel ownership without the cold-start RAM tests.
static void warm_reset(dos_unit_t* const unit, const dos_model_t model) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/vector
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/dskint
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/vector
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/begin
    // U9/UI enter NMI -> (VNMI) -> DIAGOK, not DSKINT's RAM clearing.
    memset(unit->channels, 0, sizeof(unit->channels));
    unit->open = (dos_open_work_t){0};
    unit->buffer_use = 0;
    unit->directory_internal = 0;
    for (unsigned int buffer = 0; buffer < DOS_BUFFER_COUNT; ++buffer) {
        unit->buffers[buffer].resident = false;
        unit->buffers[buffer].failed = false;
    }
    // DOS 2.7 CONFIG/MSCCOM sets both WPSW flags. Only a later AUTOI path
    // reloads metadata. Block commands alone can still use the retained BAM.
    if (model != DOS_MODEL_4040) {
        for (unsigned int drive = 0; drive < DOS_MEDIA_SLOTS_PER_UNIT; ++drive) {
            unit->bam[drive].reinitialize = true;
        }
    }
    // Data bytes, LSTJOB drive bits, last-drive/program state and the command
    // buffer survive. 4040 also retains its BAMs. Nothing is flushed.
    dos_status(unit, model, DOS_STATUS_POWER_ON, 0, 0);
}

// Schedule the shared INITDR prefix without giving it ownership of ENDCMD.
static void format_initialize(dos_unit_t* const unit, const dos_media_ref_t reference) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tst2
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tst2
    //
    // No direct ROM entry: retain NEW/DUPLICATE's INITDR prefix as a shared
    // cooperative job. Unlike INTDRV, this prefix must not finish the command.
    unit->initialize = (dos_initialize_work_t){
        .first_drive = reference.slot,
        .slots = 1u << reference.slot,
        .pending = true,
    };
    unit->initialize.media[reference.slot] = reference;
}

// Parse NEW's TAGCMD/ONEDRV names or DUPLICATE's adjacent PRSEQ selectors.
static void format_start(dos_unit_t* const unit, dos_media_bank_t* const media, const unsigned int index,
                         const unsigned int length, const bool duplicate) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/new
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/new
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/copysetup
    const dos_model_t model = media->units[index].model;
    const uint8_t* const bytes = unit->input.bytes;
    dos_format_work_t work = {.duplicate = duplicate, .phase = DOS_FORMAT_INITIALIZE, .reader = DOS_UNUSED};
    uint8_t drive = unit->last_drive;
    unsigned int commas;
    if (duplicate) {
        const unsigned int after = command_delimiter(bytes, length, '=', &commas);
        if (after < 2u || (bytes[after] != '0' && bytes[after] != '1') ||
            (bytes[after - 2u] != '0' && bytes[after - 2u] != '1') || bytes[after] == bytes[after - 2u]) {
            dos_status(unit, model, DOS_STATUS_SYNTAX, 0, 0);
            return;
        }
        drive = bytes[after - 2u] - '0';
        work.source = (dos_media_ref_t){.unit = index, .slot = drive ^ 1u};
        dos_media_reference(media, index, work.source.slot, &work.source);
        work.full = true;
    } else {
        const unsigned int after = command_delimiter(bytes, length, ':', &commas);
        if (after == 0 || commas != 0) {
            dos_status(unit, model, DOS_STATUS_NO_FILE, 0, 0);
            return;
        }
        for (unsigned int prefix = 0; prefix + 2u < after; ++prefix) {
            if (bytes[prefix] == '*' || bytes[prefix] == '?') {
                dos_status(unit, model, DOS_STATUS_SYNTAX, 0, 0);
                return;
            }
        }
        // TAGCMD backs Y up to ':'-1 before TC35 scans for '=' and wildcards,
        // stopping at the fourth comma (MXFILS-1).
        unsigned int parse_commas = 0, first_comma = length;
        for (unsigned int position = after - 2u; position < length; ++position) {
            if (bytes[position] == '*' || bytes[position] == '?' || bytes[position] == '=') {
                dos_status(unit, model, DOS_STATUS_SYNTAX, 0, 0);
                return;
            }
            if (bytes[position] == ',') {
                if (parse_commas == 0) {
                    first_comma = position;
                }
                if (++parse_commas == DOS_FILENAME_COUNT - 1u) {
                    break;
                }
            }
        }
        const uint8_t selector = bytes[after - 2u];
        if (selector == '0' || selector == '1') {
            drive = selector - '0';
        }
        work.empty_label = command_name(bytes, length, after, work.name) == 0;
        if (work.empty_label) {
            work.name[0] = bytes[after];
        }
        work.full = first_comma + 1u < length;
        if (work.full) {
            // TRNAME truncates the name, but FILTBL+1 still addresses the
            // original ID. Its second byte can be retained command storage.
            work.id[0] = bytes[first_comma + 1u];
            work.id[1] = bytes[first_comma + 2u];
            work.phase = DOS_FORMAT_START;
        }
    }
    work.media = (dos_media_ref_t){.unit = index, .slot = drive};
    dos_media_reference(media, index, drive, &work.media);
    unit->format = work;
    unit->command = DOS_COMMAND_FORMAT;
    unit->selected_drive = duplicate ? work.source.slot : drive;
    dos_status(unit, model, DOS_STATUS_OK, 0, 0);
    if (work.phase == DOS_FORMAT_INITIALIZE) {
        format_initialize(unit, duplicate ? work.source : work.media);
    }
}

// Build one native NEWMAP page, optionally reserving the directory/BAM chain.
static void format_map(dos_unit_t* const unit, const dos_media_bank_t* const media, const bool reserve) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/verdir
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/new
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/map
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/new
    //
    // NEWMAP builds free-sector bits, then NEW reserves directory/BAM links.
    // Construct one host page at a time: four-byte 4040 entries or five-byte
    // DOS 2.7 entries with an exclusive upper track bound. No I/O occurs.
    const dos_format_work_t* const work = &unit->format;
    const dos_model_t model = media->units[work->media.unit].model;
    const diskimage_t* const image = &media->units[work->media.unit].slots[work->media.slot].io.image;
    const unsigned int tracks = model == DOS_MODEL_4040   ? DISKIMAGE_D64_TRACK_COUNT
                                : model == DOS_MODEL_8050 ? DISKIMAGE_D80_TRACK_COUNT
                                                          : DISKIMAGE_D82_TRACK_COUNT;
    const unsigned int parts = (tracks + DOS_BAM_TRACKS_PER_PART - 1u) / DOS_BAM_TRACKS_PER_PART;
    uint8_t* const bytes = unit->bam[work->media.slot].buffer.bytes;
    memset(bytes, 0, DISKIMAGE_SECTOR_SIZE);
    const unsigned int low = model == DOS_MODEL_4040 ? 1u : work->part * DOS_BAM_TRACKS_PER_PART + 1u;
    const unsigned int high = model == DOS_MODEL_4040 ? tracks + 1u : MIN(low + DOS_BAM_TRACKS_PER_PART, tracks + 1u);
    // Chain DOS 2.7's 50-track map parts before the common directory sector.
    bytes[0] = model == DOS_MODEL_4040   ? DOS_DIRECTORY_TRACK_4040
               : work->part + 1u < parts ? DOS_BAM_TRACK_8050
                                         : DOS_DIRECTORY_TRACK_8050;
    bytes[1] = model == DOS_MODEL_4040 || work->part + 1u == parts ? DOS_DIRECTORY_FIRST_SECTOR
                                                                   : (work->part + 1u) * DOS_BAM_PART_INTERLEAVE;
    bytes[DOS_BAM_VERSION_OFFSET] = model == DOS_MODEL_4040 ? DOS_VERSION_4040 : DOS_VERSION_8050;
    if (model != DOS_MODEL_4040) {
        bytes[4] = low;
        bytes[5] = high;
    }
    // Count only real geometry bits as free. Reservation clears the same
    // directory/header and BAM allocations that NEW marks through USEDTS.
    for (unsigned int track = low; track < high; ++track) {
        unsigned int sectors;
        vet(diskimage_track_sectors(image->type, track, &sectors), "invalid format track %u", track);
        uint8_t* const entry = bytes + (model == DOS_MODEL_4040 ? track * 4u : 6u + (track - low) * 5u);
        for (unsigned int sector = 0; sector < sectors; ++sector) {
            const bool used =
                reserve && ((track == directory_track(model) && sector <= DOS_DIRECTORY_FIRST_SECTOR) ||
                            (model != DOS_MODEL_4040 && track == DOS_BAM_TRACK_8050 &&
                             sector % DOS_BAM_PART_INTERLEAVE == 0 && sector / DOS_BAM_PART_INTERLEAVE < parts));
            if (!used) {
                ++entry[0];
                entry[1u + sector / 8u] |= (uint8_t)(1u << (sector % 8u));
            }
        }
    }
}

// Transfer NEW's padded label, ID and DOS version to its native header offsets.
static void format_label(dos_unit_t* const unit, const dos_model_t model) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/new
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/new
    //
    // NEW and DOS 2.7 TRNHDR install TRNAME's padded name, two-byte disk ID
    // and version 2A/2C. Header offsets differ from the BAM entry layout.
    const dos_format_work_t* const work = &unit->format;
    uint8_t* const bytes = unit->bam[work->media.slot].buffer.bytes;
    const unsigned int name = model == DOS_MODEL_4040 ? DOS_HEADER_NAME_4040 : DOS_HEADER_NAME_8050;
    // TRCMBF copies the delimiter once when STRSIZ=0, then TRNAME pads 27 $A0 bytes.
    memset(bytes + name, DISKIMAGE_FILENAME_PADDING, DOS_DIRECTORY_NAME_SIZE + (work->empty_label ? 1u : 0u));
    memcpy(bytes + name, work->name, DISKIMAGE_FILENAME_SIZE);
    memcpy(bytes + name + DOS_DISK_ID_OFFSET, work->id, sizeof(work->id));
    bytes[name + DOS_DISK_VERSION_OFFSET] = '2';
    bytes[name + DOS_DISK_VERSION_OFFSET + 1u] = model == DOS_MODEL_4040 ? DOS_VERSION_4040 : DOS_VERSION_8050;
}

// Begin the next native eleven-buffer DUPLICATE group on the current track.
static void format_copy_group(dos_format_work_t* const work) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/duplct
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/duplct
    //
    // SETRH/SETR3 fills jobs 10 down to zero while decrementing SECTOR.
    // This host phase initializer retains that eleven-page grouping, but
    // format_work submits reads and writes serially rather than in parallel.
    work->group_low = work->sector > DOS_DUPLICATE_LAST_BUFFER ? work->sector - DOS_DUPLICATE_LAST_BUFFER : 0;
    work->first_buffer = DOS_DUPLICATE_LAST_BUFFER - (work->sector - work->group_low);
    work->buffer = work->first_buffer;
    work->phase = DOS_FORMAT_COPY_READ;
}

// Advance destructive NEW/DUPLICATE by at most one synchronous media operation.
static void format_work(dos_unit_t* const unit, dos_media_bank_t* const media) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/new
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/new
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/map
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/duplct
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/duplct
    //
    // Raw images expose formatter data bytes, not magnetic headers/gaps.
    // Both pinned formatter payloads write zero-filled sector data (the 4040
    // $064B loop and DOS 2.7 $063B loop with FMTDAT=0 in
    // tools/drive-roms/drive-emulation-roms.json). Their physical retries,
    // parallel controller jobs, and RAM code echo are not modeled here.
    // Captured identities and one-sector turns bound host work.
    dos_format_work_t* const work = &unit->format;
    const dos_media_ref_t reference = work->media;
    const dos_model_t model = media->units[reference.unit].model;
    const diskimage_t* const image = &media->units[reference.unit].slots[reference.slot].io.image;
    dos_bam_t* const bam = &unit->bam[reference.slot];
    uint8_t* const bytes = bam->buffer.bytes;
    const unsigned int tracks = model == DOS_MODEL_4040   ? DISKIMAGE_D64_TRACK_COUNT
                                : model == DOS_MODEL_8050 ? DISKIMAGE_D80_TRACK_COUNT
                                                          : DISKIMAGE_D82_TRACK_COUNT;
    const unsigned int parts = (tracks + DOS_BAM_TRACKS_PER_PART - 1u) / DOS_BAM_TRACKS_PER_PART;
    const uint8_t version = model == DOS_MODEL_4040 ? DOS_VERSION_4040 : DOS_VERSION_8050;
    if (work->phase == DOS_FORMAT_INITIALIZE || work->phase == DOS_FORMAT_COPY_FINISH) {
        if (unit->initialize.pending) {
            initialize_work(unit, media);
            return;
        }
        if (unit->initialize.failed) {
            if (work->phase == DOS_FORMAT_COPY_FINISH) {
                unit->buffer_use &= (uint16_t)~((1u << (DOS_DUPLICATE_LAST_BUFFER + 1u)) - 1u);
            }
            unit->command = DOS_COMMAND_IDLE;
            return;
        }
        if (work->phase == DOS_FORMAT_COPY_FINISH) {
            unit->buffer_use &= (uint16_t)~((1u << (DOS_DUPLICATE_LAST_BUFFER + 1u)) - 1u);
            unit->selected_drive = reference.slot;
            unit->command = DOS_COMMAND_IDLE;
            command_end(unit, model);
            return;
        }
        const dos_media_ref_t initialized = work->duplicate ? work->source : reference;
        const dos_bam_t* const initialized_bam = &unit->bam[initialized.slot];
        if (initialized_bam->buffer.bytes[DOS_BAM_VERSION_OFFSET] != version) {
            unit->selected_drive = initialized.slot;
            dos_status(unit, model, DOS_STATUS_POWER_ON, initialized_bam->buffer.track, initialized_bam->buffer.sector);
            unit->command = DOS_COMMAND_IDLE;
            return;
        }
        unit->selected_drive = reference.slot;
        work->phase = DOS_FORMAT_START;
        return;
    }
    unit->selected_drive = work->phase == DOS_FORMAT_COPY_READ ? work->source.slot : reference.slot;
    dos_media_ref_t current;
    if (dos_media_reference(media, reference.unit, reference.slot, &current) != DOS_MEDIA_OK ||
        current.identity != reference.identity) {
        unit->selected_drive = reference.slot;
        storage_error(unit, media, reference, reference.identity == 0 ? DOS_MEDIA_ABSENT : DOS_MEDIA_STALE, true,
                      work->track, work->sector);
        goto failed;
    }
    if (work->duplicate &&
        (dos_media_reference(media, work->source.unit, work->source.slot, &current) != DOS_MEDIA_OK ||
         current.identity != work->source.identity)) {
        unit->selected_drive = work->source.slot;
        storage_error(unit, media, work->source, DOS_MEDIA_STALE, false, work->track, work->sector);
        goto failed;
    }
    if (work->phase == DOS_FORMAT_START) {
        if (work->full) {
            // DOS 2.7 NEW calls CLRCHN (SA 14..1, on either disk).
            // DUPLICATE calls CLDCHN for the destination disk's active LSTJOB pages.
            if (work->duplicate) {
                free_drive_channels(unit, reference.slot);
            } else if (model != DOS_MODEL_4040) {
                for (uint8_t channel = 0; channel < DOS_FILE_CHANNEL_COUNT; ++channel) {
                    const dos_channel_t* const file = &unit->channels[channel];
                    if (file->allocated && file->secondary != IEEE_LOAD_CHANNEL) {
                        free_channel(unit, channel);
                    }
                }
            }
            // Never overwrite live pages with formatter/copy scratch. This is
            // an explicit host resource safeguard, as for VALIDATE's fixed pages.
            const unsigned int scratch_count = work->duplicate           ? DOS_DUPLICATE_LAST_BUFFER + 1u
                                               : model == DOS_MODEL_4040 ? 3u
                                                                         : 4u;
            const uint16_t scratch = (1u << scratch_count) - 1u;
            if (unit->buffer_use & scratch) {
                dos_status(unit, model, DOS_STATUS_NO_CHANNEL, 0, 0);
                goto failed;
            }
            if (work->duplicate) {
                unit->buffer_use |= scratch;
            }
        }
        *bam = (dos_bam_t){.media = reference};
        bam->buffer.resident = true;
        bam->buffer.bytes[DOS_BAM_VERSION_OFFSET] = version;
        unit->free_blocks_valid[reference.slot] = false;
        work->track = 1;
        work->sector = 0;
        work->part = 0;
        work->phase = work->full ? DOS_FORMAT_ERASE : model == DOS_MODEL_4040 ? DOS_FORMAT_DIRECTORY : DOS_FORMAT_MAP;
        return;
    }
    if (work->phase == DOS_FORMAT_ERASE) {
        memset(bytes, 0, DISKIMAGE_SECTOR_SIZE);
        // Formatting replaces foreign versions without consulting their BAM.
        // It still goes through media generation/write-protection validation.
        if (!storage_error(unit, media, reference, dos_media_write(media, reference, work->track, work->sector, bytes),
                           true, work->track, work->sector)) {
            goto failed;
        }
        unsigned int sectors;
        vet(diskimage_track_sectors(image->type, work->track, &sectors), "invalid format track %u", work->track);
        if (++work->sector == sectors) {
            work->sector = 0;
            ++work->track;
        }
        if (work->track > tracks) {
            bytes[DOS_BAM_VERSION_OFFSET] = version;
            if (work->duplicate) {
                work->track = 1;
                vet(diskimage_track_sectors(image->type, work->track, &sectors), "invalid duplicate track");
                work->sector = sectors - 1u;
                format_copy_group(work);
            } else {
                work->phase = model == DOS_MODEL_4040 ? DOS_FORMAT_DIRECTORY : DOS_FORMAT_MAP;
            }
        }
        return;
    }
    if (work->phase == DOS_FORMAT_COPY_READ || work->phase == DOS_FORMAT_COPY_WRITE) {
        const uint8_t sector = work->group_low + work->buffer - work->first_buffer;
        uint8_t* const page = unit->buffers[work->buffer].bytes;
        if (work->phase == DOS_FORMAT_COPY_READ) {
            if (!storage_error(unit, media, work->source,
                               read_sector(unit, media, work->source, work->track, sector, page), false, work->track,
                               sector)) {
                goto failed;
            }
        } else if (!write_sector(unit, media, reference, work->track, sector, page)) {
            goto failed;
        }
        if (++work->buffer > DOS_DUPLICATE_LAST_BUFFER) {
            work->buffer = work->first_buffer;
            if (work->phase == DOS_FORMAT_COPY_READ) {
                work->phase = DOS_FORMAT_COPY_WRITE;
            } else if (work->group_low != 0) {
                work->sector = work->group_low - 1u;
                format_copy_group(work);
            } else if (++work->track <= tracks) {
                unsigned int sectors;
                vet(diskimage_track_sectors(image->type, work->track, &sectors), "invalid duplicate track");
                work->sector = sectors - 1u;
                format_copy_group(work);
            } else {
                work->phase = DOS_FORMAT_COPY_FINISH;
                format_initialize(unit, reference);
            }
        }
        return;
    }
    if (work->phase == DOS_FORMAT_MAP) {
        format_map(unit, media, false);
        const uint8_t sector = work->part * DOS_BAM_PART_INTERLEAVE;
        if (!write_sector(unit, media, reference, DOS_BAM_TRACK_8050, sector, bytes)) {
            goto failed;
        }
        if (++work->part == parts) {
            work->part = 0;
            work->phase = DOS_FORMAT_DIRECTORY;
        }
        return;
    }
    if (work->phase == DOS_FORMAT_DIRECTORY || work->phase == DOS_FORMAT_DISK_HEADER) {
        memset(bytes, 0, DISKIMAGE_SECTOR_SIZE);
        const uint8_t sector = work->phase == DOS_FORMAT_DIRECTORY ? DOS_DIRECTORY_FIRST_SECTOR : 0;
        if (sector == DOS_DIRECTORY_FIRST_SECTOR) {
            bytes[1] = DOS_DIRECTORY_LAST_MARKER;
        } else {
            bytes[0] = DOS_BAM_TRACK_8050;
            bytes[DOS_BAM_VERSION_OFFSET] = version;
            format_label(unit, model);
        }
        // The shared cache doubles as the write source, so keep its version
        // unset or native. A directory page's byte 2 is zero.
        if (!write_sector(unit, media, reference, directory_track(model), sector, bytes)) {
            goto failed;
        }
        if (sector == DOS_DIRECTORY_FIRST_SECTOR && model != DOS_MODEL_4040) {
            work->phase = DOS_FORMAT_DISK_HEADER;
        } else if (model == DOS_MODEL_4040) {
            work->phase = DOS_FORMAT_RESERVE;
        } else {
            bam->buffer.resident = false;
            work->phase = DOS_FORMAT_NEW_CHAIN;
        }
        return;
    }
    if (work->phase == DOS_FORMAT_NEW_CHAIN) {
        // DOS 2.7 NEW3/N150 marks (DIRTRK,0) used, opens IRSA at (DIRTRK,0),
        // and follows links through BAM parts and (DIRTRK,1) marking each used.
        if (work->reader == DOS_UNUSED) {
            if (!mark_sector(unit, media, reference, directory_track(model), 0, false)) {
                goto failed;
            }
            work->reader = allocate_channel(unit, reference, DOS_INTERNAL_READ_SECONDARY, 2);
            if (work->reader == DOS_UNUSED) {
                dos_status(unit, model, DOS_STATUS_NO_CHANNEL, 0, 0);
                goto failed;
            }
            dos_channel_t* const reader = &unit->channels[work->reader];
            reader->ready = false;
            if (!load_buffer(unit, media, reader, directory_track(model), 0)) {
                dos_status(unit, model, DOS_STATUS_READ_ERROR, directory_track(model), 0);
                goto failed;
            }
            const uint8_t* const first = unit->buffers[reader->buffers[0]].bytes;
            if (first[0] != 0) {
                dos_buffer_t* const alternate = &unit->buffers[reader->buffers[1]];
                alternate->track = first[0];
                alternate->sector = first[1];
                alternate->failed =
                    read_sector(unit, media, reference, first[0], first[1], alternate->bytes) != DOS_MEDIA_OK;
                alternate->resident = true;
            }
            work->visited = 0;
            return;
        }
        dos_channel_t* const reader = &unit->channels[work->reader];
        const uint8_t* const current_page = unit->buffers[reader->buffers[reader->active]].bytes;
        const uint8_t next_track = current_page[0], next_sector = current_page[1];
        if (next_track == 0) {
            work->phase = DOS_FORMAT_RESERVE;
            return;
        }
        if (++work->visited > image->size / DISKIMAGE_SECTOR_SIZE) {
            dos_status(unit, model, DOS_STATUS_DIRECTORY_ERROR, next_track, next_sector);
            goto failed;
        }
        unsigned int next_sectors;
        if (!diskimage_track_sectors(image->type, next_track, &next_sectors) || next_sector >= next_sectors) {
            dos_status(unit, model, DOS_STATUS_ILLEGAL_TRACK_SECTOR, next_track, next_sector);
            goto failed;
        }
        if (!mark_sector(unit, media, reference, next_track, next_sector, false)) {
            goto failed;
        }
        reader->active ^= 1u;
        if (!load_buffer(unit, media, reader, next_track, next_sector)) {
            dos_status(unit, model, DOS_STATUS_READ_ERROR, next_track, next_sector);
            goto failed;
        }
        const uint8_t* const loaded = unit->buffers[reader->buffers[reader->active]].bytes;
        if (loaded[0] != 0) {
            dos_buffer_t* const alternate = &unit->buffers[reader->buffers[reader->active ^ 1u]];
            alternate->track = loaded[0];
            alternate->sector = loaded[1];
            alternate->failed =
                read_sector(unit, media, reference, loaded[0], loaded[1], alternate->bytes) != DOS_MEDIA_OK;
            alternate->resident = true;
        }
        return;
    }
    if (work->phase == DOS_FORMAT_RESERVE) {
        if (model == DOS_MODEL_4040) {
            // DOS_4040/new writes (18,0) via DRTWRT and finishes at ENDCMD without rereading.
            format_map(unit, media, true);
            format_label(unit, model);
            if (!write_sector(unit, media, reference, DOS_DIRECTORY_TRACK_4040, 0, bytes)) {
                goto failed;
            }
            bam->buffer.track = DOS_DIRECTORY_TRACK_4040;
            bam->buffer.sector = 0;
            bam->buffer.resident = true;
            bam->buffer.failed = false;
            bam->dirty = false;
            unsigned int free_total = 0;
            for (unsigned int current_track = 1; current_track <= tracks; ++current_track) {
                if (current_track != DOS_DIRECTORY_TRACK_4040) {
                    free_total += bytes[current_track * 4u];
                }
            }
            unit->free_blocks[reference.slot] = (uint16_t)free_total;
            unit->free_blocks_valid[reference.slot] = true;
            unit->selected_drive = reference.slot;
            unit->command = DOS_COMMAND_IDLE;
            command_end(unit, model);
            return;
        }
        // DOS 2.7 N160 calls SCRBAM before NF05 walks all BAM parts.
        if (!flush_bam(unit, media, bam)) {
            goto failed;
        }
        work->track = 1;
        unit->free_blocks[reference.slot] = 0;
        unit->free_blocks_valid[reference.slot] = false;
        work->phase = DOS_FORMAT_RELOAD;
        return;
    }
    vet(work->phase == DOS_FORMAT_RELOAD, "invalid format phase %u", work->phase);
    // DOS 2.7 NF05 sums free counts across all BAM parts via SETMAP, leaving
    // the final BAM part resident before ENDCMD/FREICH.
    const uint8_t* entry = bam_entry(unit, media, reference, work->track);
    if (entry == NULL) {
        goto failed;
    }
    const unsigned int high = bam->buffer.bytes[5];
    if (high <= work->track) {
        dos_status(unit, model, DOS_STATUS_DIRECTORY_ERROR, bam->buffer.track, bam->buffer.sector);
        goto failed;
    }
    while (work->track < high && work->track <= tracks) {
        if (work->track != directory_track(model)) {
            unit->free_blocks[reference.slot] += entry[0];
        }
        ++work->track;
        entry += 5u;
    }
    if (work->track <= tracks) {
        return;
    }
    unit->free_blocks_valid[reference.slot] = true;
    if (work->reader != DOS_UNUSED && unit->channels[work->reader].allocated) {
        free_channel(unit, work->reader);
        work->reader = DOS_UNUSED;
    }
    unit->selected_drive = reference.slot;
    unit->command = DOS_COMMAND_IDLE;
    command_end(unit, model);
    return;

failed:
    if (work->reader != DOS_UNUSED && unit->channels[work->reader].allocated) {
        free_channel(unit, work->reader);
        work->reader = DOS_UNUSED;
    }
    if (bam->buffer.resident && bam->buffer.track == 0) {
        *bam = (dos_bam_t){0};
        unit->free_blocks_valid[reference.slot] = false;
    }
    if (work->duplicate && work->phase >= DOS_FORMAT_ERASE) {
        unit->buffer_use &= (uint16_t)~((1u << (DOS_DUPLICATE_LAST_BUFFER + 1u)) - 1u);
    }
    unit->command = DOS_COMMAND_IDLE;
}

// Dispatch collected command bytes, scheduling supported disk operations.
// Return whether the caller should clear command storage, not command success.
static bool command_start(dos_unit_t* const unit, dos_media_bank_t* const media, const unsigned int index) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/parsex
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/parsex
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/block
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/block
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/vector
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/vector
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tst2
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tst2
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/verdir
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/verdir
    //
    // PARSXQ/CMDSET dispatch by the first byte through CMDTBL/CJUMPL/CJUMPH.
    // C starters perform command-specific parsing and retain cooperative jobs
    // instead of executing each disk command synchronously before returning.
    const dos_model_t model = media->units[index].model;
    const uint8_t* const bytes = unit->input.bytes;
    unsigned int length = unit->input.length;
    // CMDSET strips CR in either of the last two positions before LONGLN.
    if (length >= 2u) {
        if (bytes[length - 1u] == '\r') {
            --length;
        } else if (bytes[length - 2u] == '\r') {
            length -= 2u;
        }
    }
    if (length > DOS_COMMAND_LIMIT) {
        dos_status(unit, model, DOS_STATUS_COMMAND_TOO_LONG, 0, 0);
        return true;
    }
    // Delegate block subcommands and filename-command validation to their
    // starters. A recognized initial does not itself imply successful parsing.
    if (bytes[0] == 'B') {
        block_start(unit, media, index, length, 0);
        return true;
    }
    if (bytes[0] == 'C') {
        copy_start(unit, media, index, length);
        return true;
    }
    if (bytes[0] == 'N' || bytes[0] == 'D') {
        format_start(unit, media, index, length, bytes[0] == 'D');
        return true;
    }
    if (bytes[0] == 'R') {
        rename_start(unit, media, index, length);
        return true;
    }
    if (bytes[0] == 'S') {
        scratch_start(unit, media, index, length);
        return true;
    }
    if (bytes[0] == 'P') {
        // RECORD calls FNDRCH before TYPFIL, even for short binary requests.
        // FNDRCH preserves internal SA 16..18 and masks larger bytes to $0f.
        // SA 15 maps to the readable error channel, which is not a REL file.
        // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/record
        // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/record
        // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tst2
        uint8_t secondary = bytes[1] > DOS_INTERNAL_WRITE_SECONDARY ? bytes[1] & 0x0fu : bytes[1];
        if (secondary == IEEE_COMMAND_CHANNEL) {
            secondary = IEEE_COMMAND_CHANNEL + 1u;
        }
        const uint8_t channel = dos_find_channel(unit, secondary);
        if (secondary == IEEE_COMMAND_CHANNEL + 1u) {
            dos_status(unit, model, DOS_STATUS_TYPE_MISMATCH, 0, 0);
        } else if (channel == DOS_UNUSED || unit->channels[channel].access == DOS_ACCESS_WRITE ||
                   unit->channels[channel].access == DOS_ACCESS_APPEND) {
            dos_status(unit, model, DOS_STATUS_NO_CHANNEL, 0, 0);
        } else if (unit->channels[channel].file_type != DISKIMAGE_FTYPE_REL) {
            dos_status(unit, model, DOS_STATUS_TYPE_MISMATCH, 0, 0);
        } else if (dos_rel_channel_position(unit, channel, bytes[2] | ((uint16_t)bytes[3] << 8u), bytes[4])) {
            unit->record_channel = channel;
            unit->command = DOS_COMMAND_RECORD;
        } else {
            // Host-failed owners cannot be replaced by another RECORD.
            dos_status(unit, model, DOS_STATUS_NO_CHANNEL, 0, 0);
        }
        return true;
    }
    if (bytes[0] == 'I') {
        // INTDRV uses SIMPRS/IMAGE to choose one disk or both, starting with
        // LSTDRV when no explicit selector is found. Capture host identities
        // now so deferred reads cannot silently follow a replacement image.
        bool both;
        const uint8_t drive = initialize_drive(bytes, length, unit->last_drive, &both);
        unit->initialize = (dos_initialize_work_t){
            .first_drive = drive,
            .slots = both ? (1u << DOS_MEDIA_SLOTS_PER_UNIT) - 1u : 1u << drive,
            .pending = true,
        };
        for (unsigned int slot = 0; slot < DOS_MEDIA_SLOTS_PER_UNIT; ++slot) {
            dos_media_ref_t* const reference = &unit->initialize.media[slot];
            *reference = (dos_media_ref_t){.unit = index, .slot = slot};
            dos_media_reference(media, index, slot, reference);
        }
        // PARSXQ publishes OK before entering the command, not its old error.
        dos_status(unit, model, DOS_STATUS_OK, 0, 0);
        return true;
    }
    if (bytes[0] == 'V') {
        // verdir:VALDAT uses SIMPRS but, unlike INTDRV, never toggles IMAGE.
        // Initialize only that disk, leaving VALIDATE to own final completion.
        bool both;
        const uint8_t drive = initialize_drive(bytes, length, unit->last_drive, &both);
        dos_media_ref_t reference = {.unit = index, .slot = drive};
        dos_media_reference(media, index, drive, &reference);
        unit->validate = (dos_validate_work_t){
            .media = reference,
            .reader = DOS_UNUSED,
            .phase = DOS_VALIDATE_INITIALIZE,
        };
        unit->initialize = (dos_initialize_work_t){
            .first_drive = drive,
            .slots = 1u << drive,
            .pending = true,
        };
        unit->initialize.media[drive] = reference;
        unit->selected_drive = drive;
        unit->command = DOS_COMMAND_VALIDATE;
        dos_status(unit, model, DOS_STATUS_OK, 0, 0);
        return true;
    }
    if (bytes[0] == 'U') {
        // USER reads CMDBUF+1 even for a short request. U0's earlier return
        // can leave its selector there. All storage remains inside the array.
        const uint8_t selector = bytes[1];
        if (selector == '0') {
            // Custom vector mutation is excluded, so USRINT restores a table
            // that is already fixed. It neither closes channels nor ENDCMDs.
            dos_status(unit, model, DOS_STATUS_OK, 0, 0);
            return false;
        }
        // USREXC folds (selector - 1) to a four-bit table index, so alphabetic
        // and numeric aliases share vectors (U1/UA -> UBLKRD, U2/UB -> UBLKWT,
        // U9/UI -> warm NMI, U:/UJ -> cold DSKINT, U;/UK -> ATNIRQ, while
        // buffer-execution entries U3..U8/UC..UH fall through to syntax 30).
        if (((selector - 1u) & DOS_USER_SELECTOR_MASK) == DOS_USER_BLOCK_READ_INDEX) {
            block_start(unit, media, index, length, 'R');
            return true;
        }
        if (((selector - 1u) & DOS_USER_SELECTOR_MASK) == DOS_USER_BLOCK_WRITE_INDEX) {
            block_start(unit, media, index, length, 'W');
            return true;
        }
        if (((selector - 1u) & DOS_USER_SELECTOR_MASK) == DOS_USER_WARM_RESET_INDEX) {
            // UBLOCK's U9/UI vector enters NMI, preserving command RAM.
            warm_reset(unit, model);
            return false;
        }
        if (((selector - 1u) & DOS_USER_SELECTOR_MASK) == DOS_USER_RESET_INDEX) {
            // U:/UJ enters DSKINT, abandoning DOS state without host CLOSE.
            dos_reset(unit, model);
            if (model == DOS_MODEL_4040) {
                // 4040 DSKINT/RAMTST zeroes pages $41/$42 (BAM0/BAM1) in RAM
                // without WPSW/AUTOI, leaving zeroed maps until INITDR runs.
                for (unsigned int slot = 0; slot < DOS_MEDIA_SLOTS_PER_UNIT; ++slot) {
                    dos_media_ref_t reference = {.unit = index, .slot = slot};
                    if (dos_media_reference(media, index, slot, &reference) == DOS_MEDIA_OK) {
                        unit->bam[slot].media = reference;
                        unit->bam[slot].buffer.track = DOS_DIRECTORY_TRACK_4040;
                        unit->bam[slot].buffer.sector = 0;
                        unit->bam[slot].buffer.resident = true;
                        unit->free_blocks_valid[slot] = true;
                    }
                }
            }
            return true;
        }
        if (((selector - 1u) & DOS_USER_SELECTOR_MASK) == DOS_USER_INTERRUPT_INDEX) {
            // Default vector:UBLOCK enters ieee:ATNIRQ, not NMI/DSKINT.
            // The transport already handles ATN. PARSXQ's OK survives and
            // the stack reset bypasses ENDCMD/CLRCB without touching channels.
            dos_status(unit, model, DOS_STATUS_OK, 0, 0);
            return false;
        }
    }
    // Keep each model's recognized command initials distinct. The default
    // buffer-code USER vectors are recognized but deliberately not executed.
    const char* const commands = model == DOS_MODEL_4040 ? "IVDMBUPCRSN" : "VIDMBUP&CRSN";
    // Code/loader exclusions and still-unimplemented native commands use
    // explicit policy error 30, not a claimed native response to that command.
    const bool known = bytes[0] != 0 && strchr(commands, bytes[0]) != NULL;
    dos_status(unit, model, known ? DOS_STATUS_SYNTAX : DOS_STATUS_INVALID_COMMAND, 0, 0);
    return true;
}

// Retire a successfully reserved rename job without changing its final status.
static void rename_finish(dos_unit_t* const unit) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tst4
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tst4
    //
    // FREICH releases internal read/write channels through FRECHN. This host
    // helper has no direct ROM entry: rename_start reserves scratch pages
    // without publishing an internal channel, so release only those page bits.
    dos_rename_work_t* const work = &unit->rename;
    for (unsigned int buffer = 0; buffer < count_of(work->scratch); ++buffer) {
        unit->buffer_use &= (uint16_t)~(1u << work->scratch[buffer]);
    }

    // Stop cooperative execution on success or error, retaining peer owners.
    work->pending = false;
    unit->command = DOS_COMMAND_IDLE;
}

// Search both rename names cooperatively, then update the source entry in place.
// Preserve source-before-collision errors and leave file payloads untouched.
static void rename_work(dos_unit_t* const unit, dos_media_bank_t* const media) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/rename
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/rename
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/lookup
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/lookup
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/trnsfr
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/trnsfr
    //
    // RENAME performs LOOKUP for both names, then CHKIO calls CHKIN before
    // testing destination existence. RDAB/TRNAME/WRTOUT rename the source
    // directory entry, even when differing prefixes require collision checks
    // on both disks. C retains scan/commit state between scheduler calls.
    dos_rename_work_t* const work = &unit->rename;
    const uint8_t drive = work->source_drive ^ work->tried_peer;
    const dos_media_ref_t reference = work->media[drive];
    const dos_model_t model = media->units[reference.unit].model;
    auto_initialize(unit, drive);
    uint8_t* const bytes = unit->buffers[work->scratch[0]].bytes;
    unit->selected_drive = drive;
    if (work->commit) {
        const dos_media_ref_t source = work->media[work->source_drive];
        unit->selected_drive = work->source_drive;
        // Reread at commit so unrelated directory edits cannot be rolled back.
        if (storage_error(unit, media, source,
                          read_sector(unit, media, source, work->source_track, work->source_sector, bytes), false,
                          work->source_track, work->source_sector)) {
            uint8_t* const name = bytes + work->source_entry + DOS_DIRECTORY_NAME_OFFSET;
            // TRNAME replaces the bounded, padded name, preserving normal
            // entry metadata regardless of its closed or locked state.
            memcpy(name, work->names[DOS_RENAME_TARGET], DISKIMAGE_FILENAME_SIZE);
            if (work->empty_target) {
                // TRCMBF copies '=' even at a zero-length limit, then TRNAME
                // pads sixteen bytes, spilling into the next entry field.
                name[0] = '=';
                name[DISKIMAGE_FILENAME_SIZE] = DISKIMAGE_FILENAME_PADDING;
            }
            if (write_sector(unit, media, source, work->source_track, work->source_sector, bytes)) {
                for (unsigned int index = 0; index < DOS_FILE_CHANNEL_COUNT; ++index) {
                    dos_channel_t* const channel = &unit->channels[index];
                    if (channel->allocated && channel->access == DOS_ACCESS_WRITE &&
                        channel->media.identity == source.identity && channel->media.slot == source.slot &&
                        channel->directory_track == work->source_track &&
                        channel->directory_sector == work->source_sector &&
                        channel->directory_entry == work->source_entry) {
                        // C writers retain a name for retryable publication.
                        // Keep a later CLOSE from undoing a native rename.
                        memcpy(channel->pattern, name, sizeof(channel->pattern));
                    }
                }
                // Host flush is separate from native WRTOUT/WATJOB. A flush
                // failure reports an error without undoing the directory write.
                if (storage_error(unit, media, source, dos_media_flush_unit(media, source.unit), true, 0, 0)) {
                    command_end(unit, model);
                }
            }
        }
        rename_finish(unit);
        return;
    }
    // Host corruption bound: a directory cycle cannot keep the job alive
    // indefinitely. Media reads also validate the captured image identity.
    const unsigned int limit = media->units[reference.unit].slots[drive].io.image.size / DISKIMAGE_SECTOR_SIZE;
    if (work->visited++ >= limit) {
        dos_status(unit, model, DOS_STATUS_DIRECTORY_ERROR, work->track, work->sector);
        rename_finish(unit);
        return;
    }
    if (!storage_error(unit, media, reference, read_sector(unit, media, reference, work->track, work->sector, bytes),
                       false, work->track, work->sector)) {
        rename_finish(unit);
        return;
    }
    // LOOKUP/COMPAR retain first matches. Only the source disk can supply the
    // source entry, while a target collision may be found on either disk.
    for (unsigned int offset = 0; offset < DISKIMAGE_SECTOR_SIZE; offset += DISKIMAGE_DIRECTORY_ENTRY_SIZE) {
        const uint8_t* const entry = bytes + offset;
        if (entry[DOS_DIRECTORY_TYPE_OFFSET] == 0 ||
            (entry[DOS_DIRECTORY_TRACK_OFFSET] & (model == DOS_MODEL_4040 ? 0x7fu : 0xffu)) == 0) {
            continue;
        }
        if (drive == work->source_drive && !(work->found & DOS_RENAME_SOURCE_FOUND) &&
            name_matches(work->names[DOS_RENAME_SOURCE], work->lengths[DOS_RENAME_SOURCE],
                         entry + DOS_DIRECTORY_NAME_OFFSET)) {
            work->found |= DOS_RENAME_SOURCE_FOUND;
            work->source_track = work->track;
            work->source_sector = work->sector;
            work->source_entry = (uint8_t)offset;
        }
        if (!(work->found & DOS_RENAME_TARGET_FOUND) &&
            name_matches(work->names[DOS_RENAME_TARGET], work->lengths[DOS_RENAME_TARGET],
                         entry + DOS_DIRECTORY_NAME_OFFSET)) {
            work->found |= DOS_RENAME_TARGET_FOUND;
        }
        if (work->found == DOS_RENAME_ALL_FOUND) {
            break;
        }
    }
    // Follow one directory-sector link per pass before considering the peer.
    if (work->found != DOS_RENAME_ALL_FOUND && bytes[0] != 0) {
        work->track = bytes[0];
        work->sector = bytes[1];
        return;
    }
    if (work->found != DOS_RENAME_ALL_FOUND && work->both_drives && !work->tried_peer &&
        work->media[drive ^ 1u].identity != 0) {
        // Preserve earlier matches across the optional second-disk scan.
        work->tried_peer = true;
        work->track = directory_track(model);
        work->sector = DOS_DIRECTORY_FIRST_SECTOR;
        work->visited = 0;
        return;
    }
    // CHKIN's missing source wins over CHKIO's collision, including when both
    // conditions hold. Renaming a file to itself is an existing-target error.
    if (!(work->found & DOS_RENAME_SOURCE_FOUND)) {
        dos_status(unit, model, DOS_STATUS_NOT_FOUND, 0, 0);
    } else if (work->found & DOS_RENAME_TARGET_FOUND) {
        dos_status(unit, model, DOS_STATUS_FILE_EXISTS, 0, 0);
    } else {
        work->commit = true;
        return;
    }
    rename_finish(unit);
}

// Retire SCRATCH's reserved pages and scheduled work without replacing status.
static void scratch_finish(dos_unit_t* const unit) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tst4
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tst4
    //
    // FREICH releases native internal channels. This host helper has no
    // direct ROM entry: the cooperative scratch job owns two page reservations
    // rather than published internal channels, and must leave peer pages alone.
    for (unsigned int buffer = 0; buffer < count_of(unit->scratch.buffers); ++buffer) {
        unit->buffer_use &= (uint16_t)~(1u << unit->scratch.buffers[buffer]);
    }

    // Cleanup is shared by successful and failed jobs, without a new status.
    unit->scratch.pending = false;
    unit->command = DOS_COMMAND_IDLE;
}

// TSTCHN protects an entry by drive and directory coordinates, not its name.
static bool scratch_active(const dos_unit_t* const unit, const dos_media_ref_t reference, const uint8_t track,
                           const uint8_t sector, const uint8_t entry) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tstflg
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tstflg
    //
    // TSTCHN compares drive and packed DIRENT (4040), or DSEC/DIND (DOS 2.7),
    // returning carry clear for an active entry. C returns true for that case.
    // Track and host media generation additionally qualify the stored location.
    for (unsigned int index = 0; index < DOS_FILE_CHANNEL_COUNT; ++index) {
        const dos_channel_t* const channel = &unit->channels[index];
        if (!channel->allocated ||
            (channel->file_type != DISKIMAGE_FTYPE_REL && channel->directory != DOS_DIRECTORY_NONE)) {
            continue;
        }
        if (channel->media.identity == reference.identity && channel->media.slot == reference.slot &&
            channel->directory_track == track && channel->directory_sector == sector &&
            channel->directory_entry == entry) {
            return true;
        }
    }

    // No allocated owner matches: the caller may continue its scratch checks.
    return false;
}

// SCRTCH/FFRE remove one entry, then DELFIL/FRETS release its chains before resuming.
static void scratch_work(dos_unit_t* const unit, dos_media_bank_t* const media) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/scrtch
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/scrtch
    // Lookup re-entry rereads the directory after DELFIL reuses its buffers.
    dos_scratch_work_t* const work = &unit->scratch;
    const dos_media_ref_t reference = work->media[work->drive];
    const dos_model_t model = media->units[reference.unit].model;
    const unsigned int limit = media->units[reference.unit].slots[reference.slot].io.image.size / DISKIMAGE_SECTOR_SIZE;
    unit->selected_drive = work->drive;
    auto_initialize(unit, work->drive);
    uint8_t* const bytes = unit->buffers[work->buffers[0]].bytes;
    if (work->phase == DOS_SCRATCH_CHAIN) {
        unsigned int sectors;
        // FRETS precedes the read, so a failed read may leave a dirty BAM.
        if (work->chain_visited++ >= limit) {
            dos_status(unit, model, DOS_STATUS_DIRECTORY_ERROR, work->chain_track, work->chain_sector);
        } else if (!diskimage_track_sectors(media->units[reference.unit].slots[reference.slot].io.image.type,
                                            work->chain_track, &sectors) ||
                   work->chain_sector >= sectors) {
            // Both SETJOB paths report BADTS (66) before unchecked BAM indexing.
            dos_status(unit, model, DOS_STATUS_ILLEGAL_TRACK_SECTOR, work->chain_track, work->chain_sector);
        } else if (mark_sector(unit, media, reference, work->chain_track, work->chain_sector, true)) {
            if (storage_error(unit, media, reference,
                              read_sector(unit, media, reference, work->chain_track, work->chain_sector, bytes), false,
                              work->chain_track, work->chain_sector)) {
                work->chain_track = bytes[0];
                work->chain_sector = bytes[1];
                if (work->chain_track == 0) {
                    work->phase = DOS_SCRATCH_BAM;
                }
                return;
            }
        } else if (unit->status_code == DOS_STATUS_OK) {
            dos_status(unit, model, DOS_STATUS_READ_ERROR, work->chain_track, work->chain_sector);
        }
        scratch_finish(unit);
        return;
    }
    if (work->phase == DOS_SCRATCH_BAM) {
        if (!flush_bam(unit, media, &unit->bam[work->drive])) {
            scratch_finish(unit);
            return;
        }
        if (work->data_pending) {
            work->chain_track = work->next_chain_track;
            work->chain_sector = work->next_chain_sector;
            work->next_chain_track = 0;
            work->data_pending = false;
            work->chain_visited = 0;
            work->phase = DOS_SCRATCH_CHAIN;
        } else {
            ++work->count;
            work->phase = DOS_SCRATCH_SEARCH;
        }
        return;
    }
    const bool all_found = work->patterns == 0 && work->matched == (1u << work->names) - 1u;
    if (work->track == 0 || all_found) {
        if (!all_found && work->scans != 0 && work->media[work->drive ^ 1u].identity != 0) {
            --work->scans;
            work->drive ^= 1u;
            work->track = directory_track(model);
            work->sector = DOS_DIRECTORY_FIRST_SECTOR;
            work->entry = 0;
            work->visited = 0;
            return;
        }
        if (storage_error(unit, media, reference, dos_media_flush_unit(media, reference.unit), true, 0, 0)) {
            dos_status(unit, model, DOS_STATUS_FILES_SCRATCHED, work->count, 0);
            unit->last_drive = unit->selected_drive;
        }
        scratch_finish(unit);
        return;
    }
    if (work->entry == 0 && work->visited++ >= limit) {
        dos_status(unit, model, DOS_STATUS_DIRECTORY_ERROR, work->track, work->sector);
        scratch_finish(unit);
        return;
    }
    if (!storage_error(unit, media, reference, read_sector(unit, media, reference, work->track, work->sector, bytes),
                       false, work->track, work->sector)) {
        scratch_finish(unit);
        return;
    }
    for (; work->entry < DISKIMAGE_SECTOR_SIZE / DISKIMAGE_DIRECTORY_ENTRY_SIZE; ++work->entry) {
        const unsigned int offset = work->entry * DISKIMAGE_DIRECTORY_ENTRY_SIZE;
        uint8_t* const entry = bytes + offset;
        const uint8_t type = entry[DOS_DIRECTORY_TYPE_OFFSET];
        if (type == 0) {
            continue;
        }
        bool matched = false;
        // COMPAR considers later patterns first and resolves exact names once,
        // even when TSTCHN, the lock bit, or a type restriction then skips them.
        for (unsigned int pattern = work->names; pattern-- != 0;) {
            const uint8_t bit = 1u << pattern;
            if ((work->matched & bit) && !(work->patterns & bit)) {
                continue;
            }
            if (work->drives[pattern] != work->drive && (!(work->defaults & bit) || work->scans == 2)) {
                continue;
            }
            uint8_t name[DISKIMAGE_FILENAME_SIZE];
            const unsigned int name_length = command_name(work->command, work->length, work->starts[pattern], name);
            if (name_matches(name, name_length, entry + DOS_DIRECTORY_NAME_OFFSET)) {
                work->matched |= bit;
                matched = true;
                break;
            }
        }
        if (!matched || (work->type != 0 && work->type != (type & DOS_FILE_TYPE_MASK)) ||
            (type & DOS_FILE_LOCKED_MASK) || scratch_active(unit, reference, work->track, work->sector, offset)) {
            continue;
        }
        // SC15/DELDIR persists the zeroed type byte before DELFIL frees blocks
        // (deletions are nontransactional if a later link read or flush fails).
        entry[DOS_DIRECTORY_TYPE_OFFSET] = 0;
        if (!write_sector(unit, media, reference, work->track, work->sector, bytes)) {
            scratch_finish(unit);
            return;
        }

        // Release any side chain (including an 8250 super-side root linked into
        // side sectors by NEWSS:NS20) and flush its BAM before SC17 visits a
        // closed file's data chain. Unclosed entries skip data-chain release,
        // and SC20's eight-bit file count wraps modulo 256.
        const bool closed = (type & DOS_FILE_CLOSED_MASK) != 0;
        const uint8_t data_track =
            closed ? entry[DOS_DIRECTORY_TRACK_OFFSET] & (model == DOS_MODEL_4040 ? 0x7fu : 0xffu) : 0;
        const bool has_side = entry[DOS_DIRECTORY_SIDE_TRACK] != 0;
        work->chain_track = has_side ? entry[DOS_DIRECTORY_SIDE_TRACK] : data_track;
        work->chain_sector = has_side ? entry[DOS_DIRECTORY_SIDE_SECTOR] : entry[DOS_DIRECTORY_SECTOR_OFFSET];
        work->next_chain_track = has_side ? data_track : 0;
        work->next_chain_sector = entry[DOS_DIRECTORY_SECTOR_OFFSET];
        work->data_pending = has_side && closed;
        work->chain_visited = 0;
        work->phase = (has_side || closed) ? DOS_SCRATCH_CHAIN : DOS_SCRATCH_SEARCH;
        ++work->entry;
        if (!has_side && !closed) {
            ++work->count;
        }
        return;
    }
    work->track = bytes[0];
    work->sector = bytes[1];
    work->entry = 0;
}

// Advance scheduled initialization, abandoning each selected disk's channels
// without CLOSE and reloading metadata through the captured media references.
static void initialize_work(dos_unit_t* const unit, dos_media_bank_t* const media) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tst2
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tst2
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tst3
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tst3
    //
    // INITDR calls CLDCHN/FRECHN, not writable CLOSE. 4040 then reads its
    // single BAM, while DOS 2.7 reads the directory header and NF05/NF10
    // sums free counts through SETMAP. The scheduler normally yields between
    // reads. Initial LOAD "*" drains one-drive initialization here so media
    // errors still precede suffix parsing. Neither path emulates physical
    // seek/trial jobs or controller disk-ID state.
    dos_initialize_work_t* const work = &unit->initialize;

    // The caller supplies the slot mask and first-drive order. Finish that
    // disk before its peer, retaining progress across scheduler calls.
    const uint8_t drive = (work->slots & (1u << work->first_drive)) ? work->first_drive : work->first_drive ^ 1u;
    const dos_media_ref_t reference = work->media[drive];
    const dos_model_t model = media->units[reference.unit].model;
    dos_bam_t* const bam = &unit->bam[drive];
    unit->selected_drive = drive;
    if (!work->started) {
        // CLDCHN tests the active page's LSTJOB drive bit and leaves peer
        // channels intact. Abandoned writers do not run CLOSE.
        free_drive_channels(unit, drive);
        // Discard dirty cached allocation state instead of persisting it.
        // The free-block total stays invalid until every map range is counted.
        *bam = (dos_bam_t){0};
        unit->free_blocks[drive] = 0;
        unit->free_blocks_valid[drive] = false;
        work->started = true;
        work->next_track = 0;
    }
    if (reference.identity == 0) {
        // Retain the approved absent-image policy, not physical seek errors.
        dos_status(unit, model, DOS_STATUS_NOT_READY, 0, 0);
        work->failed = true;
        work->pending = false;
        return;
    }
    if (work->next_track == 0) {
        // Sector 0 is the BAM itself on 4040, but only the directory header on
        // 8050/8250. Do not expose that header as a resident allocation-map part.
        const uint8_t track = directory_track(model);
        if (!storage_error(unit, media, reference, read_sector(unit, media, reference, track, 0, bam->buffer.bytes),
                           false, track, 0)) {
            work->failed = true;
            work->pending = false;
            return;
        }
        if (unit->command == DOS_COMMAND_FORMAT && !unit->format.duplicate && drive == unit->format.media.slot) {
            const unsigned int header_name = model == DOS_MODEL_4040 ? DOS_HEADER_NAME_4040 : DOS_HEADER_NAME_8050;
            memcpy(unit->format.id, bam->buffer.bytes + header_name + DOS_DISK_ID_OFFSET, sizeof(unit->format.id));
        }
        bam->media = reference;
        bam->buffer.track = track;
        bam->buffer.sector = 0;
        bam->buffer.resident = model == DOS_MODEL_4040;
        work->next_track = 1;
        if (model != DOS_MODEL_4040) {
            return;
        }
    }
    const unsigned int tracks = model == DOS_MODEL_4040   ? DISKIMAGE_D64_TRACK_COUNT
                                : model == DOS_MODEL_8050 ? DISKIMAGE_D80_TRACK_COUNT
                                                          : DISKIMAGE_D82_TRACK_COUNT;
    // Sum one BAM range per pass. Loading a later linked part is bounded by
    // the model's four-part limit, never by an arbitrary directory chain.
    const uint8_t* entry = bam_entry(unit, media, reference, (uint8_t)work->next_track);
    if (entry == NULL) {
        work->failed = true;
        work->pending = false;
        return;
    }
    const unsigned int high = model == DOS_MODEL_4040 ? tracks + 1u : bam->buffer.bytes[5];
    const unsigned int stride = model == DOS_MODEL_4040 ? 4u : 5u;
    // NF10 excludes the entire directory track. C also caches this sum for
    // 4040, whose INITDR does not itself perform DOS 2.7's NF05 calculation.
    while (work->next_track < high && work->next_track <= tracks) {
        if (work->next_track != directory_track(model)) {
            unit->free_blocks[drive] += entry[0];
        }
        ++work->next_track;
        entry += stride;
    }
    if (work->next_track <= tracks) {
        return;
    }

    // Commit this disk's total only on completion. DOS 2.7 leaves its last
    // BAM part resident after the ascending SETMAP scan, as native NF10 does.
    unit->free_blocks_valid[drive] = true;
    work->slots &= (uint8_t)~(1u << drive);
    work->started = false;
    if (work->slots == 0) {
        work->pending = false;
        unit->selected_drive = work->first_drive;
        if (unit->command == DOS_COMMAND_IDLE) {
            // VALIDATE owns its eventual success/recovery status. An ordinary
            // initialization publishes OK only after all requested disks finish.
            command_end(unit, model);
        }
    }
}

// Release VALIDATE's reader and scratch reservations, then retire its scheduled work.
// Preserve the current status and leave unrelated channel allocations intact.
static void validate_finish(dos_unit_t* const unit) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/verdir
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/verdir
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/erproc
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/erproc
    //
    // MRKBAM/VMKBAM release their internal reader after a chain, and command
    // termination/error cleanup frees internal channels. This host helper has
    // no direct ROM entry: it retires the cooperative job's bounded resources
    // on either outcome without publishing a new completion status.
    dos_validate_work_t* const work = &unit->validate;

    // Release the reader's owned buffers only if allocation actually succeeded.
    if (work->reader != DOS_UNUSED && unit->channels[work->reader].allocated) {
        free_channel(unit, work->reader);
    }

    // Return only scratch pages recorded by this job, not the whole pool.
    unit->buffer_use &= (uint16_t)~work->owned;

    // Stop any delegated initialization and return command scheduling to idle.
    unit->initialize.pending = false;
    unit->command = DOS_COMMAND_IDLE;
}

// Save VALIDATE's failure and schedule reinitialization of its selected disk.
// validate_work restores the saved status only after successful recovery.
static void validate_recover(dos_unit_t* const unit, const dos_model_t model, const uint8_t track,
                             const uint8_t sector) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/erproc
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/erproc
    //
    // ERROR (4040) and JERROR/ERROR1 (DOS 2.7) special-case CMDNUM=VAL:
    // format the controller error, call INITDR, then enter CMDER3 cleanup.
    // C splits recovery across scheduler calls and also uses this path for
    // host I/O/corruption failures.
    dos_validate_work_t* const work = &unit->validate;

    // Retain the original status and supplied coordinates across INITDR work.
    work->error = unit->status_code;
    work->error_track = track;
    work->error_sector = sector;
    work->phase = DOS_VALIDATE_RECOVER;

    // Reinitialize just the failed disk using its captured media identity.
    // Keep VALIDATE's resources until validate_work observes recovery completion.
    unit->initialize = (dos_initialize_work_t){
        .first_drive = work->media.slot,
        .slots = 1u << work->media.slot,
        .pending = true,
    };
    unit->initialize.media[work->media.slot] = work->media;

    // OK is the cooperative initialization's working status, not successful
    // VALIDATE completion. A recovery failure keeps its own error instead.
    dos_status(unit, model, DOS_STATUS_OK, 0, 0);
}

// Return a track's count/bitmap record in VALIDATE's rebuilt allocation map.
// Require a valid model track and initialized, reserved map storage.
static uint8_t* validate_entry(dos_unit_t* const unit, const dos_model_t model, const uint8_t track) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tst2
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/verdir
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/frets
    //
    // 4040 FREUSE indexes four-byte track records in the drive's BAM.
    // DOS 2.7 VUSED selects a VBAMS page and MBAM computes its five-byte
    // record offset. C derives the rebuilt page directly from the track.
    if (model == DOS_MODEL_4040) {
        // The single 4040 BAM is rebuilt in its normal per-drive cache.
        return unit->bam[unit->validate.media.slot].buffer.bytes + track * 4u;
    }

    // DOS 2.7 reserves pages 0..3 for rebuilt parts, independent of the
    // ordinary one-part cache. Skip the six-byte header within each page.
    const unsigned int part = (track - 1u) / DOS_BAM_TRACKS_PER_PART;
    return unit->buffers[part].bytes + 6u + ((track - 1u) % DOS_BAM_TRACKS_PER_PART) * 5u;
}

// Mark one sector used in VALIDATE's rebuilt map and adjust its free counts.
// Accept duplicate marks on 4040, but report NO BLOCK for them on DOS 2.7.
static bool validate_used(dos_unit_t* const unit, const dos_media_bank_t* const media, const uint8_t track,
                          const uint8_t sector) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/verdir
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tst2
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/verdir
    //
    // MRKBAM calls USEDTS, whose already-used branch makes no change.
    // VMKBAM/VUSED instead enters USDERR with NOBLK for duplicate ownership.
    // A successful first claim clears the bit and decrements its track count.
    const dos_media_ref_t reference = unit->validate.media;
    const dos_model_t model = media->units[reference.unit].model;
    unsigned int sectors;
    if (!diskimage_track_sectors(media->units[reference.unit].slots[reference.slot].io.image.type, track, &sectors) ||
        sector >= sectors) {
        // TSCHK (VMKBAM / MRKBAM->OPNIRD->SETJOB) aborts via CMDER2 with 66.
        dos_status(unit, model, DOS_STATUS_ILLEGAL_TRACK_SECTOR, track, sector);
        return false;
    }
    // Inspect rebuilt state rather than mutating the persisted map's cache.
    uint8_t* const entry = validate_entry(unit, model, track);
    const uint8_t mask = 1u << (sector % 8u);
    if (!(entry[1u + sector / 8u] & mask)) {
        if (model != DOS_MODEL_4040) {
            dos_status(unit, model, DOS_STATUS_NO_BLOCK, track, sector);
            return false;
        }
        return true;
    }
    // Change counts only for a newly claimed sector. Keep directory-track
    // allocation out of the free-block total, as DOS 2.7 VUSED does.
    // C also maintains that total for 4040 instead of resumming it for NUMFRE.
    entry[1u + sector / 8u] &= (uint8_t)~mask;
    --entry[0];
    if (track != directory_track(model)) {
        --unit->free_blocks[reference.slot];
    }
    return true;
}

// Run one cooperative VALIDATE step, rebuilding maps from closed file chains.
// Directory deletions and completed map writes are not rolled back on failure.
static void validate_work(dos_unit_t* const unit, dos_media_bank_t* const media) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/verdir
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/verdir
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/map
    //
    // VALDAT initializes, builds free maps, scans entries at VD25/VD15, then
    // marks the directory chain at VD10 before MO10 (4040) or WTMAPS (DOS 2.7).
    // C splits this synchronous command into bounded scheduler steps, retaining
    // one reader across chains instead of opening/releasing it for each chain.
    dos_validate_work_t* const work = &unit->validate;
    const dos_media_ref_t reference = work->media;
    const dos_model_t model = media->units[reference.unit].model;
    const diskimage_t* const image = &media->units[reference.unit].slots[reference.slot].io.image;
    const unsigned int tracks = model == DOS_MODEL_4040   ? DISKIMAGE_D64_TRACK_COUNT
                                : model == DOS_MODEL_8050 ? DISKIMAGE_D80_TRACK_COUNT
                                                          : DISKIMAGE_D82_TRACK_COUNT;
    dos_bam_t* const bam = &unit->bam[reference.slot];
    unit->selected_drive = reference.slot;

    // Host identity guard: never continue an old traversal on replacement media.
    // Initialization/recovery perform their own captured-reference checks.
    dos_media_ref_t current = {0};
    if (work->phase != DOS_VALIDATE_INITIALIZE && work->phase != DOS_VALIDATE_RECOVER &&
        (dos_media_reference(media, reference.unit, reference.slot, &current) != DOS_MEDIA_OK ||
         current.identity != reference.identity)) {
        dos_status(unit, model, DOS_STATUS_READ_ERROR, 0, 0);
        if (bam->media.identity == reference.identity) {
            *bam = (dos_bam_t){0};
        }
        unit->free_blocks_valid[reference.slot] = false;
        validate_finish(unit);
        return;
    }
    if (work->phase == DOS_VALIDATE_INITIALIZE || work->phase == DOS_VALIDATE_RECOVER) {
        // Delegate INITDR until complete. A recovery failure keeps its new
        // status, while successful recovery restores the saved VALIDATE error.
        initialize_work(unit, media);
        if (unit->initialize.pending) {
            return;
        }
        if (unit->initialize.failed) {
            validate_finish(unit);
            return;
        }
        if (work->phase == DOS_VALIDATE_RECOVER) {
            dos_status(unit, model, (dos_status_code_t)work->error, work->error_track, work->error_sector);
            validate_finish(unit);
            return;
        }
        // 4040 NEWMAP reuses its BAM cache. DOS 2.7 VSETB/NEWMPV builds
        // two (8050) or four (8250) scratch pages in the fixed VBAMS region.
        work->parts = model == DOS_MODEL_4040 ? 1 : (tracks + DOS_BAM_TRACKS_PER_PART - 1u) / DOS_BAM_TRACKS_PER_PART;
        if (model != DOS_MODEL_4040) {
            for (unsigned int part = 0; part < work->parts; ++part) {
                const uint16_t bit = 1u << part;
                if (unit->buffer_use & bit) {
                    // Native VBAMS uses fixed pages 0..3 without protecting peers.
                    // Do not overwrite a live peer under the host's bounded resource policy.
                    dos_status(unit, model, DOS_STATUS_NO_CHANNEL, 0, 0);
                    validate_finish(unit);
                    return;
                }
                unit->buffer_use |= bit;
                work->owned |= bit;
                unit->buffers[part].resident = false;
            }
        }
        // Keep directory bytes separate from chain reads so yielding during
        // MRKBAM/VMKBAM traversal does not lose the next entry's scan position.
        work->reader = allocate_channel(unit, reference, DOS_INTERNAL_READ_SECONDARY, 2);
        if (work->reader == DOS_UNUSED) {
            dos_status(unit, model, DOS_STATUS_NO_CHANNEL, 0, 0);
            validate_finish(unit);
            return;
        }
        unit->channels[work->reader].ready = false;
        unit->free_blocks[reference.slot] = 0;
        unit->free_blocks_valid[reference.slot] = true;
        work->phase = DOS_VALIDATE_MAP;
        return;
    }
    if (work->phase == DOS_VALIDATE_MAP) {
        // NEWMAP preserves the 4040 disk header, replacing its link and records.
        // DOS 2.7 NEWMPV/BAMOUT builds cleared pages with next-map/directory
        // links, version 'C', and a half-open track range in header bytes 4/5.
        uint8_t* const bytes = model == DOS_MODEL_4040 ? bam->buffer.bytes : unit->buffers[work->part].bytes;
        const unsigned int low = model == DOS_MODEL_4040 ? 1 : work->part * DOS_BAM_TRACKS_PER_PART + 1u;
        const unsigned int high =
            model == DOS_MODEL_4040 ? tracks + 1u : MIN(low + DOS_BAM_TRACKS_PER_PART, tracks + 1u);
        if (model == DOS_MODEL_4040) {
            bytes[0] = DOS_DIRECTORY_TRACK_4040;
            bytes[1] = DOS_DIRECTORY_FIRST_SECTOR;
            bam->dirty = true;
        } else {
            memset(bytes, 0, DISKIMAGE_SECTOR_SIZE);
            bytes[0] = work->part + 1u < work->parts ? DOS_BAM_TRACK_8050 : DOS_DIRECTORY_TRACK_8050;
            bytes[1] = work->part + 1u < work->parts ? (work->part + 1u) * DOS_BAM_PART_INTERLEAVE
                                                     : DOS_DIRECTORY_FIRST_SECTOR;
            bytes[2] = 'C';
            bytes[4] = low;
            bytes[5] = high;
        }
        // Start every legal sector free. Traversal clears ownership bits later.
        // Count only non-directory tracks, as DOS 2.7's NDBL/NDBH accounting does.
        for (unsigned int track = low; track < high; ++track) {
            unsigned int sectors;
            vet(diskimage_track_sectors(image->type, track, &sectors), "invalid validate track %u", track);
            uint8_t* const entry = validate_entry(unit, model, track);
            memset(entry, 0, model == DOS_MODEL_4040 ? 4u : 5u);
            entry[0] = sectors;
            for (unsigned int sector = 0; sector < sectors; ++sector) {
                entry[1u + sector / 8u] |= (uint8_t)(1u << (sector % 8u));
            }
            if (track != directory_track(model)) {
                unit->free_blocks[reference.slot] += sectors;
            }
        }
        if (++work->part == work->parts) {
            work->part = 0;
            work->track = directory_track(model);
            work->sector = DOS_DIRECTORY_FIRST_SECTOR;
            work->phase = DOS_VALIDATE_SEARCH;
        }
        return;
    }
    dos_channel_t* const reader = &unit->channels[work->reader];
    uint8_t* const bytes = unit->buffers[reader->buffers[work->phase == DOS_VALIDATE_CHAIN ? 1 : 0]].bytes;
    if (work->phase == DOS_VALIDATE_SEARCH) {
        if (work->track == 0) {
            // VD10 starts at directory-track sector 0, following header/BAM
            // links through the directory sectors, not just marking file data.
            work->chain_track = directory_track(model);
            work->chain_sector = 0;
            work->chain_visited = 0;
            work->directory_chain = true;
            work->phase = DOS_VALIDATE_CHAIN;
            return;
        }
        if (work->entry == 0) {
            // Bound corrupt linked directories by image capacity (host policy),
            // rather than allowing a cycle to monopolize the cooperative job.
            if (++work->visited > image->size / DISKIMAGE_SECTOR_SIZE) {
                dos_status(unit, model, DOS_STATUS_READ_ERROR, work->track, work->sector);
                validate_recover(unit, model, work->track, work->sector);
                return;
            }
            if (!storage_error(unit, media, reference,
                               read_sector(unit, media, reference, work->track, work->sector, bytes), false,
                               work->track, work->sector)) {
                validate_recover(unit, model, work->track, work->sector);
                return;
            }
        }
        if (work->entry == DISKIMAGE_SECTOR_SIZE / DISKIMAGE_DIRECTORY_ENTRY_SIZE) {
            work->track = bytes[0];
            work->sector = bytes[1];
            work->entry = 0;
            return;
        }
        // SRCHST/SRRE skip deleted entries. VD25 tests only the closed bit:
        // locked closed files survive, and their directory counts stay intact.
        uint8_t* const entry = bytes + work->entry++ * DISKIMAGE_DIRECTORY_ENTRY_SIZE;
        if (entry[DOS_DIRECTORY_TYPE_OFFSET] == 0) {
            return;
        }
        if (!(entry[DOS_DIRECTORY_TYPE_OFFSET] & DOS_FILE_CLOSED_MASK)) {
            // DELDIR removes a splat even when locked. Persist the type-byte
            // deletion now without traversing or modifying its abandoned data.
            entry[DOS_DIRECTORY_TYPE_OFFSET] = 0;
            if (!write_sector(unit, media, reference, work->track, work->sector, bytes)) {
                validate_recover(unit, model, work->track, work->sector);
            }
            return;
        }
        work->chain_track = entry[DOS_DIRECTORY_TRACK_OFFSET];
        work->chain_sector = entry[DOS_DIRECTORY_SECTOR_OFFSET];
        if (entry[DOS_DIRECTORY_SIDE_TRACK] != 0) {
            // VD15 saves the data start and marks a nonzero side chain first.
            // VD17 unconditionally pops and validates the data start afterwards.
            work->data_pending = true;
            work->next_track = work->chain_track;
            work->next_sector = work->chain_sector;
            work->chain_track = entry[DOS_DIRECTORY_SIDE_TRACK];
            work->chain_sector = entry[DOS_DIRECTORY_SIDE_SECTOR];
        }
        work->chain_visited = 0;
        work->phase = DOS_VALIDATE_CHAIN;
        return;
    }
    if (work->phase == DOS_VALIDATE_CHAIN) {
        const uint8_t track = work->chain_track, sector = work->chain_sector;
        // Apply the same host cycle bound to data, side, and directory chains.
        if (++work->chain_visited > image->size / DISKIMAGE_SECTOR_SIZE) {
            dos_status(unit, model, DOS_STATUS_READ_ERROR, track, sector);
            validate_recover(unit, model, track, sector);
            return;
        }
        // MRKBAM/VMKBAM mark the current sector before reading its link.
        // validate_used preserves 4040 duplicate tolerance versus DOS 2.7 VUSED.
        if (!validate_used(unit, media, track, sector)) {
            // BADTS (66) and NOBLK (65) enter CMDER2 directly, not ERROR/INITDR.
            validate_finish(unit);
            return;
        }
        if (!storage_error(unit, media, reference, read_sector(unit, media, reference, track, sector, bytes), false,
                           track, sector)) {
            validate_recover(unit, model, track, sector);
            return;
        }
        work->chain_track = bytes[0];
        work->chain_sector = bytes[1];
        if (work->chain_track == 0) {
            // A zero track terminates the chain. Resume saved data after a
            // side chain, otherwise scan more entries or publish the final maps.
            if (work->data_pending) {
                work->data_pending = false;
                work->chain_track = work->next_track;
                work->chain_sector = work->next_sector;
                work->next_track = 0;
                work->chain_visited = 0;
            } else {
                work->phase = work->directory_chain ? DOS_VALIDATE_WRITE : DOS_VALIDATE_SEARCH;
            }
        }
        return;
    }
    vet(work->phase == DOS_VALIDATE_WRITE, "invalid validate phase %u", work->phase);
    // MO10/WTMAPS publish only after traversal succeeds. Write one part per
    // step, without making this sequence atomic or refreshing DOS 2.7's cache.
    if (work->part < work->parts) {
        const uint8_t track = model == DOS_MODEL_4040 ? directory_track(model) : DOS_BAM_TRACK_8050;
        const uint8_t sector = work->part * DOS_BAM_PART_INTERLEAVE;
        const uint8_t* const map = model == DOS_MODEL_4040 ? bam->buffer.bytes : unit->buffers[work->part].bytes;
        if (!write_sector(unit, media, reference, track, sector, map)) {
            validate_recover(unit, model, track, sector);
            return;
        }
        ++work->part;
        if (model == DOS_MODEL_4040) {
            bam->dirty = false;
        }
        return;
    }
    // Host flush is a separate failure boundary after all map writes. Recovery
    // reloads persisted metadata, not an undo image of deletions or earlier parts.
    if (!storage_error(unit, media, reference, dos_media_flush_unit(media, reference.unit), true, 0, 0)) {
        validate_recover(unit, model, 0, 0);
        return;
    }
    // Release cooperative resources before VALDAT's successful ENDCMD status.
    validate_finish(unit);
    command_end(unit, model);
}

// Allocate the lowest logical index and GETRCH's requested number of data buffers.
static uint8_t allocate_channel(dos_unit_t* const unit, const dos_media_ref_t reference, const uint8_t secondary,
                                const unsigned int buffers) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tst3
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tst3
    //
    // GETRCH/FNDLNX select a logical index before GETBUF claims buffers.
    // Exclude the directory's internal logical reservation from that scan.
    uint8_t channel = 0;
    while (channel < DOS_FILE_CHANNEL_COUNT &&
           (unit->channels[channel].allocated || unit->directory_internal == channel + 1u)) {
        ++channel;
    }
    if (channel == DOS_FILE_CHANNEL_COUNT) {
        return DOS_UNUSED;
    }
    // Roll back a partial claim without publishing an allocated channel.
    uint8_t claimed[DOS_CHANNEL_BUFFER_COUNT] = {DOS_UNUSED, DOS_UNUSED, DOS_UNUSED};
    vet(buffers <= count_of(claimed), "invalid native channel buffer count");
    for (unsigned int index = 0; index < buffers; ++index) {
        claimed[index] = get_buffer(unit);
        if (claimed[index] == DOS_UNUSED) {
            for (unsigned int prior = 0; prior < index; ++prior) {
                unit->buffer_use &= (uint16_t)~(1u << claimed[prior]);
            }
            return DOS_UNUSED;
        }
    }
    // Publish ownership together. Callers specialize read/write readiness
    // and payload position once the initial sector has been prepared.
    unit->channels[channel] = (dos_channel_t){
        .media = reference,
        .buffers = {claimed[0], claimed[1], claimed[2]},
        .secondary = secondary,
        .allocated = true,
        .ready = true,
        .traversed = 1,
    };
    for (unsigned int index = 0; index < buffers; ++index) {
        const uint16_t bit = 1u << unit->channels[channel].buffers[index];
        if (reference.slot != 0) {
            unit->buffer_drives |= bit;
        } else {
            unit->buffer_drives &= (uint16_t)~bit;
        }
    }
    return channel;
}

// Reserve native REL data/data/side ownership before any record is published.
uint8_t dos_rel_channel_claim(dos_unit_t* const unit, const dos_media_ref_t reference, const uint8_t secondary) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/opchnl
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/opchnl
    //
    // OPNRCH obtains two GETRCH pages, then a third GETBUF page for SS.
    // GBERR/RELBUF return partial claims on exhaustion. This host claim
    // retains the existing no-publication-before-success allocation policy.
    vet(dos_find_channel(unit, secondary) == DOS_UNUSED, "REL claim requires an unowned secondary");
    const uint8_t channel = allocate_channel(unit, reference, secondary, DOS_CHANNEL_BUFFER_COUNT);
    if (channel != DOS_UNUSED) {
        dos_channel_t* const state = &unit->channels[channel];
        state->file_type = DISKIMAGE_FTYPE_REL;
        state->ready = false;
        state->rel = (dos_rel_reader_t){0};
    }
    return channel;
}

// Start OPNRCH's initial data window without consulting the side-sector index.
void dos_rel_channel_prepare_open(dos_unit_t* const unit, const uint8_t channel, const dos_model_t model,
                                  const uint8_t root_track, const uint8_t root_sector, const uint8_t data_track,
                                  const uint8_t data_sector, const uint8_t size) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/opchnl
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/opchnl
    //
    // OPNRCH runs STRDBL before obtaining SS. OR21 captures the 8250 super
    // coordinates without reading that index. OROW then enters RD40 from NR=2.
    // No direct ROM entry for this host initializer: retain those jobs in the
    // already-claimed channel, not in another page or the command-work union.
    vet(channel < DOS_FILE_CHANNEL_COUNT && unit->channels[channel].allocated &&
            unit->channels[channel].file_type == DISKIMAGE_FTYPE_REL,
        "REL OPEN preparation requires an owned channel");
    dos_channel_t* const state = &unit->channels[channel];
    vet(state->access == DOS_ACCESS_READ && state->rel.record.result == DOS_REL_RECORD_IDLE,
        "REL OPEN preparation requires a fresh claim");
    vet(size != 0, "REL OPEN record size must be nonzero");
    state->ready = false;
    state->failed = false;
    state->rel_model = (uint8_t)model;
    state->rel_group = DOS_REL_GROUP_NONE;
    state->rel_root_track = root_track;
    state->rel_root_sector = root_sector;
    state->rel.record = (dos_rel_record_t){
        .lookup =
            {
                .media = state->media,
                .address = dos_rel_address(model, 1, size, 0),
                .result = DOS_REL_LOOKUP_FOUND,
                .track = data_track,
                .sector = data_sector,
                .super = model == DOS_MODEL_8250,
            },
        .result = DOS_REL_RECORD_PENDING,
        .phase = DOS_REL_RECORD_OPEN_DATA,
        .size = size,
        .next = DISKIMAGE_SECTOR_LINK_SIZE,
    };
}

// Retain OW20's initial data allocation while scheduling side/super/data jobs.
void dos_rel_channel_create(dos_unit_t* const unit, const uint8_t channel, const dos_model_t model,
                            const uint8_t data_track, const uint8_t data_sector, const uint8_t size) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/opchnl
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/opchnl
    //
    // OPNWCH/OW20 seeds a side page after the first data allocation. This
    // host initializer has no direct ROM entry and performs no sector I/O.
    // Preserve size zero for the worker's bounded native NULBUF loop.
    vet(channel < DOS_FILE_CHANNEL_COUNT && unit->channels[channel].allocated &&
            unit->channels[channel].file_type == DISKIMAGE_FTYPE_REL,
        "REL creation requires an owned channel");
    dos_channel_t* const state = &unit->channels[channel];
    vet(state->access == DOS_ACCESS_READ && state->rel.record.result == DOS_REL_RECORD_IDLE,
        "REL creation requires a fresh claim");
    vet(data_track != 0, "REL creation requires allocated data");
    state->ready = false;
    state->failed = false;
    state->rel_model = (uint8_t)model;
    state->rel_group = DOS_REL_GROUP_NONE;
    state->rel.record = (dos_rel_record_t){
        .lookup = {.media = state->media},
        .result = DOS_REL_RECORD_PENDING,
        .phase = DOS_REL_RECORD_CREATE_SIDE,
        .size = size,
    };
    dos_buffer_t* const data = &unit->buffers[state->buffers[0]];
    data->track = data_track;
    data->sector = data_sector;
    memset(unit->buffers[state->buffers[2]].bytes, 0, DISKIMAGE_SECTOR_SIZE);
}

// Resume only the failed, retained creation phase, not its earlier allocations.
bool dos_rel_channel_retry_create(dos_unit_t* const unit, const uint8_t channel) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/opchnl
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/opchnl
    //
    // No direct ROM entry: explicitly rearm a failed host OPNWCH continuation.
    // Retain already-allocated pages and the exact side/super/data phase.
    vet(channel < DOS_FILE_CHANNEL_COUNT && unit->channels[channel].allocated &&
            unit->channels[channel].file_type == DISKIMAGE_FTYPE_REL,
        "REL creation retry requires an owned channel");
    dos_channel_t* const state = &unit->channels[channel];
    if (!state->failed || !rel_create_pending(state) || state->rel.record.result != DOS_REL_RECORD_PENDING) {
        return false;
    }
    state->failed = false;
    return true;
}

// Enter WR60's ADDREL boundary without accepting or buffering its input byte.
bool dos_rel_channel_grow(dos_unit_t* const unit, const uint8_t channel) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/rel2
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/rel2
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/addrel
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/addrel
    //
    // WRTREL:WR60 preserves DATA around ADDREL, which starts with SSEND.
    // The host queues that boundary without storing a byte or allocating yet.
    // Existing dirty bits and DYFILE history survive the role transition.
    vet(channel < DOS_FILE_CHANNEL_COUNT && unit->channels[channel].allocated &&
            unit->channels[channel].file_type == DISKIMAGE_FTYPE_REL,
        "REL growth requires an owned channel");
    dos_channel_t* const state = &unit->channels[channel];
    if (state->failed || rel_owned_job_pending(state) || state->rel.record.result != DOS_REL_RECORD_MISSING ||
        (state->access != DOS_ACCESS_READ && state->access != DOS_ACCESS_MODIFY) ||
        (state->rel_write & (DOS_REL_WRITE_PADDING | DOS_REL_WRITE_READBACK | DOS_REL_WRITE_EOI))) {
        return false;
    }
    state->ready = false;
    state->access = DOS_ACCESS_MODIFY;
    state->rel_write &= DOS_REL_DIRTY_FIRST | DOS_REL_DIRTY_FOLLOWING | DOS_REL_WRITE_MODIFIED;
    state->closing = DOS_GROW_REL_END;
    state->rel.record.result = DOS_REL_RECORD_PENDING;
    state->rel.record.phase = DOS_REL_RECORD_POSITION_END;
    return true;
}

// Retry only a retained ADDREL job, preserving its allocations and role swaps.
bool dos_rel_channel_retry_grow(dos_unit_t* const unit, const uint8_t channel) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/addrel
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/addrel
    //
    // No direct ROM entry: resume a retained host ADDREL failure. A failed
    // awaited page needs an explicit refill, not repeated allocation or a
    // second descriptor swap. Terminal cursor failures cannot be rearmed here.
    vet(channel < DOS_FILE_CHANNEL_COUNT && unit->channels[channel].allocated &&
            unit->channels[channel].file_type == DISKIMAGE_FTYPE_REL,
        "REL growth retry requires an owned channel");
    dos_channel_t* const state = &unit->channels[channel];
    if (!state->failed || !rel_growth_pending(state) || state->rel.record.result == DOS_REL_RECORD_FAILED ||
        state->rel.record.result == DOS_REL_RECORD_NO_INDEX) {
        return false;
    }
    if (state->closing == DOS_GROW_REL_POSITION_END || state->closing == DOS_GROW_REL_POSITION) {
        if (state->rel.record.phase == DOS_REL_RECORD_POSITION_OTHER) {
            state->rel.record.phase = DOS_REL_RECORD_POSITION_WAIT_OTHER;
        } else if (state->rel.record.phase == DOS_REL_RECORD_POSITION_COLD) {
            state->rel.record.phase = DOS_REL_RECORD_POSITION_WAIT_COLD;
        }
    } else if (state->closing == DOS_GROW_REL_NEXT_WAIT) {
        state->closing = DOS_GROW_REL_NEXT_REFILL;
    } else if (state->closing == DOS_GROW_REL_LAST_WAIT) {
        state->closing = DOS_GROW_REL_LAST_REFILL;
    } else if (state->closing == DOS_GROW_REL_SIDE_SCRUB &&
               unit->buffers[state->buffers[state->rel.record.active]].failed) {
        state->closing = DOS_GROW_REL_SIDE_REFILL;
    } else if (state->closing == DOS_GROW_REL_REPOSITION &&
               unit->buffers[state->buffers[state->rel.record.active]].failed) {
        state->closing = DOS_GROW_REL_REPOSITION_REFILL;
    }
    state->failed = false;
    return true;
}

// Begin a clean positioned read after the owner has retired old FIFO copies.
void dos_rel_channel_prepare(dos_unit_t* const unit, const uint8_t channel, const dos_model_t model,
                             const uint8_t track, const uint8_t sector, const uint16_t number, const uint8_t size,
                             const uint8_t position) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/record
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/record
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/rel4
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/rel4
    //
    // POSITN and SETLST prepare a byte window before GET. No direct ROM entry
    // for this cold host restart: deliberately exclude POSBUF's resident/dirty
    // reuse, and require the owner to have retired FIFO copies and write jobs.
    vet(channel < DOS_FILE_CHANNEL_COUNT && unit->channels[channel].allocated &&
            unit->channels[channel].file_type == DISKIMAGE_FTYPE_REL,
        "REL preparation requires an owned channel");
    dos_channel_t* const state = &unit->channels[channel];
    vet(state->access == DOS_ACCESS_READ && !rel_owned_job_pending(state) &&
            !(unit->command == DOS_COMMAND_RECORD && unit->record_channel == channel) &&
            state->rel.input_phase == DOS_REL_INPUT_IDLE,
        "clean REL preparation cannot abandon owned writes");
    state->ready = false;
    state->failed = false;
    state->rel_model = (uint8_t)model;
    state->rel_group = DOS_REL_GROUP_NONE;
    state->rel_root_track = track;
    state->rel_root_sector = sector;
    for (unsigned int page = 0; page < 2u; ++page) {
        dos_buffer_t* const buffer = &unit->buffers[state->buffers[page]];
        buffer->resident = false;
        buffer->failed = false;
    }
    dos_rel_reader_start(&state->rel, model, state->media, track, sector, number, size, position);
}

// Capture RECORD's request without discarding its current data or side window.
static bool rel_position_start(dos_unit_t* const unit, const uint8_t channel, const uint16_t number,
                               const uint8_t position) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/record
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/record
    //
    // RECORD:R20/R30/R40 clears flags, stores raw RECL/RECH and calls FNDREL.
    // No direct ROM entry for this host initializer. Defer SSPOS/POSBUF while
    // retaining pages, dirty state and media identity for subsequent jobs.
    vet(channel < DOS_FILE_CHANNEL_COUNT && unit->channels[channel].allocated &&
            unit->channels[channel].file_type == DISKIMAGE_FTYPE_REL,
        "REL positioning requires an owned channel");
    dos_channel_t* const state = &unit->channels[channel];
    dos_rel_record_t* const record = &state->rel.record;
    clear_rel_preflight(state);
    if (state->failed || rel_owned_job_pending(state) || state->rel.input_phase != DOS_REL_INPUT_IDLE ||
        (state->access != DOS_ACCESS_READ && state->access != DOS_ACCESS_MODIFY) ||
        (state->rel_write & (DOS_REL_WRITE_PADDING | DOS_REL_WRITE_READBACK | DOS_REL_WRITE_EOI)) ||
        (record->result != DOS_REL_RECORD_READY && record->result != DOS_REL_RECORD_WRITING &&
         record->result != DOS_REL_RECORD_FULL && record->result != DOS_REL_RECORD_MISSING)) {
        return false;
    }
    vet(record->size != 0, "REL positioning requires a record size");
    const dos_rel_address_t address = dos_rel_address(state->rel_model, number, record->size, position);
    record->lookup = (dos_rel_lookup_t){
        .media = state->media,
        .address = address,
        .result = DOS_REL_LOOKUP_PENDING,
        .super = state->rel_model == DOS_MODEL_8250,
    };
    record->position = address.overflow || position == 0 ? 0 : position - 1u;
    record->result = DOS_REL_RECORD_PENDING;
    record->phase = DOS_REL_RECORD_POSITION_INDEX;
    state->rel.number = number;
    state->rel.no_record = false;
    if (state->rel_model == DOS_MODEL_4040) {
        state->rel.get_active = false;
    }
    if (state->access == DOS_ACCESS_MODIFY) {
        state->rel_write |= DOS_REL_WRITE_FINISHED;
    }
    state->ready = false;
    return true;
}

// Begin the native data-window part of RECORD after a successful side lookup.
bool dos_rel_channel_position_buffer(dos_unit_t* const unit, const uint8_t channel, const uint16_t number,
                                     const uint8_t position, const uint8_t track, const uint8_t sector) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/record
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/record
    //
    // No direct ROM entry: join POSITN/POSBUF after the caller has resolved
    // SSPOS. Supplied coordinates select data, not a side-page root.
    vet(track != 0, "REL positioning requires a selected data pointer");
    if (!rel_position_start(unit, channel, number, position)) {
        return false;
    }
    dos_rel_record_t* const record = &unit->channels[channel].rel.record;
    record->lookup.result = DOS_REL_LOOKUP_FOUND;
    record->lookup.track = track;
    record->lookup.sector = sector;
    record->phase = DOS_REL_RECORD_POSITION_MATCH;
    return true;
}

// Resolve the captured request through the retained native side/group window.
bool dos_rel_channel_position(dos_unit_t* const unit, const uint8_t channel, const uint16_t number,
                              const uint8_t position) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/record
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/record
    //
    // No direct ROM entry for this cooperative request wrapper. Start the
    // RECORD:FNDREL/SSPOS path without submitting or abandoning a page job.
    return rel_position_start(unit, channel, number, position);
}

// Preserve the consumed positioning state while explicitly retrying its job.
bool dos_rel_channel_retry_position(dos_unit_t* const unit, const uint8_t channel) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/record
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/record
    //
    // No direct ROM entry: rearm host RECORD/POSBUF after a storage failure.
    // Convert consumed failed waits to refill phases without replaying flags,
    // pointer normalization or buffer selection already performed.
    vet(channel < DOS_FILE_CHANNEL_COUNT && unit->channels[channel].allocated &&
            unit->channels[channel].file_type == DISKIMAGE_FTYPE_REL,
        "REL positioning retry requires an owned channel");
    dos_channel_t* const state = &unit->channels[channel];
    if (!state->failed || rel_owned_job_pending(state) || !rel_position_pending(state)) {
        return false;
    }
    if (state->rel.record.phase == DOS_REL_RECORD_POSITION_OTHER) {
        state->rel.record.phase = DOS_REL_RECORD_POSITION_WAIT_OTHER;
    } else if (state->rel.record.phase == DOS_REL_RECORD_POSITION_COLD) {
        state->rel.record.phase = DOS_REL_RECORD_POSITION_WAIT_COLD;
    }
    state->failed = false;
    return true;
}

// Begin CLSREL without CLREC padding or ordinary writer-union interpretation.
bool dos_rel_channel_close(dos_unit_t* const unit, const uint8_t channel) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/close
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/close
    //
    // CLSREL starts with SCRUB, not CLREC. No direct ROM entry for queuing
    // this host continuation. Pending input or metadata mutation must finish
    // first, and an existing close owner is retained rather than restarted.
    vet(channel < DOS_FILE_CHANNEL_COUNT && unit->channels[channel].allocated &&
            unit->channels[channel].file_type == DISKIMAGE_FTYPE_REL,
        "REL CLOSE requires an owned channel");
    dos_channel_t* const state = &unit->channels[channel];
    clear_rel_preflight(state);
    if (state->failed || rel_create_pending(state) || rel_growth_pending(state) ||
        (unit->command == DOS_COMMAND_RECORD && unit->record_channel == channel) ||
        state->rel.input_phase != DOS_REL_INPUT_IDLE ||
        (state->rel_write & (DOS_REL_WRITE_PADDING | DOS_REL_WRITE_READBACK | DOS_REL_WRITE_EOI))) {
        return false;
    }
    if (rel_close_pending(state)) {
        return true;
    }
    const uint8_t result = state->rel.record.result;
    if (result != DOS_REL_RECORD_READY && result != DOS_REL_RECORD_WRITING && result != DOS_REL_RECORD_FULL &&
        result != DOS_REL_RECORD_MISSING) {
        return false;
    }
    state->ready = false;
    state->closing = DOS_CLOSE_REL_SCRUB;
    return true;
}

// Resume a retained job without redoing SCRUB, buffer selection or block counts.
bool dos_rel_channel_retry_close(dos_unit_t* const unit, const uint8_t channel) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/close
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/close
    //
    // No direct ROM entry: explicitly retry retained host CLSREL work.
    // A failed alternate-page wait becomes a refill without repeating SCRUB,
    // DBLBUF or a completed block-count calculation.
    vet(channel < DOS_FILE_CHANNEL_COUNT && unit->channels[channel].allocated &&
            unit->channels[channel].file_type == DISKIMAGE_FTYPE_REL,
        "REL CLOSE retry requires an owned channel");
    dos_channel_t* const state = &unit->channels[channel];
    if (!state->failed || !rel_close_pending(state) || state->rel.record.result == DOS_REL_RECORD_FAILED ||
        state->rel.record.result == DOS_REL_RECORD_NO_INDEX) {
        return false;
    }
    if (state->closing == DOS_CLOSE_REL_WAIT) {
        state->closing = DOS_CLOSE_REL_REFILL;
    }
    state->failed = false;
    return true;
}

// Retire read readiness without discarding a returning writer's dirty ownership.
bool dos_rel_channel_begin_write(dos_unit_t* const unit, const uint8_t channel) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/rel2
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/rel2
    //
    // No direct ROM entry for this host readiness fence. WRTREL enters
    // RELPUT at the current pointer, retaining earlier SDIRTY/DYFILE effects.
    vet(channel < DOS_FILE_CHANNEL_COUNT && unit->channels[channel].allocated &&
            unit->channels[channel].file_type == DISKIMAGE_FTYPE_REL,
        "REL writer requires an owned channel");
    dos_channel_t* const state = &unit->channels[channel];
    const bool returning = state->access == DOS_ACCESS_MODIFY &&
                           (state->ready || state->rel.input_phase == DOS_REL_INPUT_PUT) &&
                           (state->rel_write & DOS_REL_WRITE_FINISHED);
    if ((state->access != DOS_ACCESS_READ && !returning) || state->failed || rel_owned_job_pending(state) ||
        state->rel.record.result != DOS_REL_RECORD_READY ||
        (state->rel_write & (DOS_REL_WRITE_PADDING | DOS_REL_WRITE_READBACK | DOS_REL_WRITE_EOI))) {
        return false;
    }
    // WRTREL enters RELPUT at the current pointer. It does not discard
    // SDIRTY/DYFILE or rewind a preceding GET when LISTEN resumes.
    state->ready = false;
    state->access = DOS_ACCESS_MODIFY;
    state->rel_write &= DOS_REL_DIRTY_FIRST | DOS_REL_DIRTY_FOLLOWING | DOS_REL_WRITE_MODIFIED;
    return true;
}

// Preserve SDIRTY's model flag independently of descriptor dirty bits.
static void rel_write_result(dos_unit_t* const unit, dos_channel_t* const state) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/rel2
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/rel2
    //
    // SDIRTY sets DYFILE only in DOS 2.7. No direct ROM entry for this host
    // result adapter: keep that file flag distinct from page dirty bits, and
    // report failed cached access without releasing the writer's ownership.
    if (state->rel.record.result == DOS_REL_RECORD_FAILED) {
        state->failed = true;
        const dos_buffer_t* const buffer = &unit->buffers[state->buffers[state->rel.record.active]];
        unit->selected_drive = state->media.slot;
        dos_status(unit, state->rel_model, DOS_STATUS_WRITE_ERROR, buffer->track, buffer->sector);
    } else if (state->rel_model != DOS_MODEL_4040) {
        state->rel_write |= DOS_REL_WRITE_MODIFIED;
    }
}

// Accept only a real cached store, never a speculative or queued input byte.
bool dos_rel_channel_put(dos_unit_t* const unit, dos_media_bank_t* const media, const uint8_t channel,
                         const uint8_t byte) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/rel2
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/rel2
    //
    // RELPUT stores through the active window and SDIRTY records mutation.
    // This host gate accepts only a prepared writer byte. FULL is retained
    // overflow state, not completion of WRTREL's EOI or error-51 processing.
    vet(channel < DOS_FILE_CHANNEL_COUNT && unit->channels[channel].allocated &&
            unit->channels[channel].file_type == DISKIMAGE_FTYPE_REL,
        "REL PUT requires an owned channel");
    dos_channel_t* const state = &unit->channels[channel];
    if (state->access != DOS_ACCESS_MODIFY || state->failed || rel_owned_job_pending(state) ||
        (state->rel_write & (DOS_REL_WRITE_PADDING | DOS_REL_WRITE_FINISHED)) ||
        (state->rel.record.result != DOS_REL_RECORD_READY && state->rel.record.result != DOS_REL_RECORD_WRITING)) {
        return false;
    }
    dos_rel_record_put(&state->rel.record, media, unit->buffers[state->buffers[0]].bytes,
                       unit->buffers[state->buffers[1]].bytes, byte, &state->rel_write);
    rel_write_result(unit, state);
    return !state->failed;
}

// Schedule CLREC's existing-record stores without declaring EOI completion.
bool dos_rel_channel_pad(dos_unit_t* const unit, const uint8_t channel) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/rel2
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/rel2
    //
    // No direct ROM entry for this queued CLREC request. The worker stores
    // zeroes up to OVRFLO, pausing for owned NRBUF jobs without advancing RD40.
    vet(channel < DOS_FILE_CHANNEL_COUNT && unit->channels[channel].allocated &&
            unit->channels[channel].file_type == DISKIMAGE_FTYPE_REL,
        "REL padding requires an owned channel");
    dos_channel_t* const state = &unit->channels[channel];
    if (state->access != DOS_ACCESS_MODIFY || state->failed || rel_owned_job_pending(state) ||
        (state->rel_write & DOS_REL_WRITE_FINISHED)) {
        return false;
    }
    if (state->rel.record.result == DOS_REL_RECORD_FULL) {
        return true;
    }
    if (state->rel.record.result != DOS_REL_RECORD_READY && state->rel.record.result != DOS_REL_RECORD_WRITING &&
        state->rel.record.result != DOS_REL_RECORD_NEEDS_WRITEBACK) {
        return false;
    }
    state->rel_write |= DOS_REL_WRITE_PADDING;
    return true;
}

// Queue WRTREL's complete existing-record transition without consuming more input.
bool dos_rel_channel_finish_write(dos_unit_t* const unit, const uint8_t channel, const bool overflow) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/rel2
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/rel2
    //
    // WR30 retains RECOVF for an excess EOI byte, then WR40 runs CLREC/RD40
    // before reporting status. No direct ROM entry for this host queue: keep
    // EOI and delayed overflow until all required page continuations finish.
    vet(channel < DOS_FILE_CHANNEL_COUNT && unit->channels[channel].allocated &&
            unit->channels[channel].file_type == DISKIMAGE_FTYPE_REL,
        "REL EOI requires an owned channel");
    dos_channel_t* const state = &unit->channels[channel];
    if (state->access != DOS_ACCESS_MODIFY || state->failed || rel_owned_job_pending(state) ||
        (state->rel_write & (DOS_REL_WRITE_FINISHED | DOS_REL_WRITE_EOI)) ||
        (overflow && state->rel.record.result != DOS_REL_RECORD_FULL) ||
        (state->rel.record.result != DOS_REL_RECORD_FULL && !dos_rel_channel_pad(unit, channel))) {
        return false;
    }
    state->ready = false;
    state->rel_write |= DOS_REL_WRITE_EOI | (overflow ? DOS_REL_WRITE_OVERFLOW : 0u);
    return true;
}

// Resume only a retained NRBUF job, leaving its error line and GET cursor intact.
bool dos_rel_channel_retry_write(dos_unit_t* const unit, const uint8_t channel) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/rel1
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/rel1
    //
    // No direct ROM entry: rearm a retained host NRBUF job, not a new PUT.
    // Preserve committed GET progress, dirty pages and the current error line.
    vet(channel < DOS_FILE_CHANNEL_COUNT && unit->channels[channel].allocated &&
            unit->channels[channel].file_type == DISKIMAGE_FTYPE_REL,
        "REL retry requires an owned channel");
    dos_channel_t* const state = &unit->channels[channel];
    if (state->access != DOS_ACCESS_MODIFY || !state->failed || rel_owned_job_pending(state) ||
        (state->rel.record.result != DOS_REL_RECORD_NEEDS_WRITEBACK && !(state->rel_write & DOS_REL_WRITE_READBACK) &&
         !rel_nrbuf_pending(state))) {
        return false;
    }
    state->failed = false;
    return true;
}

// Join cached RD40, preserving dirty ownership until explicit read restoration.
bool dos_rel_channel_finish_cached(dos_unit_t* const unit, dos_media_bank_t* const media, const uint8_t channel,
                                   const bool overflow) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/rel2
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/rel2
    //
    // WR30 sets RECOVF only for an EOI byte rejected by an already-full record.
    // WR40 prepares RD40 before testing ERWORD. Only DOS 2.7 then calls OKERR.
    // No direct ROM entry for this cached host fast path. Publish completion
    // only after it succeeds, retaining dirty pages for later writeback.
    vet(channel < DOS_FILE_CHANNEL_COUNT && unit->channels[channel].allocated &&
            unit->channels[channel].file_type == DISKIMAGE_FTYPE_REL,
        "REL completion requires an owned channel");
    dos_channel_t* const state = &unit->channels[channel];
    if (state->access != DOS_ACCESS_MODIFY || state->failed || rel_owned_job_pending(state) ||
        (state->rel_write & (DOS_REL_WRITE_PADDING | DOS_REL_WRITE_FINISHED))) {
        return false;
    }
    if (!dos_rel_record_finish_write(&state->rel.record, media, unit->buffers[state->buffers[0]].bytes,
                                     unit->buffers[state->buffers[1]].bytes)) {
        if (state->rel.record.result == DOS_REL_RECORD_FAILED) {
            rel_write_result(unit, state);
        }
        return false;
    }
    state->rel.number = (uint16_t)(state->rel.number + 1u);
    if (state->rel_model == DOS_MODEL_4040) {
        state->rel.get_active = false;
    }
    state->rel.no_record = false;
    state->rel_write |= DOS_REL_WRITE_FINISHED;
    unit->selected_drive = state->media.slot;
    if (overflow) {
        dos_status(unit, state->rel_model, DOS_STATUS_RECORD_OVERFLOW, 0, 0);
    } else if (state->rel_model != DOS_MODEL_4040) {
        dos_status(unit, state->rel_model, DOS_STATUS_OK, 0, 0);
    }
    return true;
}

// Expose the prepared cached byte without abandoning the writer's dirty pages.
bool dos_rel_channel_resume_read(dos_unit_t* const unit, dos_media_bank_t* const media, const uint8_t channel) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/rel3
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/rel3
    //
    // No direct ROM entry: restore host readiness for RD40's prepared byte
    // after a writer finishes. Peek validates the mount without GET effects
    // or discarding dirty ownership. Pending EOI/readback must complete first.
    vet(channel < DOS_FILE_CHANNEL_COUNT && unit->channels[channel].allocated &&
            unit->channels[channel].file_type == DISKIMAGE_FTYPE_REL,
        "REL read restoration requires an owned channel");
    dos_channel_t* const state = &unit->channels[channel];
    if (state->access != DOS_ACCESS_MODIFY || state->failed || state->ready || rel_owned_job_pending(state) ||
        !(state->rel_write & DOS_REL_WRITE_FINISHED) ||
        (state->rel_write & (DOS_REL_WRITE_READBACK | DOS_REL_WRITE_EOI)) ||
        (state->rel.record.result != DOS_REL_RECORD_READY && state->rel.record.result != DOS_REL_RECORD_MISSING)) {
        return false;
    }
    uint8_t byte;
    bool eoi;
    if (!dos_rel_record_peek(&state->rel.record, media, unit->buffers[state->buffers[0]].bytes,
                             unit->buffers[state->buffers[1]].bytes, &byte, &eoi)) {
        rel_read_state(unit, state);
        return false;
    }
    rel_read_state(unit, state);
    return true;
}

// Write a physical data page without moving the owner's current read/write cursor.
static bool rel_write_page(dos_unit_t* const unit, dos_media_bank_t* const media, const uint8_t channel,
                           const uint8_t page, uint8_t* const dirty) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tsutil
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tsutil
    //
    // WRTOUT/SJ20/SJ30 use the saved buffer header, unlike RDAB/SJ10,
    // which installs the next link's coordinates. The host mount-generation
    // gate and explicit dirty-bit retry are additional lifetime safeguards.
    vet(channel < DOS_FILE_CHANNEL_COUNT && unit->channels[channel].allocated &&
            unit->channels[channel].file_type == DISKIMAGE_FTYPE_REL && page < 2u && dirty != NULL,
        "REL writeback requires an owned channel and dirty mask");
    dos_channel_t* const state = &unit->channels[channel];
    const dos_rel_record_t* const record = &state->rel.record;
    vet(!state->ready, "REL writeback requires retired read readiness");
    vet(record->active < 2u && record->lookup.media.identity == state->media.identity &&
            record->lookup.media.unit == state->media.unit && record->lookup.media.slot == state->media.slot,
        "REL writeback must retain its captured media");
    const uint8_t bit = page == 0 ? DOS_REL_DIRTY_FIRST : DOS_REL_DIRTY_FOLLOWING;
    if ((*dirty & bit) == 0) {
        return true;
    }
    dos_buffer_t* const buffer = &unit->buffers[state->buffers[page]];
    vet(buffer->resident && !buffer->failed, "REL writeback requires a valid saved data header");

    // Keep the captured model after removal, and reject replacement media
    // before the ordinary write gate can inspect its BAM or invoke callbacks.
    dos_media_ref_t current;
    if (dos_media_reference(media, state->media.unit, state->media.slot, &current) != DOS_MEDIA_OK ||
        current.identity != state->media.identity) {
        state->failed = true;
        unit->selected_drive = state->media.slot;
        dos_status(unit, state->rel_model, DOS_STATUS_WRITE_ERROR, buffer->track, buffer->sector);
        return false;
    }

    // A successful job preserves the prior status/drive. A failed gate/job
    // publishes this owner's drive, retaining bytes and dirty bits for retry.
    const uint8_t selected_drive = unit->selected_drive;
    unit->selected_drive = state->media.slot;
    if (!write_sector(unit, media, state->media, buffer->track, buffer->sector, buffer->bytes)) {
        state->failed = true;
        return false;
    }
    unit->selected_drive = selected_drive;
    *dirty &= (uint8_t)~bit;
    state->failed = false;
    return true;
}

// Submit the active writer page, keeping the existing internal leaf contract.
bool dos_rel_channel_writeback(dos_unit_t* const unit, dos_media_bank_t* const media, const uint8_t channel,
                               uint8_t* const dirty) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tsutil
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tsutil
    //
    // No direct ROM entry for this host wrapper around WRTOUT/SCRUB.
    // Select the owned active page without following its forward disk link.
    vet(channel < DOS_FILE_CHANNEL_COUNT, "REL writeback requires a valid channel");
    const dos_rel_record_t* const record = &unit->channels[channel].rel.record;
    vet(record->result == DOS_REL_RECORD_WRITING || record->result == DOS_REL_RECORD_FULL ||
            record->result == DOS_REL_RECORD_NEEDS_WRITEBACK,
        "REL active writeback requires cached write state");
    return rel_write_page(unit, media, channel, record->active, dirty);
}

// Complete the linked-page handoff after the caller acknowledges WRTOUT.
bool dos_rel_channel_advance_write(dos_unit_t* const unit, dos_media_bank_t* const media, const uint8_t channel,
                                   const uint8_t dirty) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/rel1
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/rel1
    //
    // NRBUF's dirty branches select the other buffer at pointer 2.
    // TSTWRT distinguishes the previous READ/WRITE job. RDAB/WATJOB
    // refills a reused WRITE page.
    // Host headers also distinguish our deferred clean-reader prefetches.
    vet(channel < DOS_FILE_CHANNEL_COUNT && unit->channels[channel].allocated &&
            unit->channels[channel].file_type == DISKIMAGE_FTYPE_REL,
        "REL write continuation requires an owned channel");
    dos_channel_t* const state = &unit->channels[channel];
    dos_rel_record_t* const record = &state->rel.record;
    if (record->result != DOS_REL_RECORD_NEEDS_WRITEBACK) {
        return false;
    }
    vet(!state->ready && record->active < 2u && record->pointer == 0 &&
            record->lookup.media.identity == state->media.identity && record->lookup.media.unit == state->media.unit &&
            record->lookup.media.slot == state->media.slot,
        "REL write continuation requires its retired read ownership and captured media");
    const uint8_t active_bit = record->active == 0 ? DOS_REL_DIRTY_FIRST : DOS_REL_DIRTY_FOLLOWING;
    if (dirty & active_bit) {
        return false;
    }
    const dos_buffer_t* const active = &unit->buffers[state->buffers[record->active]];
    vet(active->resident && !active->failed, "REL write continuation requires the saved written page");
    const uint8_t track = active->bytes[0], sector = active->bytes[1];
    if (track == 0) {
        return false;
    }

    dos_media_ref_t current;
    if (dos_media_reference(media, state->media.unit, state->media.slot, &current) != DOS_MEDIA_OK ||
        current.identity != state->media.identity) {
        record->lookup.media_result = DOS_MEDIA_STALE;
        state->failed = true;
        unit->selected_drive = state->media.slot;
        dos_status(unit, state->rel_model, DOS_STATUS_READ_ERROR, track, sector);
        return false;
    }
    const uint8_t following_index = state->buffers[record->active ^ 1u];
    dos_buffer_t* const following = &unit->buffers[following_index];
    const bool cached = !(unit->buffer_writes & (1u << following_index)) && following->resident && !following->failed &&
                        following->track == track && following->sector == sector &&
                        ((unit->buffer_drives >> following_index) & 1u) == state->media.slot;
    if (!cached) {
        if (dirty & (active_bit ^ (DOS_REL_DIRTY_FIRST | DOS_REL_DIRTY_FOLLOWING))) {
            return false;
        }
        record->lookup.media_result = read_sector(unit, media, state->media, track, sector, following->bytes);
        following->track = track;
        following->sector = sector;
        following->resident = record->lookup.media_result == DOS_MEDIA_OK;
        following->failed = !following->resident;
        if (following->failed) {
            state->failed = true;
            unit->selected_drive = state->media.slot;
            dos_status(unit, state->rel_model, DOS_STATUS_READ_ERROR, track, sector);
            return false;
        }
    }
    record->lookup.media_result = DOS_MEDIA_OK;
    record->active ^= 1u;
    record->pointer = DISKIMAGE_SECTOR_LINK_SIZE;
    record->following = false;
    record->following_failed = false;
    record->result = DOS_REL_RECORD_WRITING;
    state->failed = false;
    return true;
}

// Prepare only the completed native window, not a clean-reader prefetch.
static void rel_next_cached(dos_unit_t* const unit, const dos_media_bank_t* const media, dos_channel_t* const state) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/rel4
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/rel4
    //
    // No direct ROM entry: SETLST/FNDLST may use retained WRITE-page bytes,
    // but host cached preparation must not mistake a failed or foreign-drive
    // page for that native window. A deferred unused prefetch is not a failure.
    if (state->access != DOS_ACCESS_READ && !(state->rel_write & DOS_REL_WRITE_FINISHED)) {
        return;
    }
    for (unsigned int page = 0; page < 2u; ++page) {
        const uint8_t index = state->buffers[page];
        const dos_buffer_t* const buffer = &unit->buffers[index];
        const bool deferred = page != state->rel.record.active && state->rel.record.following_failed;
        if ((!deferred && (buffer->failed || (!buffer->resident && (unit->buffer_writes & (1u << index))))) ||
            ((unit->buffer_drives >> index) & 1u) != state->media.slot) {
            return;
        }
    }
    dos_rel_record_prepare_cached(&state->rel.record, media, unit->buffers[state->buffers[0]].bytes,
                                  unit->buffers[state->buffers[1]].bytes);
}

// Complete one native NRBUF refill, prefetch or cached resumption.
static void rel_nrbuf_work(dos_unit_t* const unit, dos_media_bank_t* const media, dos_channel_t* const state) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/rel1
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/rel1
    //
    // NRBUF waits on the selected page, refilling after TSTWRT when needed.
    // Its clean branch starts unawaited RDAB read-ahead. Host phases separate
    // these jobs and remember whether GET or an already-counted NXTREC resumes.
    // Both NRBUF revisions wait for a reused WRITE page before proceeding.
    // Only the clean branch then submits a forward-link prefetch.
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/rel1
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/rel1
    dos_rel_record_t* const record = &state->rel.record;
    vet(rel_nrbuf_pending(state) && !state->ready && record->active < 2u,
        "REL NRBUF requires its retained owned cursor");
    dos_media_ref_t current;
    if (dos_media_reference(media, state->media.unit, state->media.slot, &current) != DOS_MEDIA_OK ||
        current.identity != state->media.identity) {
        record->lookup.media_result = DOS_MEDIA_STALE;
        record->result = DOS_REL_RECORD_FAILED;
        rel_read_state(unit, state);
        return;
    }

    const uint8_t phase = record->phase;
    const bool next = phase == DOS_REL_RECORD_DIRTY_NEXT || phase == DOS_REL_RECORD_CLEAN_NEXT ||
                      phase == DOS_REL_RECORD_PREFETCH_NEXT || phase == DOS_REL_RECORD_RESUME_NEXT;
    const uint8_t active_index = state->buffers[record->active];
    dos_buffer_t* const active = &unit->buffers[active_index];
    if (phase == DOS_REL_RECORD_DIRTY_GET || phase == DOS_REL_RECORD_DIRTY_NEXT || phase == DOS_REL_RECORD_CLEAN_GET ||
        phase == DOS_REL_RECORD_CLEAN_NEXT) {
        const bool clean = phase == DOS_REL_RECORD_CLEAN_GET || phase == DOS_REL_RECORD_CLEAN_NEXT;
        // A newly claimed NONE-job page still contains native window bytes.
        // TSTWRT requires a refill for WRITE, not merely a missing READ header.
        if ((unit->buffer_writes & (1u << active_index)) || active->failed) {
            const uint8_t dirty = record->active == 0 ? DOS_REL_DIRTY_FIRST : DOS_REL_DIRTY_FOLLOWING;
            vet(!(state->rel_write & dirty), "REL refill must not overwrite an owned dirty page");
            record->lookup.media_result =
                read_sector(unit, media, state->media, record->lookup.track, record->lookup.sector, active->bytes);
            active->track = record->lookup.track;
            active->sector = record->lookup.sector;
            active->resident = record->lookup.media_result == DOS_MEDIA_OK;
            active->failed = !active->resident;
            if (active->failed) {
                state->failed = true;
                unit->selected_drive = state->media.slot;
                dos_status(unit, state->rel_model, DOS_STATUS_READ_ERROR, active->track, active->sector);
                return;
            }
        }
        record->following = false;
        record->following_failed = false;
        record->phase = clean ? (next ? DOS_REL_RECORD_PREFETCH_NEXT : DOS_REL_RECORD_PREFETCH_GET)
                              : (next ? DOS_REL_RECORD_RESUME_NEXT : DOS_REL_RECORD_RESUME_GET);
        return;
    }
    if (phase == DOS_REL_RECORD_PREFETCH_GET || phase == DOS_REL_RECORD_PREFETCH_NEXT) {
        // An ordinary speculative I/O/range failure is observed only when
        // SETLST/NRBUF needs that page. Mount-lifetime failures stop immediately.
        const uint8_t track = active->bytes[0], sector = active->bytes[1];
        if (track != 0) {
            const uint8_t other = record->active ^ 1u;
            const uint8_t dirty = other == 0 ? DOS_REL_DIRTY_FIRST : DOS_REL_DIRTY_FOLLOWING;
            vet(!(state->rel_write & dirty), "REL prefetch must not overwrite an owned dirty page");
            dos_buffer_t* const following = &unit->buffers[state->buffers[other]];
            record->lookup.media_result = read_sector(unit, media, state->media, track, sector, following->bytes);
            following->track = track;
            following->sector = sector;
            following->resident = record->lookup.media_result == DOS_MEDIA_OK;
            following->failed = !following->resident;
            record->following = following->resident;
            record->following_failed =
                record->lookup.media_result == DOS_MEDIA_IO_ERROR || record->lookup.media_result == DOS_MEDIA_RANGE;
            if (following->failed && !record->following_failed) {
                record->result = DOS_REL_RECORD_FAILED;
                rel_read_state(unit, state);
                return;
            }
        }
        record->phase = next ? DOS_REL_RECORD_RESUME_NEXT : DOS_REL_RECORD_RESUME_GET;
        return;
    }

    // NXTREC already committed its raw counter. SETLST must not repeat GET.
    record->phase = DOS_REL_RECORD_FOLLOWING;
    if (next) {
        rel_next_cached(unit, media, state);
        if (record->result == DOS_REL_RECORD_PENDING) {
            record->lookup.media_result = DOS_MEDIA_IO_ERROR;
            record->result = DOS_REL_RECORD_FAILED;
        }
    } else {
        record->result = DOS_REL_RECORD_READY;
    }
    rel_read_state(unit, state);
}

// Retain the outgoing page's job before exposing a selected NRBUF successor.
static void rel_queue_nrbuf(dos_unit_t* const unit, dos_channel_t* const state, const uint8_t active, const bool next) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/rel1
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/rel1
    //
    // No direct ROM entry: retain NRBUF's dirty/clean branch at the FIFO
    // commit boundary. Capture the outgoing link before selecting a successor,
    // and retire readiness until any required WRITE/refill has completed.
    dos_rel_record_t* const record = &state->rel.record;
    const uint8_t bit = active == 0 ? DOS_REL_DIRTY_FIRST : DOS_REL_DIRTY_FOLLOWING;
    const dos_buffer_t* const outgoing = &unit->buffers[state->buffers[active]];
    record->lookup.track = outgoing->bytes[0];
    record->lookup.sector = outgoing->bytes[1];
    if (record->active == active) {
        record->active ^= 1u;
    }
    const dos_buffer_t* const target = &unit->buffers[state->buffers[record->active]];
    if (state->rel_write & bit) {
        state->rel_write |= DOS_REL_WRITE_READBACK;
        if ((unit->buffer_writes & (1u << state->buffers[record->active])) || !target->resident || target->failed) {
            record->result = DOS_REL_RECORD_PENDING;
            record->phase = next ? DOS_REL_RECORD_DIRTY_NEXT : DOS_REL_RECORD_DIRTY_GET;
        }
    } else {
        record->result = DOS_REL_RECORD_PENDING;
        record->phase = next ? DOS_REL_RECORD_CLEAN_NEXT : DOS_REL_RECORD_CLEAN_GET;
    }
    state->ready = false;
}

// Begin post-CLREC RD40 once, retaining delayed completion status through NRBUF.
static void rel_finish_work(dos_unit_t* const unit, dos_media_bank_t* const media, dos_channel_t* const state) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/rel2
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/rel2
    //
    // WR40 calls RD40 before testing ERWORD. NXTREC commits the raw counter
    // before an awaited NRBUF job can fail. The host retains FINISHED/EOI so
    // resuming that job cannot count the same record or report overflow twice.
    dos_rel_record_t* const record = &state->rel.record;
    if (record->result == DOS_REL_RECORD_FULL) {
        const uint8_t active = record->active;
        record->result = DOS_REL_RECORD_END;
        dos_rel_record_next(record, media, unit->buffers[state->buffers[0]].bytes,
                            unit->buffers[state->buffers[1]].bytes);
        if (record->result == DOS_REL_RECORD_FAILED) {
            rel_write_result(unit, state);
            return;
        }
        state->rel.number = (uint16_t)(state->rel.number + 1u);
        if (state->rel_model == DOS_MODEL_4040) {
            state->rel.get_active = false;
        }
        state->rel.no_record = false;
        state->rel_write |= DOS_REL_WRITE_FINISHED;
        if (record->active != active || record->result == DOS_REL_RECORD_NEEDS_LINK) {
            rel_queue_nrbuf(unit, state, active, true);
            return;
        }
        rel_next_cached(unit, media, state);
        if (record->result == DOS_REL_RECORD_PENDING) {
            record->lookup.media_result = DOS_MEDIA_IO_ERROR;
            record->result = DOS_REL_RECORD_FAILED;
        }
    }
    if (record->result == DOS_REL_RECORD_READY || record->result == DOS_REL_RECORD_MISSING) {
        // WR45 calls OKERR only in DOS 2.7. Neither it nor retained 4040
        // status is ENDCMD, so do not update LSTDRV on ordinary completion.
        unit->selected_drive = state->media.slot;
        if (state->rel_write & DOS_REL_WRITE_OVERFLOW) {
            dos_status(unit, state->rel_model, DOS_STATUS_RECORD_OVERFLOW, 0, 0);
        } else if (state->rel_model != DOS_MODEL_4040) {
            dos_status(unit, state->rel_model, DOS_STATUS_OK, 0, 0);
        }
        state->rel_write &= (uint8_t)~(DOS_REL_WRITE_EOI | DOS_REL_WRITE_OVERFLOW);
    }
    rel_read_state(unit, state);
}

// Perform one owned padding chunk or NRBUF job, never both WRITE and READ.
static void rel_write_work(dos_unit_t* const unit, dos_media_bank_t* const media, const uint8_t index) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/rel1
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/rel2
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/rel1
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/rel2
    //
    // CLREC/RELPUT can enter NRBUF while padding or preparing RD40.
    // No direct ROM entry for this cooperative dispatcher. Prioritize retained
    // outgoing WRITE/readback work before storing zeroes or finishing EOI.
    dos_channel_t* const state = &unit->channels[index];
    dos_rel_record_t* const record = &state->rel.record;
    if (state->rel_write & DOS_REL_WRITE_READBACK) {
        // RDREL/NRBUF writes the outgoing dirty page, not the new active page.
        // Retain the already-committed GET cursor until that job succeeds.
        if (rel_write_page(unit, media, index, record->active ^ 1u, &state->rel_write)) {
            state->rel_write &= (uint8_t)~DOS_REL_WRITE_READBACK;
            rel_next_cached(unit, media, state);
            rel_read_state(unit, state);
        }
        return;
    }
    if (rel_nrbuf_pending(state)) {
        rel_nrbuf_work(unit, media, state);
        return;
    }
    if ((state->rel_write & DOS_REL_WRITE_EOI) &&
        (record->result == DOS_REL_RECORD_FULL || record->result == DOS_REL_RECORD_READY ||
         record->result == DOS_REL_RECORD_MISSING)) {
        if (state->rel_write & DOS_REL_WRITE_PADDING) {
            dos_rel_record_pad(record, media, unit->buffers[state->buffers[0]].bytes,
                               unit->buffers[state->buffers[1]].bytes, &state->rel_write);
            rel_write_result(unit, state);
            if (record->result == DOS_REL_RECORD_FULL) {
                state->rel_write &= (uint8_t)~DOS_REL_WRITE_PADDING;
            }
            return;
        }
        rel_finish_work(unit, media, state);
        return;
    }
    if (record->result == DOS_REL_RECORD_NEEDS_WRITEBACK) {
        const uint8_t bit = record->active == 0 ? DOS_REL_DIRTY_FIRST : DOS_REL_DIRTY_FOLLOWING;
        if (state->rel_write & bit) {
            dos_rel_channel_writeback(unit, media, index, &state->rel_write);
        } else if (!dos_rel_channel_advance_write(unit, media, index, state->rel_write) && !state->failed) {
            // Growth/dirty-target reuse needs a later owner continuation.
            state->failed = true;
            unit->selected_drive = state->media.slot;
            dos_status(unit, state->rel_model, DOS_STATUS_SYNTAX, 0, 0);
        }
        return;
    }
    dos_rel_record_pad(record, media, unit->buffers[state->buffers[0]].bytes, unit->buffers[state->buffers[1]].bytes,
                       &state->rel_write);
    rel_write_result(unit, state);
    if (record->result == DOS_REL_RECORD_FULL) {
        state->rel_write &= (uint8_t)~DOS_REL_WRITE_PADDING;
    }
}

// Preserve BREAK's native error without turning an index defect into host I/O.
static void rel_index_corrupt(dos_unit_t* const unit, dos_channel_t* const state) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/ssend
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/ssend
    //
    // No direct ROM entry for this state adapter. SSEND's BREAK path reports
    // illegal system track/sector, not host READ ERROR or missing record 50.
    state->rel.record.result = DOS_REL_RECORD_FAILED;
    state->failed = true;
    state->ready = false;
    unit->selected_drive = state->media.slot;
    dos_status(unit, state->rel_model, DOS_STATUS_ILLEGAL_SYSTEM_TRACK_SECTOR, 0, 0);
}

// Perform one resident SSTEST/SSEND decision or one awaited side-sector job.
static void rel_position_index_work(dos_unit_t* const unit, dos_media_bank_t* const media, dos_channel_t* const state) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/sstest
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/ssend
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/sstest
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/ssend
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/system
    //
    // SSPOS tests the current page before IBRD and once more afterward.
    // RDLG finds the final 8250 group through the same borrowed side page.
    // Host phases separate decisions and reads without adding a super cache.
    dos_rel_record_t* const record = &state->rel.record;
    dos_rel_lookup_t* const lookup = &record->lookup;
    dos_buffer_t* const side = &unit->buffers[state->buffers[2]];
    const uint8_t phase = record->phase;
    const bool big = state->rel_model == DOS_MODEL_8250;
    if (phase == DOS_REL_RECORD_POSITION_INDEX || phase == DOS_REL_RECORD_POSITION_TEST) {
        if (big && state->rel_group != lookup->address.group) {
            if (state->rel_group != DOS_REL_GROUP_SUPER) {
                record->phase = DOS_REL_RECORD_POSITION_SUPER;
            } else {
                const uint8_t index = DOS_REL_GROUP_TABLE_OFFSET + 2u * lookup->address.group;
                lookup->track = side->bytes[index];
                lookup->sector = side->bytes[index + 1u];
                record->phase = lookup->track != 0 ? DOS_REL_RECORD_POSITION_GROUP : DOS_REL_RECORD_POSITION_END;
            }
            return;
        }
        // SSTEST accepts equal headers before checking the six-side bound.
        // A zero track means absent, while sector zero remains a valid link.
        if (side->bytes[DOS_REL_SIDE_NUMBER_OFFSET] == lookup->address.side) {
            if (side->bytes[lookup->address.index] == 0) {
                record->phase = DOS_REL_RECORD_POSITION_END;
                return;
            }
        } else {
            const uint8_t index = DOS_REL_SIDE_TABLE_OFFSET + 2u * lookup->address.side;
            if (lookup->address.side >= DOS_REL_SIDE_COUNT || side->bytes[index] == 0) {
                record->phase = DOS_REL_RECORD_POSITION_END;
                return;
            }
            if (phase != DOS_REL_RECORD_POSITION_TEST) {
                lookup->track = side->bytes[index];
                lookup->sector = side->bytes[index + 1u];
                record->phase = DOS_REL_RECORD_POSITION_SIDE;
                return;
            }
            // SSPOS's second SSTEST branches on N only. A surviving V does
            // not request another READ, even with a mismatched side header.
        }
        lookup->track = side->bytes[lookup->address.index];
        lookup->sector = side->bytes[lookup->address.index + 1u];
        lookup->result = DOS_REL_LOOKUP_FOUND;
        record->phase = DOS_REL_RECORD_POSITION_MATCH;
        return;
    }
    if (phase == DOS_REL_RECORD_POSITION_END) {
        if (big && state->rel_group != DOS_REL_END_GROUP_START) {
            if (state->rel_group != DOS_REL_GROUP_SUPER) {
                record->phase = DOS_REL_RECORD_POSITION_END_SUPER;
                return;
            }
            // RDLG scans group 90 down to zero, not the extra group 91 that
            // BIGREL arithmetic can produce. Keep that native asymmetry.
            for (unsigned int group = DOS_REL_END_GROUP_START + 1u; group != 0; --group) {
                const uint8_t index = DOS_REL_GROUP_TABLE_OFFSET + 2u * (group - 1u);
                if (side->bytes[index] != 0) {
                    lookup->address.group = group - 1u;
                    lookup->track = side->bytes[index];
                    lookup->sector = side->bytes[index + 1u];
                    record->phase = DOS_REL_RECORD_POSITION_END_GROUP;
                    return;
                }
            }
            // Native malformed underflow can inspect adjacent physical RAM.
            // Retain the unsupported boundary rather than inventing a record.
            record->result = DOS_REL_RECORD_NO_INDEX;
            rel_read_state(unit, state);
            return;
        }
        record->phase = DOS_REL_RECORD_POSITION_END_SCAN;
        return;
    }
    if (phase == DOS_REL_RECORD_POSITION_END_SCAN) {
        unsigned int count = DOS_REL_SIDE_COUNT;
        while (count != 0 && side->bytes[DOS_REL_SIDE_TABLE_OFFSET + 2u * (count - 1u)] == 0) {
            --count;
        }
        if (count == 0) {
            rel_index_corrupt(unit, state);
            return;
        }
        lookup->address.side = count - 1u;
        if (big) {
            lookup->address.group = state->rel_group;
        }
        if (side->bytes[DOS_REL_SIDE_NUMBER_OFFSET] != lookup->address.side) {
            const uint8_t index = DOS_REL_SIDE_TABLE_OFFSET + 2u * lookup->address.side;
            lookup->track = side->bytes[index];
            lookup->sector = side->bytes[index + 1u];
            record->phase = DOS_REL_RECORD_POSITION_END_SIDE;
            return;
        }
    } else {
        const bool super = phase == DOS_REL_RECORD_POSITION_SUPER || phase == DOS_REL_RECORD_POSITION_END_SUPER;
        const uint8_t track = super ? state->rel_root_track : lookup->track;
        const uint8_t sector = super ? state->rel_root_sector : lookup->sector;
        unit->buffer_writes &= (uint16_t)~remember_buffer_drive(unit, state->media, side->bytes);
        if (super || phase == DOS_REL_RECORD_POSITION_GROUP || phase == DOS_REL_RECORD_POSITION_END_GROUP) {
            state->rel_group = DOS_REL_GROUP_NONE;
        }
        lookup->media_result = read_sector(unit, media, state->media, track, sector, side->bytes);
        side->track = track;
        side->sector = sector;
        side->resident = lookup->media_result == DOS_MEDIA_OK;
        side->failed = !side->resident;
        if (side->failed) {
            state->failed = true;
            unit->selected_drive = state->media.slot;
            dos_status(unit, state->rel_model, DOS_STATUS_READ_ERROR, track, sector);
            return;
        }
        if (super) {
            state->rel_group = DOS_REL_GROUP_SUPER;
            record->phase =
                phase == DOS_REL_RECORD_POSITION_SUPER ? DOS_REL_RECORD_POSITION_INDEX : DOS_REL_RECORD_POSITION_END;
            return;
        }
        if (phase == DOS_REL_RECORD_POSITION_GROUP || phase == DOS_REL_RECORD_POSITION_END_GROUP) {
            state->rel_group = lookup->address.group;
            record->phase = phase == DOS_REL_RECORD_POSITION_GROUP ? DOS_REL_RECORD_POSITION_INDEX
                                                                   : DOS_REL_RECORD_POSITION_END_SCAN;
            return;
        }
        if (phase == DOS_REL_RECORD_POSITION_SIDE) {
            record->phase = DOS_REL_RECORD_POSITION_TEST;
            return;
        }
        vet(phase == DOS_REL_RECORD_POSITION_END_SIDE, "REL index requires a selected side job");
    }
    // SE30 trusts the selected header number but requires a terminal link.
    if (side->bytes[0] != 0) {
        rel_index_corrupt(unit, state);
        return;
    }
    lookup->address.index = (uint8_t)(side->bytes[1] - 1u);
    lookup->result = DOS_REL_LOOKUP_MISSING;
    record->result = DOS_REL_RECORD_MISSING;
    record->phase = DOS_REL_RECORD_FOLLOWING;
    rel_read_state(unit, state);
}

// Complete one native index/POSBUF decision or job without replacing dirty data.
static void rel_position_work(dos_unit_t* const unit, dos_media_bank_t* const media, const uint8_t channel) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/record
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/record
    //
    // The selected 4040 revision-2 record overlay (record:124-126, 135, 149 in
    // tools/drive-roms/drive-emulation-roms.json), like DOS 2.7, swaps at P80
    // before STRDBL. Unmodified 4040 source describes revision 1 instead.
    // Host phases retain SCRUB, selected-page wait, and refill boundaries so
    // retries cannot swap twice or replace dirty data with a speculative read.
    dos_channel_t* const state = &unit->channels[channel];
    dos_rel_record_t* const record = &state->rel.record;
    dos_media_ref_t current;
    if (dos_media_reference(media, state->media.unit, state->media.slot, &current) != DOS_MEDIA_OK ||
        current.identity != state->media.identity) {
        record->lookup.media_result = DOS_MEDIA_STALE;
        record->result = DOS_REL_RECORD_FAILED;
        rel_read_state(unit, state);
        return;
    }
    const uint8_t phase = record->phase;
    if (phase <= DOS_REL_RECORD_POSITION_END_SIDE) {
        rel_position_index_work(unit, media, state);
        return;
    }
    dos_buffer_t* const active = &unit->buffers[state->buffers[record->active]];
    if (phase == DOS_REL_RECORD_POSITION_MATCH) {
        record->phase = active->track == record->lookup.track && active->sector == record->lookup.sector
                            ? DOS_REL_RECORD_POSITION_READY
                            : DOS_REL_RECORD_POSITION_SCRUB;
        return;
    }
    if (phase == DOS_REL_RECORD_POSITION_SCRUB) {
        const uint8_t bit = record->active == 0 ? DOS_REL_DIRTY_FIRST : DOS_REL_DIRTY_FOLLOWING;
        if (state->rel_write & bit) {
            rel_write_page(unit, media, channel, record->active, &state->rel_write);
            return;
        }
        record->active ^= 1u;
        record->phase = active->bytes[0] != 0 ? DOS_REL_RECORD_POSITION_OTHER : DOS_REL_RECORD_POSITION_COLD;
        return;
    }
    if (phase == DOS_REL_RECORD_POSITION_OTHER || phase == DOS_REL_RECORD_POSITION_COLD) {
        if (active->failed) {
            state->failed = true;
            unit->selected_drive = state->media.slot;
            dos_status(unit, state->rel_model, DOS_STATUS_READ_ERROR, active->track, active->sector);
            return;
        }
        if (phase == DOS_REL_RECORD_POSITION_COLD) {
            record->phase = DOS_REL_RECORD_POSITION_DATA;
        } else if (active->track == record->lookup.track && active->sector == record->lookup.sector) {
            record->phase = active->bytes[0] != 0 ? DOS_REL_RECORD_POSITION_FOLLOWING : DOS_REL_RECORD_POSITION_READY;
        } else {
            record->active ^= 1u;
            record->phase = DOS_REL_RECORD_POSITION_COLD;
        }
        return;
    }
    if (phase != DOS_REL_RECORD_POSITION_READY) {
        const bool wait = phase == DOS_REL_RECORD_POSITION_WAIT_OTHER || phase == DOS_REL_RECORD_POSITION_WAIT_COLD;
        const bool following = phase == DOS_REL_RECORD_POSITION_FOLLOWING;
        dos_buffer_t* const target = &unit->buffers[state->buffers[record->active ^ (following ? 1u : 0u)]];
        const uint8_t track = wait ? target->track : following ? active->bytes[0] : record->lookup.track;
        const uint8_t sector = wait ? target->sector : following ? active->bytes[1] : record->lookup.sector;
        if (track != 0) {
            const uint8_t dirty =
                (record->active ^ (following ? 1u : 0u)) == 0 ? DOS_REL_DIRTY_FIRST : DOS_REL_DIRTY_FOLLOWING;
            vet(!(state->rel_write & dirty), "REL positioning must not overwrite an owned dirty page");
            record->lookup.media_result = read_sector(unit, media, state->media, track, sector, target->bytes);
            target->track = track;
            target->sector = sector;
            target->resident = record->lookup.media_result == DOS_MEDIA_OK;
            target->failed = !target->resident;
            if (target->failed && (!following || (record->lookup.media_result != DOS_MEDIA_IO_ERROR &&
                                                  record->lookup.media_result != DOS_MEDIA_RANGE))) {
                state->failed = true;
                unit->selected_drive = state->media.slot;
                dos_status(unit, state->rel_model, DOS_STATUS_READ_ERROR, track, sector);
                return;
            }
        }
        record->phase = phase == DOS_REL_RECORD_POSITION_WAIT_OTHER  ? DOS_REL_RECORD_POSITION_OTHER
                        : phase == DOS_REL_RECORD_POSITION_WAIT_COLD ? DOS_REL_RECORD_POSITION_COLD
                        : following                                  ? DOS_REL_RECORD_POSITION_READY
                                                                     : DOS_REL_RECORD_POSITION_FOLLOWING;
        return;
    }
    record->pointer = record->lookup.address.offset;
    record->following_failed = unit->buffers[state->buffers[record->active ^ 1u]].failed;
    record->following = !record->following_failed;
    record->phase = DOS_REL_RECORD_FOLLOWING;
    dos_rel_record_prepare_cached(record, media, unit->buffers[state->buffers[0]].bytes,
                                  unit->buffers[state->buffers[1]].bytes);
    rel_read_state(unit, state);
}

// Keep native missing-byte preparation separate from actual error-50 GET.
static void rel_read_state(dos_unit_t* const unit, dos_channel_t* const channel) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/rel3
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/rel3
    //
    // No direct ROM entry: expose RDREL/RD05's prepared-byte state as host
    // readiness. Missing CR/EOI remains readable without setting error 50 until
    // an actual GET. Host storage and unsupported traversal errors are separate.
    const dos_rel_record_result_t result = channel->rel.record.result;
    if (result == DOS_REL_RECORD_NEEDS_LINK && (channel->rel_write & DOS_REL_WRITE_FINISHED)) {
        // An owned window stops before an uncached native NRBUF job.
        // Preserve its status and ownership instead of inventing syntax 30.
        channel->ready = false;
        channel->failed = false;
        return;
    }
    channel->ready = (result == DOS_REL_RECORD_READY || result == DOS_REL_RECORD_MISSING) &&
                     !(channel->rel_write & DOS_REL_WRITE_EOI);
    channel->failed =
        result == DOS_REL_RECORD_FAILED || result == DOS_REL_RECORD_NO_INDEX || result == DOS_REL_RECORD_NEEDS_LINK;
    if (result == DOS_REL_RECORD_FAILED) {
        // SETJOB reports 66 for out-of-range links; host I/O/lifetime faults use 23.
        unit->selected_drive = channel->media.slot;
        if (channel->rel.record.lookup.media_result == DOS_MEDIA_RANGE) {
            const dos_buffer_t* bad = &unit->buffers[channel->buffers[channel->rel.record.active]];
            if (!bad->failed) {
                const dos_buffer_t* const alt = &unit->buffers[channel->buffers[channel->rel.record.active ^ 1u]];
                bad = alt->failed ? alt : &unit->buffers[channel->buffers[2]];
            }
            dos_status(unit, channel->rel_model, DOS_STATUS_ILLEGAL_TRACK_SECTOR, bad->track, bad->sector);
        } else {
            dos_status(unit, channel->rel_model, DOS_STATUS_READ_ERROR, 0, 0);
        }
    } else if (result == DOS_REL_RECORD_NO_INDEX || result == DOS_REL_RECORD_NEEDS_LINK) {
        // Unsupported index traversal or unowned NRBUF is a host boundary.
        // Do not turn either into an invented native missing-record error.
        unit->selected_drive = channel->media.slot;
        dos_status(unit, channel->rel_model, DOS_STATUS_SYNTAX, 0, 0);
    }
}

// Prepare STRDBL's directory-linked pages, the small-file side root, then RD40.
static void rel_open_work(dos_unit_t* const unit, dos_media_bank_t* const media, dos_channel_t* const channel) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/opchnl
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/opchnl
    //
    // OPNRCH uses STRDBL before the side READ. OR21 retains an 8250 super
    // root without reading it, then OROW enters RD40. Host phases retain an
    // unused alternate's failure rather than turning prefetch into an OPEN error.
    dos_rel_record_t* const record = &channel->rel.record;
    const bool data = record->phase == DOS_REL_RECORD_OPEN_DATA;
    const bool following = record->phase == DOS_REL_RECORD_OPEN_FOLLOWING;
    if (data || following || channel->rel_model != DOS_MODEL_8250) {
        const dos_buffer_t* const first = &unit->buffers[channel->buffers[0]];
        dos_buffer_t* const target = &unit->buffers[channel->buffers[data ? 0 : following ? 1 : 2]];
        const uint8_t track = data ? record->lookup.track : following ? first->bytes[0] : channel->rel_root_track;
        const uint8_t sector = data ? record->lookup.sector : following ? first->bytes[1] : channel->rel_root_sector;
        const dos_media_result_t result = read_sector(unit, media, channel->media, track, sector, target->bytes);
        target->track = track;
        target->sector = sector;
        target->resident = result == DOS_MEDIA_OK;
        target->failed = !target->resident;
        if (result != DOS_MEDIA_OK || !record->following_failed) {
            record->lookup.media_result = result;
        }
        if (result != DOS_MEDIA_OK && !(following && (result == DOS_MEDIA_IO_ERROR || result == DOS_MEDIA_RANGE))) {
            record->result = DOS_REL_RECORD_FAILED;
            return;
        }
        if (data) {
            record->phase = target->bytes[0] != 0 ? DOS_REL_RECORD_OPEN_FOLLOWING : DOS_REL_RECORD_OPEN_SIDE;
            return;
        }
        if (following) {
            record->following = target->resident;
            record->following_failed = target->failed;
            record->phase = DOS_REL_RECORD_OPEN_SIDE;
            return;
        }
    }

    // OROW starts at pointer zero, NR two and raw count zero. NXTREC chooses
    // byte two and advances NR without replacing the directory's data link.
    record->result = DOS_REL_RECORD_END;
    record->phase = DOS_REL_RECORD_FOLLOWING;
    channel->rel.number = 1;
    dos_rel_record_next(record, media, unit->buffers[channel->buffers[0]].bytes,
                        unit->buffers[channel->buffers[1]].bytes);
}

// Execute OW20/OWBREL/OW21 without adding a fourth page or replaying allocations.
static void rel_create_work(dos_unit_t* const unit, dos_media_bank_t* const media, dos_channel_t* const state) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/opchnl
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/opchnl
    //
    // OPNWCH/OW20 writes the initial side, OWBREL adds the 8250 super page,
    // and OW21 uses NULBUF/NULLNK before OROW. Host phases retain allocation
    // and WRITE boundaries so retries do not allocate another side or super.
    dos_rel_record_t* const record = &state->rel.record;
    dos_media_ref_t current;
    if (dos_media_reference(media, state->media.unit, state->media.slot, &current) != DOS_MEDIA_OK ||
        current.identity != state->media.identity) {
        record->lookup.media_result = DOS_MEDIA_STALE;
        record->result = DOS_REL_RECORD_FAILED;
        state->failed = true;
        unit->selected_drive = state->media.slot;
        dos_status(unit, state->rel_model, DOS_STATUS_WRITE_ERROR, 0, 0);
        return;
    }
    dos_buffer_t* const data = &unit->buffers[state->buffers[0]];
    dos_buffer_t* const side = &unit->buffers[state->buffers[2]];
    const uint8_t selected = unit->selected_drive;
    unit->selected_drive = state->media.slot;
    if (record->phase == DOS_REL_RECORD_CREATE_SIDE) {
        uint8_t track = data->track, sector = data->sector;
        if (!allocate_sector(unit, media, state->media, &track, &sector, false)) {
            state->failed = true;
            return;
        }
        state->rel_root_track = side->track = track;
        state->rel_root_sector = side->sector = sector;
        side->bytes[1] = DOS_REL_POINTER_OFFSET + 1u;
        side->bytes[3] = record->size;
        side->bytes[DOS_REL_SIDE_TABLE_OFFSET] = track;
        side->bytes[DOS_REL_SIDE_TABLE_OFFSET + 1u] = sector;
        side->bytes[DOS_REL_POINTER_OFFSET] = data->track;
        side->bytes[DOS_REL_POINTER_OFFSET + 1u] = data->sector;
        record->phase = DOS_REL_RECORD_CREATE_SIDE_WRITE;
    } else if (record->phase == DOS_REL_RECORD_CREATE_SUPER) {
        const uint8_t first_track = state->rel_root_track, first_sector = state->rel_root_sector;
        // JNXTTS reloads GETHDR from the active data page, not the side job.
        uint8_t track = data->track, sector = data->sector;
        if (!allocate_sector(unit, media, state->media, &track, &sector, false)) {
            state->failed = true;
            return;
        }
        // OWBREL reuses the side page for the super sector, not another cache.
        memset(side->bytes, 0, DISKIMAGE_SECTOR_SIZE);
        side->bytes[0] = side->bytes[DOS_REL_GROUP_TABLE_OFFSET] = first_track;
        side->bytes[1] = side->bytes[DOS_REL_GROUP_TABLE_OFFSET + 1u] = first_sector;
        side->bytes[DOS_REL_SIDE_NUMBER_OFFSET] = DOS_REL_GROUP_SUPER;
        state->rel_root_track = side->track = track;
        state->rel_root_sector = side->sector = sector;
        record->phase = DOS_REL_RECORD_CREATE_SUPER_WRITE;
    } else if (record->phase == DOS_REL_RECORD_CREATE_SIDE_WRITE ||
               record->phase == DOS_REL_RECORD_CREATE_SUPER_WRITE) {
        if (!write_sector(unit, media, state->media, side->track, side->sector, side->bytes)) {
            state->failed = true;
            return;
        }
        side->resident = true;
        side->failed = false;
        const bool super = record->phase == DOS_REL_RECORD_CREATE_SUPER_WRITE;
        state->rel_group = super ? DOS_REL_GROUP_SUPER : DOS_REL_GROUP_NONE;
        record->phase =
            !super && state->rel_model == DOS_MODEL_8250 ? DOS_REL_RECORD_CREATE_SUPER : DOS_REL_RECORD_CREATE_DATA;
    } else if (record->phase == DOS_REL_RECORD_CREATE_DATA) {
        if (record->size == 0) {
            // Both selected ROMs loop in NULBUF:NB20 at NR=2 for RS=0.
            // Keep that unit pending without hanging the MCU's other units.
            memset(data->bytes + DISKIMAGE_SECTOR_LINK_SIZE, 0, DISKIMAGE_SECTOR_SIZE - DISKIMAGE_SECTOR_LINK_SIZE);
            data->bytes[DISKIMAGE_SECTOR_LINK_SIZE] = UINT8_MAX;
            record->next = DISKIMAGE_SECTOR_LINK_SIZE;
            return;
        }
        // OW21 seeds NR with -RS. NULLNK stores NR-1, not a generic length.
        record->next = dos_rel_fill(data->bytes, record->size, (uint8_t)(0u - record->size));
        data->bytes[0] = 0;
        data->bytes[1] = (uint8_t)(record->next - 1u);
        if (!write_sector(unit, media, state->media, data->track, data->sector, data->bytes)) {
            state->failed = true;
            return;
        }
        data->resident = true;
        data->failed = false;
        record->phase = DOS_REL_RECORD_CREATE_MAP;
    } else if (record->phase == DOS_REL_RECORD_CREATE_MAP) {
        // Both DOS 2.7 opchnl:OW21 and the 4040 revision-2 opchnl:185 overlay
        // invoke MAPOUT before OROW (unlike the unmodified 4040r1 listing).
        if (!flush_bam(unit, media, &unit->bam[state->media.slot])) {
            state->failed = true;
            return;
        }
        record->phase = DOS_REL_RECORD_CREATE_READY;
    } else {
        vet(record->phase == DOS_REL_RECORD_CREATE_READY, "REL creation requires its retained job");
        record->next = DISKIMAGE_SECTOR_LINK_SIZE;
        record->result = DOS_REL_RECORD_END;
        record->phase = DOS_REL_RECORD_FOLLOWING;
        state->rel.number = 1;
        dos_rel_record_next(record, media, data->bytes, unit->buffers[state->buffers[1]].bytes);
        rel_read_state(unit, state);
    }
    unit->selected_drive = selected;
}

// Await an existing page job without silently resubmitting a failed READ.
static bool rel_growth_wait(dos_unit_t* const unit, dos_channel_t* const state) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/addrel
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/addrel
    //
    // No direct ROM entry: expose ADDREL's DBLBUF/WATJOB result for an
    // already-selected page. A failed host READ needs explicit refill retry,
    // not another descriptor swap or optimistic use of stale payload.
    const dos_buffer_t* const buffer = &unit->buffers[state->buffers[state->rel.record.active]];
    if (!buffer->failed) {
        return true;
    }
    state->failed = true;
    dos_status(unit, state->rel_model, DOS_STATUS_READ_ERROR, buffer->track, buffer->sector);
    return false;
}

// Service one ADDREL/NEWSS decision or job with the same three owned pages.
static void rel_growth_step(dos_unit_t* const unit, dos_media_bank_t* const media, const uint8_t channel) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/addrel
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/newss
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/addrel
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/newss
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/rename
    //
    // ADDREL/ADRELS starts at SSEND/POSBUF, ADDR1 preflights growth, and
    // NEWSS updates side links. DOS 2.7 COPY:CYEXT instead supplies its source
    // endpoint to ADDR1. Host phases retain all three pages and committed jobs.
    dos_channel_t* const state = &unit->channels[channel];
    dos_rel_record_t* const record = &state->rel.record;
    dos_rel_growth_t* const growth = &record->growth;
    dos_buffer_t* const data = &unit->buffers[state->buffers[record->active]];
    dos_buffer_t* const side = &unit->buffers[state->buffers[2]];
    const uint8_t dirty = record->active == 0 ? DOS_REL_DIRTY_FIRST : DOS_REL_DIRTY_FOLLOWING;
    const uint8_t phase = state->closing;
    if (phase == DOS_GROW_REL_END) {
        if (record->result == DOS_REL_RECORD_PENDING) {
            rel_position_index_work(unit, media, state);
            return;
        }
        vet(record->result == DOS_REL_RECORD_MISSING, "REL growth requires completed SSEND");
        record->lookup.track = side->bytes[record->lookup.address.index];
        record->lookup.sector = side->bytes[(uint8_t)(record->lookup.address.index + 1u)];
        record->result = DOS_REL_RECORD_PENDING;
        record->phase = DOS_REL_RECORD_POSITION_MATCH;
        state->closing = DOS_GROW_REL_POSITION_END;
        return;
    }
    if (phase == DOS_GROW_REL_POSITION_END) {
        if (record->phase != DOS_REL_RECORD_POSITION_READY) {
            rel_position_work(unit, media, channel);
        } else {
            // ADRELS calls POSBUF, not POSITN/NXOUT on the last record.
            record->position = 0;
            state->closing = DOS_GROW_REL_START;
        }
        return;
    }
    if (phase == DOS_GROW_REL_START) {
        // Preserve the leaf planner's native byte borrowing and sign loops.
        // CYEXT's endpoint is not a normal record-number/FNDREL calculation.
        const dos_rel_address_t last = record->lookup.address;
        const dos_rel_address_t copy_end = {
            .group = unit->copy.end_group,
            .side = unit->copy.end_side,
            .index = unit->copy.end_index,
        };
        const dos_rel_growth_plan_t plan =
            unit->command == DOS_COMMAND_COPY && unit->copy.phase == DOS_COPY_REL_EXTEND
                ? dos_rel_growth_plan_at(state->rel_model, copy_end, record->size, last.group, last.side, last.index)
                : dos_rel_growth_plan(state->rel_model, state->rel.number, record->size, last.group, last.side,
                                      last.index);
        uint16_t available;
        if (!free_blocks(unit, media, state->media, &available)) {
            record->lookup.media_result = DOS_MEDIA_IO_ERROR;
            state->failed = true;
            return;
        }
        if (plan.too_large || plan.blocks > available) {
            state->rel.input_phase = DOS_REL_INPUT_IDLE;
            state->failed = true;
            dos_status(unit, state->rel_model, DOS_STATUS_FILE_TOO_LARGE, 0, 0);
            return;
        }
        if (state->rel_model == DOS_MODEL_8250 && plan.blocks == 0) {
            record->result = DOS_REL_RECORD_READY;
            record->phase = DOS_REL_RECORD_FOLLOWING;
            state->closing = DOS_CLOSE_DATA;
            return;
        }
        *growth = (dos_rel_growth_t){
            .media = state->media,
            .side = last.side,
            .pointer = (uint8_t)(last.index + DISKIMAGE_SECTOR_LINK_SIZE),
            .group = last.group,
            .target_side = plan.address.side,
            .target_index = plan.address.index,
            .target_group = plan.address.group,
        };
        record->next = (uint8_t)(data->bytes[1] + 1u);
        record->phase = DOS_REL_RECORD_FOLLOWING;
        state->closing = plan.blocks == 1 ? DOS_GROW_REL_LINK_LAST : DOS_GROW_REL_LINK;
        return;
    }
    if (phase == DOS_GROW_REL_LINK || phase == DOS_GROW_REL_LINK_LAST || phase == DOS_GROW_REL_NEXT_ALLOCATE ||
        phase == DOS_GROW_REL_SIDE_ALLOCATE) {
        // Save NXTTS once, then advance the phase before a later WRITE.
        // Allocation failure retains this owner rather than rolling back peers.
        uint8_t track = data->track, sector = data->sector;
        if (!allocate_sector(unit, media, state->media, &track, &sector, false)) {
            state->failed = true;
            return;
        }
        growth->track = track;
        growth->sector = sector;
        if (phase == DOS_GROW_REL_SIDE_ALLOCATE) {
            record->active ^= 1u;
            state->closing = DOS_GROW_REL_SIDE_SCRUB;
        } else {
            data->bytes[0] = track;
            data->bytes[1] = sector;
            state->rel_write |= dirty;
            rel_write_result(unit, state);
            state->closing = phase == DOS_GROW_REL_LINK_LAST       ? DOS_GROW_REL_LAST_SELECT
                             : phase == DOS_GROW_REL_NEXT_ALLOCATE ? DOS_GROW_REL_NEXT_FILL
                                                                   : DOS_GROW_REL_OLD_WRITE;
        }
        return;
    }
    if (phase == DOS_GROW_REL_NEXT_SELECT || phase == DOS_GROW_REL_LAST_SELECT) {
        record->active ^= 1u;
        state->closing = phase == DOS_GROW_REL_LAST_SELECT ? DOS_GROW_REL_LAST_WAIT : DOS_GROW_REL_NEXT_WAIT;
        return;
    }
    if (phase == DOS_GROW_REL_NEXT_WAIT || phase == DOS_GROW_REL_LAST_WAIT) {
        if (!rel_growth_wait(unit, state)) {
            return;
        }
        vet(!(state->rel_write & dirty), "REL growth must not replace dirty inactive data");
        const dos_buffer_t* const previous = &unit->buffers[state->buffers[record->active ^ 1u]];
        data->track = previous->bytes[0];
        data->sector = previous->bytes[1];
        data->resident = true;
        state->closing = phase == DOS_GROW_REL_LAST_WAIT ? DOS_GROW_REL_LAST_FILL : DOS_GROW_REL_NEXT_ALLOCATE;
        return;
    }
    if (phase == DOS_GROW_REL_NEXT_FILL || phase == DOS_GROW_REL_LAST_FILL) {
        record->next = dos_rel_fill(data->bytes, record->size, record->next);
        if (phase == DOS_GROW_REL_LAST_FILL) {
            data->bytes[0] = 0;
            data->bytes[1] = (uint8_t)(record->next - 1u);
        }
        state->rel_write |= dirty;
        rel_write_result(unit, state);
        state->closing = DOS_GROW_REL_DATA_WRITE;
        return;
    }
    if (phase == DOS_GROW_REL_OLD_WRITE || phase == DOS_GROW_REL_DATA_WRITE) {
        if (rel_write_page(unit, media, channel, record->active, &state->rel_write)) {
            state->closing = phase == DOS_GROW_REL_OLD_WRITE ? DOS_GROW_REL_NEXT_SELECT : DOS_GROW_REL_INDEX;
        }
        return;
    }
    if (phase == DOS_GROW_REL_INDEX) {
        if (growth->pointer == 0) {
            state->closing = DOS_GROW_REL_SIDE_ALLOCATE;
        } else {
            side->bytes[growth->pointer] = data->track;
            side->bytes[(uint8_t)(growth->pointer + 1u)] = data->sector;
            growth->pointer += DISKIMAGE_SECTOR_LINK_SIZE;
            state->closing = DOS_GROW_REL_DECIDE;
        }
        return;
    }
    if (phase == DOS_GROW_REL_DECIDE) {
        if (data->bytes[0] != 0 && ((state->rel_model == DOS_MODEL_8250 && growth->group < growth->target_group) ||
                                    growth->side != growth->target_side || growth->pointer <= growth->target_index)) {
            state->closing = growth->side == growth->target_side && growth->pointer == growth->target_index &&
                                     (state->rel_model != DOS_MODEL_8250 || growth->group >= growth->target_group)
                                 ? DOS_GROW_REL_LAST_SELECT
                                 : DOS_GROW_REL_NEXT_SELECT;
        } else {
            side->bytes[0] = 0;
            side->bytes[1] = (uint8_t)(growth->pointer - 1u);
            state->closing = DOS_GROW_REL_INDEX_WRITE;
        }
        return;
    }
    if (phase == DOS_GROW_REL_SIDE_SCRUB) {
        // NEWSS borrows the inactive data page only after DBLBUF/SCRUB.
        // Within a group copy its header/table, at a new 8250 group start fresh.
        if (!rel_growth_wait(unit, state)) {
            return;
        }
        if (state->rel_write & dirty) {
            rel_write_page(unit, media, channel, record->active, &state->rel_write);
            return;
        }
        memset(data->bytes, 0, DISKIMAGE_SECTOR_SIZE);
        const bool group = state->rel_model == DOS_MODEL_8250 && growth->side >= DOS_REL_SIDE_COUNT - 1u;
        if (!group) {
            memcpy(data->bytes, side->bytes, DOS_REL_POINTER_OFFSET);
        }
        const uint8_t number = group ? 0 : (uint8_t)(side->bytes[DOS_REL_SIDE_NUMBER_OFFSET] + 1u);
        data->bytes[0] = 0;
        data->bytes[1] = DOS_REL_POINTER_OFFSET + 1u;
        data->bytes[DOS_REL_SIDE_NUMBER_OFFSET] = number;
        data->bytes[3] = record->size;
        data->bytes[(uint8_t)(DOS_REL_SIDE_TABLE_OFFSET + 2u * number)] = growth->track;
        data->bytes[(uint8_t)(DOS_REL_SIDE_TABLE_OFFSET + 2u * number + 1u)] = growth->sector;
        data->track = growth->track;
        data->sector = growth->sector;
        data->resident = true;
        state->rel_write |= dirty;
        state->closing = DOS_GROW_REL_SIDE_WRITE;
        return;
    }
    if (phase == DOS_GROW_REL_SIDE_WRITE) {
        if (!rel_write_page(unit, media, channel, record->active, &state->rel_write)) {
            return;
        }
        // NS20 transfers descriptors, not payload copies. The old side page
        // becomes data scratch and the initialized data page becomes SS.
        const uint8_t old_side = state->buffers[2];
        state->buffers[2] = state->buffers[record->active];
        state->buffers[record->active] = old_side;
        dos_buffer_t* const previous = &unit->buffers[old_side];
        previous->bytes[0] = growth->track;
        previous->bytes[1] = growth->sector;
        const uint8_t number = data->bytes[DOS_REL_SIDE_NUMBER_OFFSET];
        growth->pointer = DOS_REL_SIDE_TABLE_OFFSET + 2u * number - DISKIMAGE_SECTOR_LINK_SIZE;
        if (number != 0 || state->rel_model != DOS_MODEL_8250 || growth->side < DOS_REL_SIDE_COUNT - 1u) {
            previous->bytes[(uint8_t)(DOS_REL_SIDE_TABLE_OFFSET + 2u * number)] = growth->track;
            previous->bytes[(uint8_t)(DOS_REL_SIDE_TABLE_OFFSET + 2u * number + 1u)] = growth->sector;
            growth->pointer -= DISKIMAGE_SECTOR_LINK_SIZE;
        }
        state->rel_write |= dirty;
        state->closing = DOS_GROW_REL_SIDE_OLD_WRITE;
        return;
    }
    if (phase == DOS_GROW_REL_SIDE_OLD_WRITE) {
        if (!rel_write_page(unit, media, channel, record->active, &state->rel_write)) {
            return;
        }
        if (state->rel_model == DOS_MODEL_8250 && growth->side >= DOS_REL_SIDE_COUNT - 1u) {
            record->active ^= 1u;
            state->closing = DOS_GROW_REL_SUPER_READ;
        } else if (growth->pointer >= DOS_REL_SIDE_TABLE_OFFSET - 1u) {
            state->closing = DOS_GROW_REL_SIDE_PREVIOUS;
        } else {
            record->active ^= 1u;
            growth->side = side->bytes[DOS_REL_SIDE_NUMBER_OFFSET];
            growth->pointer = DOS_REL_POINTER_OFFSET;
            state->closing = DOS_GROW_REL_INDEX;
        }
        return;
    }
    if (phase == DOS_GROW_REL_SUPER_READ || phase == DOS_GROW_REL_GROUP_READ || phase == DOS_GROW_REL_SIDE_PREVIOUS ||
        phase == DOS_GROW_REL_SIDE_REFILL || phase == DOS_GROW_REL_NEXT_REFILL || phase == DOS_GROW_REL_LAST_REFILL ||
        phase == DOS_GROW_REL_REPOSITION_REFILL) {
        // NS40/NS50 patch earlier side tables. At an 8250 group seam, reuse
        // the side page for the super update, then reload the new group.
        // Failed host reads retain their physical header for an exact retry.
        const bool super = phase == DOS_GROW_REL_SUPER_READ, group = phase == DOS_GROW_REL_GROUP_READ;
        dos_buffer_t* const target = super || group ? side : data;
        const bool previous = phase == DOS_GROW_REL_SIDE_PREVIOUS;
        const uint8_t track = super                         ? state->rel_root_track
                              : group                       ? growth->track
                              : previous && !target->failed ? data->bytes[growth->pointer]
                                                            : target->track;
        const uint8_t sector = super                         ? state->rel_root_sector
                               : group                       ? growth->sector
                               : previous && !target->failed ? data->bytes[(uint8_t)(growth->pointer + 1u)]
                                                             : target->sector;
        unit->buffer_writes &= (uint16_t)~remember_buffer_drive(unit, state->media, target->bytes);
        if (super || group) {
            state->rel_group = DOS_REL_GROUP_NONE;
        }
        const dos_media_result_t result = read_sector(unit, media, state->media, track, sector, target->bytes);
        record->lookup.media_result = result;
        target->track = track;
        target->sector = sector;
        target->resident = result == DOS_MEDIA_OK;
        target->failed = !target->resident;
        if (target->failed) {
            state->failed = true;
            dos_status(unit, state->rel_model, DOS_STATUS_READ_ERROR, track, sector);
            return;
        }
        if (super) {
            ++growth->group;
            const uint8_t offset = DOS_REL_GROUP_TABLE_OFFSET + 2u * growth->group;
            side->bytes[offset] = growth->track;
            side->bytes[(uint8_t)(offset + 1u)] = growth->sector;
            state->closing = DOS_GROW_REL_SUPER_WRITE;
        } else if (group) {
            state->rel_group = growth->group;
            growth->side = side->bytes[DOS_REL_SIDE_NUMBER_OFFSET];
            growth->pointer = DOS_REL_POINTER_OFFSET;
            state->closing = DOS_GROW_REL_INDEX;
        } else if (previous) {
            const uint8_t offset = DOS_REL_SIDE_TABLE_OFFSET + 2u * side->bytes[DOS_REL_SIDE_NUMBER_OFFSET];
            data->bytes[offset] = growth->track;
            data->bytes[(uint8_t)(offset + 1u)] = growth->sector;
            growth->pointer -= DISKIMAGE_SECTOR_LINK_SIZE;
            state->rel_write |= dirty;
            state->closing = DOS_GROW_REL_SIDE_OLD_WRITE;
        } else {
            state->closing = phase == DOS_GROW_REL_SIDE_REFILL   ? DOS_GROW_REL_SIDE_SCRUB
                             : phase == DOS_GROW_REL_NEXT_REFILL ? DOS_GROW_REL_NEXT_WAIT
                             : phase == DOS_GROW_REL_LAST_REFILL ? DOS_GROW_REL_LAST_WAIT
                                                                 : DOS_GROW_REL_REPOSITION;
        }
        return;
    }
    if (phase == DOS_GROW_REL_SUPER_WRITE || phase == DOS_GROW_REL_INDEX_WRITE) {
        if (!write_sector(unit, media, state->media, side->track, side->sector, side->bytes)) {
            state->failed = true;
            return;
        }
        if (phase == DOS_GROW_REL_SUPER_WRITE) {
            state->rel_group = DOS_REL_GROUP_SUPER;
            state->closing = DOS_GROW_REL_GROUP_READ;
        } else {
            state->closing = DOS_GROW_REL_MAP;
        }
        return;
    }
    if (phase == DOS_GROW_REL_MAP) {
        // ADDREL persists allocation before returning through POSITN.
        // Keep this BAM boundary separate from host backing-store durability.
        if (!flush_bam(unit, media, &unit->bam[state->media.slot])) {
            state->failed = true;
            return;
        }
        record->active ^= 1u;
        state->closing = DOS_GROW_REL_REPOSITION;
        return;
    }
    if (phase == DOS_GROW_REL_REPOSITION) {
        if (!rel_growth_wait(unit, state)) {
            return;
        }
        record->lookup = (dos_rel_lookup_t){
            .media = state->media,
            .address = dos_rel_address(state->rel_model, state->rel.number, record->size, 0),
            .result = DOS_REL_LOOKUP_PENDING,
            .super = state->rel_model == DOS_MODEL_8250,
        };
        record->phase = DOS_REL_RECORD_POSITION_INDEX;
        state->closing = DOS_GROW_REL_POSITION;
        return;
    }
    vet(phase == DOS_GROW_REL_POSITION, "REL growth requires its retained job");
    if (record->result == DOS_REL_RECORD_PENDING) {
        rel_position_work(unit, media, channel);
    } else {
        if (record->result == DOS_REL_RECORD_MISSING) {
            dos_status(unit, state->rel_model, DOS_STATUS_NO_RECORD, 0, 0);
        }
        state->closing = DOS_CLOSE_DATA;
    }
}

// Guard every continuation against replacement media and retire read readiness.
static void rel_growth_work(dos_unit_t* const unit, dos_media_bank_t* const media, const uint8_t channel) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/addrel
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/addrel
    //
    // No direct ROM entry: wrap one cooperative ADDREL step with a captured
    // mount-generation guard. Preserve the prior drive on success, but select
    // this owner for errors without releasing its dirty pages or allocations.
    dos_channel_t* const state = &unit->channels[channel];
    dos_media_ref_t current;
    const uint8_t selected = unit->selected_drive;
    unit->selected_drive = state->media.slot;
    if (dos_media_reference(media, state->media.unit, state->media.slot, &current) != DOS_MEDIA_OK ||
        current.identity != state->media.identity) {
        state->rel.record.lookup.media_result = DOS_MEDIA_STALE;
        state->rel.record.result = DOS_REL_RECORD_FAILED;
        state->failed = true;
        dos_status(unit, state->rel_model, DOS_STATUS_WRITE_ERROR, 0, 0);
    } else {
        rel_growth_step(unit, media, channel);
    }
    state->ready = false;
    if (!state->failed) {
        unit->selected_drive = selected;
    }
}

// Complete CLSREL without CLREC padding or ordinary MAPOUT union access.
static void rel_close_work(dos_unit_t* const unit, dos_media_bank_t* const media, const uint8_t index) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/close
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/close
    //
    // CLSREL uses SCRUB/DBLBUF/SSEND, without CLREC padding. Only 4040 always
    // CLSDIRs, while DOS 2.7 checks DYFILE. Host failure retention and the final
    // backing-store flush are adaptations, not native MAPOUT.
    dos_channel_t* const state = &unit->channels[index];
    dos_rel_record_t* const record = &state->rel.record;
    dos_media_ref_t current;
    if (dos_media_reference(media, state->media.unit, state->media.slot, &current) != DOS_MEDIA_OK ||
        current.identity != state->media.identity) {
        record->lookup.media_result = DOS_MEDIA_STALE;
        record->result = DOS_REL_RECORD_FAILED;
        state->failed = true;
        unit->selected_drive = state->media.slot;
        dos_status(unit, state->rel_model, DOS_STATUS_WRITE_ERROR, 0, 0);
        return;
    }
    if (state->closing == DOS_CLOSE_REL_SCRUB) {
        const uint8_t bit = record->active == 0 ? DOS_REL_DIRTY_FIRST : DOS_REL_DIRTY_FOLLOWING;
        if (state->rel_write & bit) {
            if (unit->command == DOS_COMMAND_CLOSE) {
                unit->selected_drive = state->media.slot;
            }
            rel_write_page(unit, media, index, record->active, &state->rel_write);
            return;
        }
        record->active ^= 1u;
        state->closing = DOS_CLOSE_REL_WAIT;
        return;
    }
    dos_buffer_t* const buffer = &unit->buffers[state->buffers[record->active]];
    if (state->closing == DOS_CLOSE_REL_REFILL) {
        if (unit->command == DOS_COMMAND_CLOSE) {
            unit->selected_drive = state->media.slot;
        }
        unit->buffer_writes &= (uint16_t)~remember_buffer_drive(unit, state->media, buffer->bytes);
        const dos_media_result_t result =
            read_sector(unit, media, state->media, buffer->track, buffer->sector, buffer->bytes);
        buffer->resident = result == DOS_MEDIA_OK;
        buffer->failed = !buffer->resident;
        state->closing = DOS_CLOSE_REL_WAIT;
    }
    if (state->closing == DOS_CLOSE_REL_WAIT) {
        if (buffer->failed) {
            state->failed = true;
            unit->selected_drive = state->media.slot;
            dos_status(unit, state->rel_model, DOS_STATUS_READ_ERROR, buffer->track, buffer->sector);
            return;
        }
        record->lookup.result = DOS_REL_LOOKUP_PENDING;
        record->result = DOS_REL_RECORD_PENDING;
        record->phase = DOS_REL_RECORD_POSITION_END;
        state->closing = DOS_CLOSE_REL_INDEX;
        return;
    }
    if (state->closing == DOS_CLOSE_REL_INDEX) {
        if (record->result == DOS_REL_RECORD_PENDING) {
            // IBOP selects the owner only when SSEND submits a side job.
            if (unit->command == DOS_COMMAND_CLOSE && (record->phase == DOS_REL_RECORD_POSITION_END_SUPER ||
                                                       record->phase == DOS_REL_RECORD_POSITION_END_GROUP ||
                                                       record->phase == DOS_REL_RECORD_POSITION_END_SIDE)) {
                unit->selected_drive = state->media.slot;
            }
            rel_position_index_work(unit, media, state);
            state->ready = false;
            return;
        }
        vet(record->result == DOS_REL_RECORD_MISSING, "REL CLOSE requires completed SSEND");
        // Recompute the native data/side/super count from SSEND's endpoint.
        // A clean DOS 2.7 REL leaves its directory entry untouched.
        state->blocks = dos_rel_blocks(state->rel_model, record->lookup.address.group, record->lookup.address.side,
                                       record->lookup.address.index);
        if (state->rel_model != DOS_MODEL_4040 && !(state->rel_write & DOS_REL_WRITE_MODIFIED)) {
            if (media->units[state->media.unit].slots[state->media.slot].dirty) {
                state->closing = DOS_CLOSE_REL_FLUSH;
            } else {
                free_channel(unit, index);
            }
        } else {
            state->closing = DOS_CLOSE_REL_DIRECTORY_READ;
        }
        return;
    }
    if (state->closing == DOS_CLOSE_REL_DIRECTORY_READ) {
        if (unit->command == DOS_COMMAND_CLOSE) {
            unit->selected_drive = state->media.slot;
        }
        unit->buffer_writes &= (uint16_t)~remember_buffer_drive(unit, state->media, buffer->bytes);
        const dos_media_result_t result =
            read_sector(unit, media, state->media, state->directory_track, state->directory_sector, buffer->bytes);
        buffer->track = state->directory_track;
        buffer->sector = state->directory_sector;
        buffer->resident = result == DOS_MEDIA_OK;
        buffer->failed = !buffer->resident;
        if (buffer->failed) {
            state->failed = true;
            unit->selected_drive = state->media.slot;
            dos_status(unit, state->rel_model, DOS_STATUS_READ_ERROR, buffer->track, buffer->sector);
            return;
        }
        uint8_t* const entry = buffer->bytes + state->directory_entry;
        // CLSDIR skips replacement/type edits for a REL with bit $20 set.
        // Otherwise CLSD5 retains the low nibble and sets the closed bit.
        if (!(entry[DOS_DIRECTORY_TYPE_OFFSET] & DOS_FILE_REPLACED_MASK)) {
            entry[DOS_DIRECTORY_TYPE_OFFSET] =
                (entry[DOS_DIRECTORY_TYPE_OFFSET] & DOS_FILE_TYPE_NIBBLE_MASK) | DOS_FILE_CLOSED_MASK;
        }
        entry[DOS_DIRECTORY_BLOCKS_LOW] = (uint8_t)state->blocks;
        entry[DOS_DIRECTORY_BLOCKS_HIGH] = (uint8_t)(state->blocks >> 8u);
        state->closing = DOS_CLOSE_REL_DIRECTORY_WRITE;
        return;
    }
    const uint8_t selected = unit->selected_drive;
    unit->selected_drive = state->media.slot;
    if (state->closing == DOS_CLOSE_REL_DIRECTORY_WRITE) {
        if (!write_sector(unit, media, state->media, buffer->track, buffer->sector, buffer->bytes)) {
            // A retry must reread the current directory, preserving peers
            // that committed after the failed host write.
            state->closing = DOS_CLOSE_REL_DIRECTORY_READ;
            state->failed = true;
            return;
        }
        state->closing = DOS_CLOSE_REL_FLUSH;
        unit->selected_drive = selected;
        return;
    }
    vet(state->closing == DOS_CLOSE_REL_FLUSH, "REL CLOSE requires its retained durability phase");
    // The host flush is additional durability policy, not native MAPOUT.
    if (!storage_error(unit, media, state->media, dos_media_flush_unit(media, state->media.unit), true, 0, 0)) {
        state->failed = true;
        return;
    }
    unit->selected_drive = selected;
    free_channel(unit, index);
}

// Complete RECORD only after its retained native index and data jobs.
static void record_work(dos_unit_t* const unit, dos_media_bank_t* const media) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/record
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/record
    //
    // RECORD:R50/R60 invokes RD05 for missing data, otherwise ENDCMD.
    // Missing 50 takes precedence over delayed position 51. The host command
    // can finish on a storage error while the channel retains retry ownership.
    dos_channel_t* const state = &unit->channels[unit->record_channel];
    if (!state->failed && state->rel.record.result == DOS_REL_RECORD_PENDING) {
        rel_work(unit, media);
    }
    if (state->failed) {
        // Storage failures finish the command, not the retained channel job.
        unit->command = DOS_COMMAND_IDLE;
        return;
    }
    if (state->rel.record.result == DOS_REL_RECORD_PENDING) {
        return;
    }
    unit->selected_drive = state->media.slot;
    if (state->rel.record.result == DOS_REL_RECORD_MISSING) {
        dos_status(unit, state->rel_model, DOS_STATUS_NO_RECORD, 0, 0);
    } else if (state->rel.record.lookup.address.overflow) {
        dos_status(unit, state->rel_model, DOS_STATUS_RECORD_OVERFLOW, 0, 0);
    } else {
        command_end(unit, state->rel_model);
    }
    unit->command = DOS_COMMAND_IDLE;
}

// Continue ordered CLOSE/CLSALL after its first REL owner entered CLSREL.
static void close_work(dos_unit_t* const unit, dos_media_bank_t* const media) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/close
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/close
    //
    // CLOSE/CLSALL visits one SA or all in descending order. SA 0/1 skips
    // ENDCMD, higher SAs finish with it. No direct ROM entry for this host
    // continuation around CLSREL, whose failed owner must remain allocated.
    (void)close_step(unit, media, unit->close.model, unit->close.secondary);
}

// Retain WRTREL's received byte until growth, page jobs and EOI complete.
static void rel_input_work(dos_unit_t* const unit, dos_media_bank_t* const media, const uint8_t index) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/rel2
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/rel2
    //
    // WRTREL retains DATA through WR60/ADDREL, then RELPUT and WR30/WR40.
    // No direct ROM entry for this host byte owner. Do not acknowledge another
    // input while growth, page handoff or the current EOI continuation owns it.
    dos_channel_t* const state = &unit->channels[index];
    dos_rel_reader_t* const rel = &state->rel;
    if (rel->input_phase == DOS_REL_INPUT_PUT) {
        if (rel->record.result == DOS_REL_RECORD_MISSING) {
            vet(dos_rel_channel_grow(unit, index), "REL input requires its missing-record growth owner");
            return;
        }
        if (state->access == DOS_ACCESS_READ || (state->rel_write & DOS_REL_WRITE_FINISHED)) {
            vet(dos_rel_channel_begin_write(unit, index), "REL input requires its retained writer window");
        }
        // WR50 drops excess non-EOI bytes. WR30 reports overflow only after
        // an excess EOI byte and the complete CLREC/RD40 continuation.
        rel->input_overflow = rel->record.result == DOS_REL_RECORD_FULL;
        if (!rel->input_overflow && !dos_rel_channel_put(unit, media, index, rel->input)) {
            return;
        }
        rel->input_phase = rel->input_eoi ? DOS_REL_INPUT_EOI : DOS_REL_INPUT_IDLE;
    } else if (rel->input_phase == DOS_REL_INPUT_EOI) {
        vet(dos_rel_channel_finish_write(unit, index, rel->input_overflow),
            "REL input EOI requires its completed store or overflow drop");
        rel->input_phase = DOS_REL_INPUT_FINISH;
    } else {
        vet(rel->input_phase == DOS_REL_INPUT_FINISH && (state->rel_write & DOS_REL_WRITE_FINISHED),
            "REL input completion requires finished native RD40");
        rel->input_phase = DOS_REL_INPUT_IDLE;
    }
}

// Service one channel cursor without aliasing the ordered command-work union.
static void rel_work(dos_unit_t* const unit, dos_media_bank_t* const media) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/rel1
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/rel2
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/rel1
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/rel2
    //
    // No direct ROM entry: serialize native REL jobs through per-channel
    // continuations instead of the unit's tagged command-work union. Service
    // one runnable owner per call, leaving failed owners for explicit retry.
    // This bounded host scheduler does not reproduce controller concurrency.
    for (unsigned int index = 0; index < DOS_FILE_CHANNEL_COUNT; ++index) {
        dos_channel_t* const channel = &unit->channels[index];
        if (channel->allocated && channel->file_type == DISKIMAGE_FTYPE_REL && !channel->failed &&
            rel_growth_pending(channel)) {
            rel_growth_work(unit, media, index);
            return;
        }
        if (channel->allocated && channel->file_type == DISKIMAGE_FTYPE_REL && !channel->failed &&
            rel_close_pending(channel)) {
            rel_close_work(unit, media, index);
            return;
        }
        if (channel->allocated && channel->file_type == DISKIMAGE_FTYPE_REL && !channel->failed &&
            rel_position_pending(channel)) {
            rel_position_work(unit, media, index);
            return;
        }
        if (channel->allocated && channel->file_type == DISKIMAGE_FTYPE_REL && channel->access == DOS_ACCESS_READ &&
            !channel->failed && rel_nrbuf_pending(channel)) {
            rel_nrbuf_work(unit, media, channel);
            return;
        }
        if (rel_write_pending(channel)) {
            rel_write_work(unit, media, index);
            return;
        }
        if (channel->allocated && channel->file_type == DISKIMAGE_FTYPE_REL && !channel->failed &&
            channel->rel.input_phase != DOS_REL_INPUT_IDLE && channel->rel.record.result != DOS_REL_RECORD_PENDING) {
            rel_input_work(unit, media, index);
            return;
        }
        if (!channel->allocated || channel->file_type != DISKIMAGE_FTYPE_REL || channel->failed ||
            channel->rel.record.result != DOS_REL_RECORD_PENDING || (channel->rel_write & DOS_REL_WRITE_FINISHED)) {
            continue;
        }
        const dos_rel_record_t* const record = &channel->rel.record;
        if (rel_create_pending(channel)) {
            rel_create_work(unit, media, channel);
            return;
        }
        if (record->phase >= DOS_REL_RECORD_OPEN_DATA && record->phase <= DOS_REL_RECORD_OPEN_SIDE) {
            rel_open_work(unit, media, channel);
            rel_read_state(unit, channel);
            return;
        }
        dos_buffer_t* target = NULL;
        uint8_t track = 0, sector = 0;
        if (record->phase != DOS_REL_RECORD_INDEX) {
            const bool following = record->phase == DOS_REL_RECORD_FOLLOWING;
            const dos_buffer_t* const active = &unit->buffers[channel->buffers[record->active]];
            target = &unit->buffers[channel->buffers[record->active ^ (following ? 1u : 0u)]];
            track = following ? active->bytes[0] : record->lookup.track;
            sector = following ? active->bytes[1] : record->lookup.sector;
            unit->buffer_writes &= (uint16_t)~remember_buffer_drive(unit, channel->media, target->bytes);
        } else {
            target = &unit->buffers[channel->buffers[2]];
            track = record->lookup.track;
            sector = record->lookup.sector;
            unit->buffer_writes &= (uint16_t)~remember_buffer_drive(unit, channel->media, target->bytes);
        }
        const bool index = record->phase == DOS_REL_RECORD_INDEX;
        const uint8_t lookup_phase = record->lookup.phase;
        dos_rel_record_step(&channel->rel.record, media, unit->buffers[channel->buffers[2]].bytes,
                            unit->buffers[channel->buffers[0]].bytes, unit->buffers[channel->buffers[1]].bytes);
        if (target != NULL) {
            // Preserve each job's header independently of the record's index
            // cursor. Failed prefetch bytes must never become resident data.
            target->track = track;
            target->sector = sector;
            target->resident = record->lookup.media_result == DOS_MEDIA_OK;
            target->failed = !target->resident;
        }
        if (index && channel->rel_model == DOS_MODEL_8250) {
            channel->rel_group = record->lookup.media_result != DOS_MEDIA_OK ? DOS_REL_GROUP_NONE
                                 : lookup_phase == DOS_REL_LOOKUP_ROOT       ? DOS_REL_GROUP_SUPER
                                                                             : record->lookup.address.group;
        }
        rel_read_state(unit, channel);
        return;
    }
}

// Read-modify-write only this file's directory entry, never a saved peer sector.
static bool update_directory(dos_unit_t* const unit, dos_media_bank_t* const media, dos_channel_t* const channel,
                             const bool closed) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/addfil
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/addfil
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/close
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/close
    //
    // ADDFIL publishes an unclosed entry. CLSDIR rereads its sector before
    // updating the closed flag, first link, and final block count.
    if (channel->grow_pending && !finish_directory_growth(unit, media, channel)) {
        return false;
    }
    // Reread rather than restoring an old sector that could erase peer edits.
    uint8_t local[DISKIMAGE_SECTOR_SIZE];
    // CLSDIR uses the writer's opposite buffer after CLSWRT's DBLBUF.
    // Preserve that native residue for later internal COPY allocations.
    uint8_t* const bytes = closed && channel->secondary == DOS_INTERNAL_WRITE_SECONDARY
                               ? unit->buffers[channel->buffers[channel->active ^ 1u]].bytes
                               : local;
    if (!storage_error(
            unit, media, channel->media,
            read_sector(unit, media, channel->media, channel->directory_track, channel->directory_sector, bytes), false,
            channel->directory_track, channel->directory_sector)) {
        return false;
    }
    uint8_t* const entry = bytes + channel->directory_entry;
    if (channel->access == DOS_ACCESS_WRITE && !channel->replaced && !channel->directory_published) {
        memset(entry + DOS_DIRECTORY_TYPE_OFFSET, 0, DISKIMAGE_DIRECTORY_ENTRY_SIZE - DOS_DIRECTORY_TYPE_OFFSET);
        entry[DOS_DIRECTORY_TYPE_OFFSET] = channel->file_type | (closed ? DOS_FILE_CLOSED_MASK : 0u);
        entry[DOS_DIRECTORY_TRACK_OFFSET] = channel->first_track;
        entry[DOS_DIRECTORY_SECTOR_OFFSET] = channel->first_sector;
        memcpy(entry + DOS_DIRECTORY_NAME_OFFSET, channel->pattern, sizeof(channel->pattern));
    } else if (!closed && channel->replaced) {
        // Keep the original chain visible until CLOSE commits the alternate.
        entry[DOS_DIRECTORY_TYPE_OFFSET] |= DOS_FILE_REPLACED_MASK;
        entry[DOS_DIRECTORY_REPLACE_TRACK] = channel->first_track;
        entry[DOS_DIRECTORY_REPLACE_SECTOR] = channel->first_sector;
    } else if (!closed && channel->access != DOS_ACCESS_WRITE) {
        entry[DOS_DIRECTORY_TYPE_OFFSET] &= DOS_FILE_LOCKED_MASK | DOS_FILE_TYPE_MASK;
    } else if (closed && channel->replaced) {
        // CLSDIR CLSD4 promotes the validated replacement link and clears $20.
        entry[DOS_DIRECTORY_TYPE_OFFSET] &= 0x8fu;
        entry[DOS_DIRECTORY_TRACK_OFFSET] = channel->first_track;
        entry[DOS_DIRECTORY_SECTOR_OFFSET] = channel->first_sector;
        entry[DOS_DIRECTORY_REPLACE_TRACK] = 0;
        entry[DOS_DIRECTORY_REPLACE_SECTOR] = 0;
    } else if (closed) {
        // CLSDIR CLSD5 sets the closed flag without overwriting the existing link.
        entry[DOS_DIRECTORY_TYPE_OFFSET] = (entry[DOS_DIRECTORY_TYPE_OFFSET] & 0x0fu) | DOS_FILE_CLOSED_MASK;
    }
    if (closed) {
        entry[DOS_DIRECTORY_BLOCKS_LOW] = (uint8_t)channel->blocks;
        entry[DOS_DIRECTORY_BLOCKS_HIGH] = (uint8_t)(channel->blocks >> 8u);
    }
    if (!write_sector(unit, media, channel->media, channel->directory_track, channel->directory_sector, bytes)) {
        return false;
    }
    channel->directory_dirty = false;
    channel->directory_published = true;
    return true;
}

// WRT0 allocates the following block before writing a full linked data sector.
static bool advance_write(dos_unit_t* const unit, dos_media_bank_t* const media, dos_channel_t* const channel) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tst2
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tst2
    //
    // WRT0 starts with SETDRN, then NXTTS, writes the successor link, and
    // WRTBUF/DBLBUF switches to the new block with its payload pointer set to 2.
    unit->selected_drive = channel->media.slot;
    dos_buffer_t* const buffer = &unit->buffers[channel->buffers[channel->active]];
    if (channel->next_track == 0) {
        // Retain the allocation across failed writes to avoid claiming a
        // different successor when the same full buffer is retried.
        uint8_t track = buffer->track, sector = buffer->sector;
        if (!allocate_sector(unit, media, channel->media, &track, &sector, false)) {
            return false;
        }
        channel->next_track = track;
        channel->next_sector = sector;
    }
    buffer->bytes[0] = channel->next_track;
    buffer->bytes[1] = channel->next_sector;
    if (!write_sector(unit, media, channel->media, buffer->track, buffer->sector, buffer->bytes)) {
        return false;
    }
    // Advance ownership/cursors only after the linked sector was persisted.
    ++channel->blocks;
    channel->active ^= 1u;
    dos_buffer_t* const next = &unit->buffers[channel->buffers[channel->active]];
    next->track = channel->next_track;
    next->sector = channel->next_sector;
    next->resident = true;
    channel->next_track = 0;
    channel->position = DISKIMAGE_SECTOR_LINK_SIZE;
    return true;
}

// Store one ordinary-file byte, advancing a full sector through the shared writer.
// Return false on allocation/I/O failure, possibly after the byte was already stored.
static bool write_byte(dos_unit_t* const unit, dos_media_bank_t* const media, dos_channel_t* const channel,
                       const uint8_t byte) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tst2
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tst2
    //
    // WRTBYT calls PUTBYT, then enters WRT0 when the byte pointer wraps.
    // WRT0 allocates/links a successor, writes the full page, switches buffers,
    // and resets the payload pointer to 2. C represents the wrapped end as 256.

    // A previous failed transition can leave the page full. Retry that
    // transition before accepting another byte, without indexing past the page.
    if (channel->position == DISKIMAGE_SECTOR_SIZE && !advance_write(unit, media, channel)) {
        return false;
    }

    // PUTBYT stores before testing fullness. Keep that ordering so a byte
    // filling the last payload offset survives a subsequent write failure.
    unit->buffers[channel->buffers[channel->active]].bytes[channel->position++] = byte;

    // Advance immediately at exact fullness, even if this is the final input
    // byte. CLOSE, not this helper, supplies the terminal link and closed entry.
    return channel->position != DISKIMAGE_SECTOR_SIZE || advance_write(unit, media, channel);
}

// Route ordinary PUT bytes incrementally, leaving EOI distinct from CLOSE.
void dos_listen_put(dos_unit_t* const unit, dos_media_bank_t* const media, const uint8_t byte, const bool eoi) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tst2
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tst2
    //
    // PUT distinguishes OPEN/command collection from ordinary channel data.
    // Only collection uses EOI for dispatch readiness. A file needs CLOSE
    // to write its final-sector marker and closed directory entry.
    if (unit->input.collecting) {
        dos_input_put(unit, byte, eoi);
        return;
    }
    const uint8_t index = dos_find_channel(unit, IEEE_CMD_CHANNEL(unit->input.secondary));
    if (index == DOS_UNUSED) {
        return;
    }
    dos_channel_t* const channel = &unit->channels[index];
    if (channel->file_type == DISKIMAGE_FTYPE_REL) {
        if (!channel->failed) {
            vet(channel->rel.input_phase == DOS_REL_INPUT_IDLE, "REL input must finish its preceding byte");
            channel->rel.input = byte;
            channel->rel.input_eoi = eoi;
            channel->rel.input_phase = DOS_REL_INPUT_PUT;
            channel->ready = false;
        }
        return;
    }
    if (channel->access == DOS_ACCESS_DIRECT) {
        // tst2:L46/PUTBYT refresh CHNDAT at the incremented pointer.
        uint8_t* const bytes = unit->buffers[channel->buffers[0]].bytes;
        bytes[channel->position] = byte;
        channel->position = (uint8_t)(channel->position + 1u);
        channel->direct_byte = bytes[channel->position];
        if (channel->position == channel->direct_last) {
            channel->direct_eoi = true;
        }
        return;
    }
    // Accept ordinary data only for a writable channel still in its data
    // phase. Failed channels retain their state for finalization or retry.
    if (channel->access == DOS_ACCESS_READ || channel->access == DOS_ACCESS_MODIFY ||
        channel->closing != DOS_CLOSE_DATA || channel->failed) {
        return;
    }
    if (!write_byte(unit, media, channel, byte)) {
        channel->failed = true;
        // Native CMDERR releases an ordinary channel on DISK FULL, not host I/O faults.
        if (unit->status_code == DOS_STATUS_DISK_FULL) {
            free_channel(unit, index);
        }
    }
}

// Force native 4040 direct CLOSE to validate and write even an unchanged BAM.
static bool prepare_mapout_4040(dos_unit_t* const unit, dos_media_bank_t* const media,
                                const dos_channel_t* const channel) {
    // ROM source:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/close
    //
    // MAPOUT/MAPCHK always run AVCK and submit WRITE. The dirty-only cache
    // helper must therefore include a clean native CLOSE, unlike DOS 2.7.
    const dos_media_ref_t reference = channel->media;
    dos_media_ref_t current = {0};
    if (dos_media_reference(media, reference.unit, reference.slot, &current) != DOS_MEDIA_OK ||
        current.identity != reference.identity) {
        return storage_error(unit, media, reference, DOS_MEDIA_STALE, true, 0, 0);
    }

    // Lazy host initialization may not have loaded this drive's fixed BAM yet.
    if (bam_entry(unit, media, reference, 1) == NULL) {
        return false;
    }
    unit->bam[reference.slot].dirty = true;
    return true;
}

// CLSWRT/CLSDIR/MAPOUT finish data, replacement deletion, directory, then BAM.
static bool finish_channel(dos_unit_t* const unit, dos_media_bank_t* const media, dos_channel_t* const channel) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/close
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/close
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/map
    //
    // CLSWRT terminates data, CLSDIR publishes metadata, and MAPOUT writes
    // allocation changes. C records persistence phases so a host I/O failure
    // can be retried without repeating block counts or losing owned buffers.
    const dos_model_t model = media->units[channel->media.unit].model;
    if (channel->file_type == DISKIMAGE_FTYPE_REL && channel->access == DOS_ACCESS_MODIFY) {
        // Never reinterpret REL ownership as ordinary file-close metadata.
        dos_status(unit, channel->rel_model, DOS_STATUS_SYNTAX, 0, 0);
        return false;
    }

    // 4040 MAPOUT uses LSTJOB without changing DRVNUM. DOS 2.7 MO10 sets it.
    if (channel->access != DOS_ACCESS_DIRECT || model != DOS_MODEL_4040) {
        unit->selected_drive = channel->media.slot;
    }
    if (channel->access == DOS_ACCESS_DIRECT) {
        // CLSCHN skips file finalization but still reaches MAPOUT. A clean
        // DOS 2.7 '#' channel performs no disk I/O even if the slot changed.
        dos_media_ref_t current = {0};
        const bool same_media =
            dos_media_reference(media, channel->media.unit, channel->media.slot, &current) == DOS_MEDIA_OK &&
            current.identity == channel->media.identity;
        if (channel->closing == DOS_CLOSE_DATA && !unit->bam[channel->media.slot].dirty &&
            !(same_media && media->units[channel->media.unit].slots[channel->media.slot].dirty)) {
            return true;
        }

        // Validate the owner before MAPOUT can write a newer cache generation.
        if (!same_media) {
            return storage_error(unit, media, channel->media, DOS_MEDIA_STALE, true, 0, 0);
        }

        // B-A/B-F can dirty the map again while a backing flush is pending.
        if (!flush_bam(unit, media, &unit->bam[channel->media.slot])) {
            return false;
        }
        channel->closing = DOS_CLOSE_FLUSH;
        return storage_error(unit, media, channel->media, dos_media_flush_unit(media, channel->media.unit), true, 0, 0);
    }
    // No directory coordinates were published if growth allocation failed.
    if (channel->closing == DOS_CLOSE_ABORT_OPEN) {
        if (channel->first_track != 0) {
            if (!mark_sector(unit, media, channel->media, channel->first_track, channel->first_sector, true)) {
                return false;
            }
            channel->first_track = 0;
        }
        return flush_bam(unit, media, &unit->bam[channel->media.slot]) &&
               storage_error(unit, media, channel->media, dos_media_flush_unit(media, channel->media.unit), true, 0, 0);
    }
    if (channel->grow_pending && !finish_directory_growth(unit, media, channel)) {
        return false;
    }
    if (channel->closing == DOS_CLOSE_DATA) {
        // Finish an interrupted full-block write before forming the tail.
        if (channel->next_track != 0 && !advance_write(unit, media, channel)) {
            return false;
        }
        dos_buffer_t* buffer = &unit->buffers[channel->buffers[channel->active]];
        if (channel->position == DISKIMAGE_SECTOR_LINK_SIZE && channel->blocks != 0) {
            // DOS 2.7 frees its speculative extra block, the selected 4040 does not.
            if (model != DOS_MODEL_4040 &&
                !mark_sector(unit, media, channel->media, buffer->track, buffer->sector, true)) {
                return false;
            }
            channel->active ^= 1u;
            buffer = &unit->buffers[channel->buffers[channel->active]];
            channel->position = DISKIMAGE_SECTOR_SIZE;
        } else {
            if (channel->position == DISKIMAGE_SECTOR_LINK_SIZE) {
                // CLSWRT gives a completely empty file one CR payload byte.
                buffer->bytes[channel->position++] = '\r';
            }
            ++channel->blocks;
        }
        // The final link's second byte is the last occupied offset, not
        // the number of payload bytes.
        buffer->bytes[0] = 0;
        buffer->bytes[1] = (uint8_t)(channel->position - 1u);
        // Cursor changes above must not be repeated if this write needs a retry.
        channel->closing = DOS_CLOSE_DATA_WRITE;
        channel->directory_dirty = true;
    }
    if (channel->closing == DOS_CLOSE_DATA_WRITE) {
        dos_buffer_t* const buffer = &unit->buffers[channel->buffers[channel->active]];
        if (!write_sector(unit, media, channel->media, buffer->track, buffer->sector, buffer->bytes)) {
            return false;
        }
        channel->closing = channel->directory_published ? DOS_CLOSE_DIRECTORY : DOS_CLOSE_DIRECTORY_WRITE;
    }
    if (channel->closing == DOS_CLOSE_DIRECTORY) {
        // CLSDIR inspects the current directory entry before reclaiming any old
        // chain. Only bit $20 promotes the saved replacement link and deletes
        // the entry's current original chain; a zero replacement track reports 67.
        uint8_t local[DISKIMAGE_SECTOR_SIZE];
        uint8_t* const dir_bytes = channel->secondary == DOS_INTERNAL_WRITE_SECONDARY
                                       ? unit->buffers[channel->buffers[channel->active ^ 1u]].bytes
                                       : local;
        if (!storage_error(unit, media, channel->media,
                           read_sector(unit, media, channel->media, channel->directory_track, channel->directory_sector,
                                       dir_bytes),
                           false, channel->directory_track, channel->directory_sector)) {
            return false;
        }
        const uint8_t* const entry = dir_bytes + channel->directory_entry;
        if ((entry[DOS_DIRECTORY_TYPE_OFFSET] & DOS_FILE_REPLACED_MASK) != 0) {
            const uint8_t repl_track = entry[DOS_DIRECTORY_REPLACE_TRACK];
            const uint8_t repl_sector = entry[DOS_DIRECTORY_REPLACE_SECTOR];
            if (repl_track == 0) {
                dos_status(unit, model, DOS_STATUS_ILLEGAL_SYSTEM_TRACK_SECTOR, 0, repl_sector);
                return false;
            }
            channel->old_track = entry[DOS_DIRECTORY_TRACK_OFFSET];
            channel->old_sector = entry[DOS_DIRECTORY_SECTOR_OFFSET];
            channel->first_track = repl_track;
            channel->first_sector = repl_sector;
            channel->replaced = true;
        } else {
            channel->old_track = 0;
            channel->old_sector = 0;
            channel->replaced = false;
        }
        channel->closing = DOS_CLOSE_OLD_CHAIN;
    }
    if (channel->closing == DOS_CLOSE_OLD_CHAIN) {
        // DELFIL follows and releases the entry's original chain before CLSDIR writes.
        // Bound chain traversal as a corrupt-image safeguard, not a ROM retry.
        const diskimage_type_t image_type = media->units[channel->media.unit].slots[channel->media.slot].io.image.type;
        unsigned int visited = 0;
        while (channel->old_track != 0) {
            uint8_t bytes[DISKIMAGE_SECTOR_SIZE];
            unsigned int sectors;
            if (++visited >
                media->units[channel->media.unit].slots[channel->media.slot].io.image.size / DISKIMAGE_SECTOR_SIZE) {
                dos_status(unit, model, DOS_STATUS_DIRECTORY_ERROR, channel->old_track, channel->old_sector);
                return false;
            }
            if (!diskimage_track_sectors(image_type, channel->old_track, &sectors) || channel->old_sector >= sectors) {
                dos_status(unit, model, DOS_STATUS_ILLEGAL_TRACK_SECTOR, channel->old_track, channel->old_sector);
                return false;
            }
            if (!mark_sector(unit, media, channel->media, channel->old_track, channel->old_sector, true) ||
                !storage_error(unit, media, channel->media,
                               read_sector(unit, media, channel->media, channel->old_track, channel->old_sector, bytes),
                               false, channel->old_track, channel->old_sector)) {
                return false;
            }
            channel->old_track = bytes[0];
            channel->old_sector = bytes[1];
        }
        channel->closing = DOS_CLOSE_DIRECTORY_WRITE;
    }
    if (channel->closing == DOS_CLOSE_DIRECTORY_WRITE) {
        if (!update_directory(unit, media, channel, true)) {
            return false;
        }
        channel->closing = DOS_CLOSE_BAM;
    }
    if (channel->closing == DOS_CLOSE_BAM) {
        if (!flush_bam(unit, media, &unit->bam[channel->media.slot])) {
            return false;
        }
        channel->closing = DOS_CLOSE_FLUSH;
    }
    // A backing-store flush is an additional host durability boundary.
    // Channel release belongs to the caller, only after this succeeds.
    return storage_error(unit, media, channel->media, dos_media_flush_unit(media, channel->media.unit), true, 0, 0);
}

// Finalize quiescent owners, retaining failed and not-yet-completed channels.
bool dos_finalize(dos_unit_t* const unit, dos_media_bank_t* const media) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/close
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/close
    //
    // No direct ROM entry: this host lifecycle operation retains ordinary
    // descriptors until its caller replaces/resets the unit. REL follows CLSREL
    // through release. A failure retains its owner and all unfinalized peers.
    // Do not drain an ordered RECORD/CLOSE through this alternate entry.
    if (unit->command == DOS_COMMAND_RECORD || unit->command == DOS_COMMAND_CLOSE) {
        return false;
    }

    // An unfinished APPEND has not changed media and must not CLOSE its read cursor.
    if (unit->open.rel_phase != 0) {
        if (unit->command != DOS_COMMAND_IDLE || !finish_public_rel_open(unit, media, unit->open.append_channel - 1u)) {
            return false;
        }
    }
    if (unit->open.pending && unit->open.append_channel != 0) {
        free_channel(unit, unit->open.append_channel - 1u);
        unit->open.pending = false;
    }
    // Stop on the first failed writer. Its phase and the remaining channels
    // survive for retry rather than being cleared by a partial finalization.
    for (uint8_t index = 0; index < DOS_FILE_CHANNEL_COUNT; ++index) {
        dos_channel_t* const channel = &unit->channels[index];
        if (channel->allocated && channel->file_type == DISKIMAGE_FTYPE_REL && unit->command != DOS_COMMAND_IDLE) {
            return false;
        }
        if (channel->allocated && channel->file_type == DISKIMAGE_FTYPE_REL) {
            clear_rel_preflight(channel);
        }
        if (channel->allocated && channel->file_type == DISKIMAGE_FTYPE_REL &&
            (rel_owned_job_pending(channel) || channel->rel.input_phase != DOS_REL_INPUT_IDLE)) {
            if (!rel_close_pending(channel)) {
                return false;
            }
            if (channel->failed && !dos_rel_channel_retry_close(unit, index)) {
                return false;
            }
        }
        if (channel->allocated && channel->file_type == DISKIMAGE_FTYPE_REL) {
            if (channel->rel.record.result == DOS_REL_RECORD_IDLE) {
                free_channel(unit, index);
                continue;
            }
            if (!rel_close_pending(channel) && !dos_rel_channel_close(unit, index)) {
                return false;
            }
            // Drain only this owner. The facade coordinates transport
            // teardown/resume, not this storage-only lifecycle entry.
            while (channel->allocated && !channel->failed) {
                rel_close_work(unit, media, index);
            }
            if (channel->allocated) {
                return false;
            }
            continue;
        }
        if (channel->allocated && channel->access != DOS_ACCESS_READ && !finish_channel(unit, media, channel)) {
            return false;
        }
    }
    // Host media replacement must retain a directory allocation made after
    // REL's native MAPOUT. Public CLSREL deliberately does not flush this BAM.
    const uint8_t selected = unit->selected_drive;
    for (unsigned int slot = 0; slot < count_of(unit->bam); ++slot) {
        if (!(unit->rel_directory_bam & (1u << slot))) {
            continue;
        }
        dos_bam_t* const bam = &unit->bam[slot];
        unit->selected_drive = bam->media.slot;
        if (!flush_bam(unit, media, bam) ||
            !storage_error(unit, media, bam->media, dos_media_flush_unit(media, bam->media.unit), true, 0, 0)) {
            return false;
        }
        unit->rel_directory_bam &= (uint8_t)~(1u << slot);
    }
    unit->selected_drive = selected;
    return true;
}

// Parse OPEN/CKTM parameters, retaining OP60's raw binary record-size byte.
// Update the supplied defaults. Return false for unsupported or invalid syntax.
bool dos_open_parse(const uint8_t input[DOS_COMMAND_RECEIVE_CAPACITY], const unsigned int length, uint8_t* const drive,
                    dos_open_work_t* const work) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/open
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/open
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/parsex
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/parsex
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/lookup
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/lookup
    //
    // ROM open:OPEN/OP042/OP20 use PRSCLN and PARSE to separate drive, name,
    // and parameters. An omitted drive retains the two-drive search flag.
    vet(length <= DOS_COMMAND_LIMIT, "OPEN parser requires bounded command input");
    unsigned int cursor = 0;
    work->replace = length != 0 && input[0] == '@';
    work->wildcard = false;
    work->default_drive = true;
    unsigned int commas = 0;

    // PRSCLN leaves its low PATFLG count for OP20's second PARSE. A comma
    // records that field's flag and clears the count, not the earlier flags.
    bool first_wildcard = false, scanned_wildcard = false;
    for (unsigned int index = 0; index < length && commas < DOS_FILENAME_COUNT - 1u; ++index) {
        scanned_wildcard |= input[index] == '*' || input[index] == '?';
        if (input[index] == ',') {
            if (commas == 0) {
                first_wildcard = scanned_wildcard;
            }
            scanned_wildcard = false;
            ++commas;
        }
        if (input[index] == ':') {
            if (commas != 0) {
                return false;
            }
            work->default_drive = false;
            cursor = index + 1u;
            if (index != 0 && (input[index - 1] == '0' || input[index - 1] == '1')) {
                *drive = input[index - 1] - '0';
            }
            break;
        }
    }
    work->wildcard = first_wildcard || scanned_wildcard;

    // ROM lookup:COMPAR compares up to 16 name bytes and accepts $A0 as the
    // directory terminator. Pad the C name with $A0 and copy exact input bytes,
    // with no case folding or PETSCII conversion. trnsfr:FNDLMT ends the
    // compared name at comma or equals, independently of parameter scanning.
    memset(work->name, DISKIMAGE_FILENAME_PADDING, sizeof(work->name));
    unsigned int used = 0;
    while (cursor < length && input[cursor] != ',' && input[cursor] != '=') {
        const uint8_t byte = input[cursor++];
        if (byte == 0x8d) {
            return false;
        }
        work->wildcard |= byte == '*' || byte == '?';
        if (used < DISKIMAGE_FILENAME_SIZE) {
            work->name[used++] = byte;
        }
    }
    if (used == 0) {
        return false;
    }
    work->name_length = (uint8_t)used;

    // PARSE still finds comma-separated fields after an ignored equals suffix.
    while (cursor < length && input[cursor] != ',' && input[cursor] != 0x8d) {
        work->wildcard |= input[cursor] == '*' || input[cursor] == '?';
        ++cursor;
    }

    // PARSE counts empty fields too. OP60 reads the original byte even when
    // CMDSET trimmed a CR or the field begins in bounded stale command RAM.
    unsigned int parameter = 0;
    bool relative = false;
    while (cursor < length && input[cursor] != 0x8d && parameter < 2u) {
        ++cursor;
        const unsigned int start = cursor;
        while (cursor < length && input[cursor] != ',' && input[cursor] != 0x8d) {
            ++cursor;
        }
        if (parameter++ == 1u && relative) {
            work->record_size = input[start];
            work->record_parameter = true;
            break;
        }
        switch (input[start]) {
        case 'R':
            work->access = DOS_ACCESS_READ;
            break;
        case 'W':
            work->access = DOS_ACCESS_WRITE;
            break;
        case 'A':
            work->access = DOS_ACCESS_APPEND;
            break;
        case 'M':
            work->access = DOS_ACCESS_MODIFY;
            break;
        // CKTM scans romtbl:TPLST (DSPUL) down to index 0, so a later 'D'
        // clears an earlier explicit type and restores directory-type inference.
        case 'D':
            work->type = 0;
            break;
        case 'P':
            work->type = DISKIMAGE_FTYPE_PRG;
            break;
        case 'S':
            work->type = DISKIMAGE_FTYPE_SEQ;
            break;
        case 'U':
            work->type = DISKIMAGE_FTYPE_USR;
            break;
        case 'L':
            work->type = DISKIMAGE_FTYPE_REL;
            relative = true;
            break;
        default:
            break;
        }
        if (cursor < length && input[cursor] == 0x8d) {
            break;
        }
    }

    return true;
}

// Start a raw header chain or native BASIC directory without a filename lookup.
static void open_directory(dos_unit_t* const unit, dos_media_bank_t* const media, const unsigned int unit_index,
                           const uint8_t secondary, const uint8_t* const input, const unsigned int length) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/open
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/open
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/lstdir
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/lstdir
    //
    // OPEN distinguishes LOAD's BASIC listing (LOADIR) from a nonzero SA's raw
    // directory chain (OP04/SIMPRS). LOADIR runs TC35/FS1SET/ALLDRS/OPTSCH
    // before STDIR allocates the public listing channel.
    const dos_model_t model = media->units[unit_index].model;
    if (secondary != IEEE_LOAD_CHANNEL) {
        bool both;
        const uint8_t drive = initialize_drive(input, length, unit->last_drive, &both);
        unit->selected_drive = drive;
        dos_media_ref_t reference;
        if (dos_media_reference(media, unit_index, drive, &reference) != DOS_MEDIA_OK) {
            command_error(unit, model, secondary, DOS_STATUS_NOT_READY);
            return;
        }
        const uint8_t previous = dos_find_channel(unit, secondary);
        if (previous != DOS_UNUSED) {
            // OPNRCH -> GETRCH -> FRECHN abandons REL, direct, and read channels.
            if (unit->channels[previous].file_type != DISKIMAGE_FTYPE_REL &&
                unit->channels[previous].access != DOS_ACCESS_READ &&
                unit->channels[previous].access != DOS_ACCESS_DIRECT &&
                !finish_channel(unit, media, &unit->channels[previous])) {
                return;
            }
            free_channel(unit, previous);
        }
        const uint8_t index = allocate_channel(unit, reference, secondary, 2);
        if (index == DOS_UNUSED) {
            command_error(unit, model, secondary, DOS_STATUS_NO_CHANNEL);
            return;
        }
        dos_channel_t* const channel = &unit->channels[index];
        // Raw directory reads start at the header, not directory sector 1.
        if (!load_buffer(unit, media, channel, directory_track(model), 0)) {
            free_channel(unit, index);
            command_error(unit, model, secondary, DOS_STATUS_READ_ERROR);
            return;
        }
        command_end(unit, model);
        return;
    }

    uint8_t starts[DOS_FILENAME_COUNT + 1u] = {0};
    uint8_t parsed_drives[DOS_FILENAME_COUNT] = {0};
    uint8_t parsed_flags[DOS_FILENAME_COUNT] = {0};
    uint8_t wildcard_mask = 0;
    uint8_t dir_type = 0;
    unsigned int pattern_count = 1;
    unsigned int mask = 0;
    const bool exact_drive_shorthand = length == 2 && (input[1] == '0' || input[1] == '1');
    if (length == 1 || exact_drive_shorthand) {
        const uint8_t drive = exact_drive_shorthand ? (uint8_t)(input[1] - '0') : unit->last_drive;
        if (exact_drive_shorthand && model == DOS_MODEL_4040) {
            // Only 4040 LOADIR/LD02 runs INITDR for exact $0/$1 shorthand.
            unit->selected_drive = drive;
            free_drive_channels(unit, drive);
            unit->bam[drive] = (dos_bam_t){0};
            unit->free_blocks[drive] = 0;
            unit->free_blocks_valid[drive] = false;
        }
        parsed_drives[0] = drive;
        parsed_flags[0] =
            (length == 1 ? DOS_DIRECTORY_PATTERN_OMITTED : 0u) | DOS_DIRECTORY_PATTERN_WILDCARD;
        wildcard_mask = 1u;
        mask = length == 1 ? (1u << (drive + 2u)) : (1u << drive);
    } else {
        uint8_t patflg = 0;
        unsigned int x = 0, y = 0;
        bool found_colon = false;
        while (y < length) {
            const uint8_t byte = input[y++];
            if (byte == ':') {
                starts[x + 1u] = (uint8_t)length;
                if (patflg & 0x7fu) {
                    wildcard_mask |= (uint8_t)(1u << x);
                }
                found_colon = true;
                break;
            }
            if (byte == '*' || byte == '?') {
                ++patflg;
            }
            if (byte == ',') {
                starts[x + 1u] = (uint8_t)y;
                if (patflg & 0x7fu) {
                    wildcard_mask |= (uint8_t)(1u << x);
                    patflg = 0x80u;
                }
                if (++x == DOS_FILENAME_COUNT - 1u) {
                    y = 0;
                    break;
                }
            }
        }
        if (!found_colon) {
            memset(starts, 0, sizeof(starts));
            wildcard_mask = 0;
            patflg = 0;
            x = 0;
            y = 3u;
        }
        y -= 2u;
        starts[0] = (uint8_t)y;
        bool found_equals = false;
        while (y < length) {
            const uint8_t byte = input[y++];
            if (byte == '=') {
                starts[x + 1u] = (uint8_t)length;
                if (patflg & 0x7fu) {
                    wildcard_mask |= (uint8_t)(1u << x);
                }
                found_equals = true;
                break;
            }
            if (byte == '*' || byte == '?') {
                ++patflg;
            }
            if (byte == ',') {
                starts[x + 1u] = (uint8_t)y;
                if (patflg & 0x7fu) {
                    wildcard_mask |= (uint8_t)(1u << x);
                    patflg = 0x80u;
                }
                if (++x == DOS_FILENAME_COUNT - 1u) {
                    y = 0;
                    break;
                }
            }
        }
        if (!found_equals && (patflg & 0x7fu)) {
            wildcard_mask |= (uint8_t)(1u << x);
        }
        pattern_count = x + 1u;
        if (found_equals) {
            const unsigned int fs2_start = y;
            while (y < length && input[y] != 0x8d) {
                if (input[y] == ',' || input[y] == '*' || input[y] == '?') {
                    command_error(unit, model, secondary, DOS_STATUS_SYNTAX);
                    return;
                }
                ++y;
            }
            switch (input[fs2_start]) {
            case 'P':
                dir_type = DISKIMAGE_FTYPE_PRG;
                break;
            case 'S':
                dir_type = DISKIMAGE_FTYPE_SEQ;
                break;
            case 'U':
                dir_type = DISKIMAGE_FTYPE_USR;
                break;
            case 'R':
                dir_type = DISKIMAGE_FTYPE_REL;
                break;
            default:
                break;
            }
        }
        uint8_t drive = unit->last_drive;
        for (unsigned int p = 0; p < pattern_count; ++p) {
            unsigned int s = starts[p];
            const bool omitted = !set_drive(input, length, &s, &drive);
            starts[p] = (uint8_t)s;
            parsed_drives[p] = drive;
            parsed_flags[p] = (omitted ? DOS_DIRECTORY_PATTERN_OMITTED : 0u) |
                              ((wildcard_mask & (1u << p)) ? DOS_DIRECTORY_PATTERN_WILDCARD : 0u);
            mask |= 1u << (drive + (omitted ? 2u : 0u));
        }
    }

    uint8_t start_drive = mask < 4u    ? (mask == 3u ? parsed_drives[0] : (uint8_t)(mask - 1u))
                          : mask < 8u  ? 0u
                          : mask < 12u ? 1u
                                       : parsed_drives[0];
    uint8_t drv_cnt = mask < 3u ? 0u : mask < 12u ? 1u : 2u;
    unit->selected_drive = start_drive;
    dos_media_ref_t reference;
    if (dos_media_reference(media, unit_index, start_drive, &reference) != DOS_MEDIA_OK) {
        if (drv_cnt == 0 ||
            dos_media_reference(media, unit_index, start_drive ^ 1u, &reference) != DOS_MEDIA_OK) {
            command_error(unit, model, secondary, DOS_STATUS_NOT_READY);
            return;
        }
        start_drive ^= 1u;
        drv_cnt = 0;
        unit->selected_drive = start_drive;
        if (model != DOS_MODEL_4040) {
            auto_initialize(unit, start_drive);
        }
    } else {
        if (model != DOS_MODEL_4040) {
            auto_initialize(unit, start_drive);
        }
        if (drv_cnt != 0) {
            dos_media_ref_t peer;
            if (dos_media_reference(media, unit_index, start_drive ^ 1u, &peer) != DOS_MEDIA_OK) {
                drv_cnt = 0;
            } else if (model != DOS_MODEL_4040) {
                auto_initialize(unit, start_drive ^ 1u);
            }
        }
    }

    const uint8_t previous = dos_find_channel(unit, secondary);
    if (previous != DOS_UNUSED) {
        if (unit->channels[previous].file_type != DISKIMAGE_FTYPE_REL &&
            unit->channels[previous].access != DOS_ACCESS_READ &&
            unit->channels[previous].access != DOS_ACCESS_DIRECT &&
            !finish_channel(unit, media, &unit->channels[previous])) {
            return;
        }
        free_channel(unit, previous);
    }
    const uint8_t index = allocate_channel(unit, reference, secondary, 2);
    if (index == DOS_UNUSED) {
        dos_status(unit, model, DOS_STATUS_NO_CHANNEL, 0, 0);
        return;
    }
    dos_channel_t* const channel = &unit->channels[index];
    // Reserve the internal search index separately from the public channel.
    // C uses two row/source buffers plus one bounded pattern buffer.
    uint8_t internal = 0;
    while (internal < DOS_FILE_CHANNEL_COUNT && unit->channels[internal].allocated) {
        ++internal;
    }
    const uint8_t extra = get_buffer(unit);
    if (internal == DOS_FILE_CHANNEL_COUNT || extra == DOS_UNUSED) {
        // A partial reservation must not leave an unreachable buffer/channel.
        if (extra != DOS_UNUSED) {
            unit->buffer_use &= (uint16_t)~(1u << extra);
        }
        free_channel(unit, index);
        dos_status(unit, model, DOS_STATUS_NO_CHANNEL, 0, 0);
        return;
    }
    unit->directory_internal = internal + 1u;
    channel->buffers[2] = extra;
    channel->directory = DOS_DIRECTORY_HEADER;
    channel->directory_track = directory_track(model);
    channel->directory_sector = DOS_DIRECTORY_FIRST_SECTOR;
    channel->directory_file_type = dir_type;
    channel->position = 0;
    channel->singleton = 0;
    channel->pattern_count = (uint8_t)pattern_count;
    channel->both_drives = drv_cnt != 0;
    uint8_t* const patterns = unit->buffers[extra].bytes;
    memset(patterns, DISKIMAGE_FILENAME_PADDING, DOS_FILENAME_COUNT * DOS_DIRECTORY_PATTERN_SIZE);
    for (unsigned int p = 0; p < pattern_count; ++p) {
        uint8_t* const pattern = patterns + p * DOS_DIRECTORY_PATTERN_SIZE;
        if (length == 1 || exact_drive_shorthand) {
            pattern[0] = '*';
            pattern[DOS_DIRECTORY_PATTERN_LENGTH_OFFSET] = 1;
        } else {
            pattern[DOS_DIRECTORY_PATTERN_LENGTH_OFFSET] =
                (uint8_t)command_name(input, length, starts[p], pattern);
        }
        pattern[DOS_DIRECTORY_PATTERN_DRIVE_OFFSET] = parsed_drives[p];
        pattern[DOS_DIRECTORY_PATTERN_FLAGS_OFFSET] = parsed_flags[p];
    }
    patterns[DOS_DIRECTORY_MATCHED_OFFSET] = 0;
    patterns[DOS_DIRECTORY_SCANS_OFFSET] = drv_cnt;
    patterns[DOS_DIRECTORY_WILDCARDS_OFFSET] = wildcard_mask;
    unit->directory_work = (dos_directory_work_t){
        .phase = DOS_DIRECTORY_WORK_FILL,
        .channel = index,
    };
}

// Open a direct channel on one automatic or explicitly requested raw data page.
// Preserve page contents and prepare its binary page number as the first byte.
static void open_direct(dos_unit_t* const unit, dos_media_bank_t* const media, const unsigned int index,
                        const uint8_t secondary, const uint8_t* const input, const unsigned int length) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/block
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/block
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tst3
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tst3
    //
    // OPNBLK requests one GETRCH buffer for bare '#'. OB10 instead reserves
    // an explicit page before calling GETRCH with zero buffers. OB30 makes
    // the channel readable/writable without a filename lookup or ADDFIL.
    const dos_model_t model = media->units[index].model;
    if (model != DOS_MODEL_4040) {
        // DOS 2.7 starts OPNBLK with LSTDRV/AUTOI. C invalidates metadata
        // lazily rather than reproducing the ROM's immediate disk jobs.
        unit->selected_drive = unit->last_drive;
        auto_initialize(unit, unit->selected_drive);
    }
    const bool automatic = length == 1;
    uint8_t buffer = DOS_UNUSED;
    if (!automatic && !block_parameters(input, length, 1, &buffer, 1)) {
        command_error(unit, model, secondary, DOS_STATUS_SYNTAX);
        return;
    }
    if (!automatic) {
        // Test ownership before freeing this secondary's old channel, so an
        // explicitly requested page already owned by that channel is rejected.
        if (buffer >= DOS_BUFFER_COUNT || (unit->buffer_use & (1u << buffer))) {
            command_error(unit, model, secondary, DOS_STATUS_NO_CHANNEL);
            return;
        }
        // Native explicit reservation precedes GETRCH's channel search.
        unit->buffer_use |= (uint16_t)(1u << buffer);
    }

    // GETRCH/FRECHN abandon prior ownership without writable CLOSE semantics.
    const uint8_t previous = dos_find_channel(unit, secondary);
    if (previous != DOS_UNUSED) {
        free_channel(unit, previous);
    }
    if (model != DOS_MODEL_4040) {
        unit->selected_drive = unit->last_drive;
    }
    // Capture host media identity for subsequent sector operations. Merely
    // opening the RAM page does not require successful media binding here.
    dos_media_ref_t reference = {.unit = index, .slot = unit->selected_drive};
    dos_media_reference(media, index, reference.slot, &reference);
    const uint8_t channel = allocate_channel(unit, reference, secondary, automatic ? 1 : 0);
    if (channel == DOS_UNUSED) {
        // Match OB10's ordering: an explicit page reservation can survive
        // logical-channel exhaustion even though no channel was published.
        command_error(unit, model, secondary, DOS_STATUS_NO_CHANNEL);
        return;
    }
    dos_channel_t* const state = &unit->channels[channel];
    if (automatic) {
        // GETBUF chooses the page and initializes its last-job drive.
        buffer = state->buffers[0];
    } else {
        state->buffers[0] = buffer;
        if (model != DOS_MODEL_4040) {
            const uint16_t bit = 1u << buffer;
            unit->buffer_drives = (unit->buffer_drives & (uint16_t)~bit) | (reference.slot != 0 ? bit : 0);
        }
        // 4040 explicit buffers retain LSTJOB. DOS 2.7 refreshes it in OB10.
        reference = (dos_media_ref_t){.unit = index, .slot = (unit->buffer_drives >> buffer) & 1u};
        dos_media_reference(media, index, reference.slot, &reference);
        state->media = reference;
    }

    // OB30 sets LSTCHR=$FF, BUFTAB=1, and CHNDAT to the binary page number
    // (not bytes[0]). The initial response has no EOI and does not clear RAM.
    state->access = DOS_ACCESS_DIRECT;
    state->position = 1;
    state->direct_last = DISKIMAGE_SECTOR_SIZE - 1u;
    state->direct_byte = buffer;
    command_end(unit, model);
}

// Accept OPEN, handling special names or retaining a directory-search job.
// Finish preceding work first. Special names may perform synchronous disk I/O.
// Reject invalid requests with status instead of starting another job.
void dos_open(dos_unit_t* const unit, dos_media_bank_t* const media, const unsigned int index, const uint8_t secondary,
              const uint8_t* const request, unsigned int length) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/open
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/open
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/lookup
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/lookup
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/opchnl
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/opchnl
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tst2
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tst2
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/begin
    //
    // ROM open:OPEN parses the collected command, FFST searches, OP90 checks
    // read eligibility, and OPREAD calls OPNRCH. Splitting ordinary lookup
    // into dos_work is a firmware scheduling adaptation. That continuation
    // handles multi-drive search and REL construction. '$', '#' and retained
    // '*' requests can instead finish here, including their required I/O.
    vet(!dos_work_pending(unit), "native OPEN requires its preceding job to complete");
    const dos_model_t model = media->units[index].model;
    if (unit->open.rel_phase != DOS_OPEN_REL_NONE) {
        // Retained ADDFIL context must survive a failed creation. CLOSE or
        // lifecycle finalization retries it before another OPEN may reuse it.
        dos_status(unit, model, DOS_STATUS_NO_CHANNEL, 0, 0);
        return;
    }
    const uint8_t retained = dos_find_channel(unit, secondary);
    if (retained != DOS_UNUSED && unit->channels[retained].file_type == DISKIMAGE_FTYPE_REL) {
        clear_rel_preflight(&unit->channels[retained]);
    }
    if (retained != DOS_UNUSED && unit->channels[retained].file_type == DISKIMAGE_FTYPE_REL &&
        (rel_owned_job_pending(&unit->channels[retained]) ||
         unit->channels[retained].rel.input_phase != DOS_REL_INPUT_IDLE)) {
        // Host fault retention outlives the ordered command tag. A new
        // name must not discard a failed CLOSE/growth or captured input.
        dos_status(unit, model, DOS_STATUS_NO_CHANNEL, 0, 0);
        return;
    }

    // ROM tst2:L42 collects bounded input. The approved 4040 revision-2 pointer
    // limit is 59, matching DOS 2.7, not the older source's 41. CMDSET applies
    // the logical 58-byte limit after removing a trailing CR or CR-plus-one.
    if (length > DOS_COMMAND_RECEIVE_CAPACITY) {
        command_error(unit, model, secondary, DOS_STATUS_COMMAND_TOO_LONG);
        return;
    }
    uint8_t command[DOS_COMMAND_RECEIVE_CAPACITY];
    memcpy(command, unit->input.bytes, sizeof(command));
    memcpy(command, request, length);
    const uint8_t* const input = command;
    if (length > 1u) {
        if (input[length - 1u] == '\r') {
            --length;
        } else if (input[length - 2u] == '\r') {
            length -= 2u;
        }
    }
    if (length > DOS_COMMAND_LIMIT) {
        command_error(unit, model, secondary, DOS_STATUS_COMMAND_TOO_LONG);
        return;
    }
    if (length != 0 && input[0] == '#') {
        open_direct(unit, media, index, secondary, input, length);
        return;
    }

    // ROM parsex:PARSXQ runs OKERR with the prior DRVNUM before entering OPEN.
    // LOADIR (SA 0 '$') returns via RTS without ENDCMD, leaving that status
    // until GETERC's terminal CR formats ERRTS0 with the newly selected DRVNUM.
    dos_status(unit, model, DOS_STATUS_OK, 0, 0);
    if (length != 0 && input[0] == '$') {
        open_directory(unit, media, index, secondary, input, length);
        return;
    }

    // ROM open:OP02 reloads the retained program link before PRSCLN/CKTM
    // inspect any suffix. When PRGTRK is zero, OP0415 instead resets DRVNUM
    // and LSTDRV to drive 0, sets PRG TYPFLG, and runs INITDR before OP042.
    const bool load_star = secondary == IEEE_LOAD_CHANNEL && length != 0 && input[0] == '*';
    const bool last_program = load_star && unit->last_program_track != 0;
    const bool first_program = load_star && !last_program;
    if (first_program) {
        unit->selected_drive = 0;
        unit->last_drive = 0;
        free_drive_channels(unit, 0);
        unit->bam[0] = (dos_bam_t){0};
        unit->free_blocks[0] = 0;
        unit->free_blocks_valid[0] = false;

        dos_media_ref_t reference;
        if (dos_media_reference(media, index, 0, &reference) != DOS_MEDIA_OK) {
            dos_status(unit, model, DOS_STATUS_NOT_READY, 0, 0);
            return;
        }
        unit->initialize = (dos_initialize_work_t){
            .first_drive = 0,
            .slots = 1u,
            .started = true,
            .pending = true,
        };
        unit->initialize.media[0] = reference;
        while (unit->initialize.pending) {
            initialize_work(unit, media);
        }
        if (unit->initialize.failed) {
            return;
        }
    }

    // ROM open:OP40 makes SA 0/1 LOAD/SAVE with a PRG default. Omitted drives
    // in ONEDRV/ALLDRS default from LSTDRV.
    uint8_t drive = unit->last_drive;
    dos_open_work_t parsed = {.first_program = first_program};
    if (!last_program && (length == 0 || !dos_open_parse(input, length, &drive, &parsed))) {
        command_error(unit, model, secondary, length == 0 ? DOS_STATUS_INVALID_NAME : DOS_STATUS_SYNTAX);
        return;
    }
    if (secondary < 2) {
        parsed.access = secondary == IEEE_SAVE_CHANNEL ? DOS_ACCESS_WRITE : DOS_ACCESS_READ;
        if (parsed.type == 0) {
            parsed.type = DISKIMAGE_FTYPE_PRG;
        }
    }
    if (last_program) {
        drive = unit->last_program_drive;
    }

    // ROM lookup works against DRVNUM. Save that selection and capture the
    // host media identity so deferred work cannot read a replacement image.
    // Host policy reports absent media immediately as NOT_READY (74).
    unit->selected_drive = drive;
    dos_media_ref_t reference;
    if (dos_media_reference(media, index, drive, &reference) != DOS_MEDIA_OK) {
        if (!parsed.default_drive || parsed.access == DOS_ACCESS_WRITE || last_program ||
            dos_media_reference(media, index, drive ^ 1u, &reference) != DOS_MEDIA_OK) {
            command_error(unit, model, secondary, DOS_STATUS_NOT_READY);
            return;
        }
        drive ^= 1u;
        unit->selected_drive = drive;
        parsed.default_drive = false;
    }
    if (last_program) {
        const uint8_t previous = dos_find_channel(unit, secondary);
        if (previous != DOS_UNUSED) {
            if (unit->channels[previous].file_type != DISKIMAGE_FTYPE_REL &&
                unit->channels[previous].access != DOS_ACCESS_READ &&
                unit->channels[previous].access != DOS_ACCESS_DIRECT &&
                !finish_channel(unit, media, &unit->channels[previous])) {
                return;
            }
            free_channel(unit, previous);
        }
        const uint8_t channel = allocate_channel(unit, reference, secondary, 2);
        if (channel == DOS_UNUSED) {
            command_error(unit, model, secondary, DOS_STATUS_NO_CHANNEL);
        } else if (!load_buffer(unit, media, &unit->channels[channel], unit->last_program_track,
                                unit->last_program_sector)) {
            free_channel(unit, channel);
            command_error(unit, model, secondary, DOS_STATUS_READ_ERROR);
        } else {
            const uint8_t* const bytes = unit->buffers[unit->channels[channel].buffers[0]].bytes;
            if (bytes[0] == 0 && bytes[1] == DISKIMAGE_SECTOR_LINK_SIZE) {
                unit->channels[channel].singleton = 1;
            }
            command_end(unit, model);
        }
        return;
    }

    // ROM lookup:SRCHST opens an internal directory channel at 18/1 or
    // DIRTRK/1. Retain that starting link in a scratch-backed job instead,
    // so lookup can yield without allocating a file channel prematurely.
    const uint8_t scratch = get_buffer(unit), scratch_second = get_buffer(unit);
    if (scratch == DOS_UNUSED || scratch_second == DOS_UNUSED) {
        if (scratch != DOS_UNUSED) {
            unit->buffer_use &= (uint16_t)~(1u << scratch);
        }
        command_error(unit, model, secondary, DOS_STATUS_NO_CHANNEL);
        return;
    }

    // Retain name/type/SA and the starting link for dos_work. Keep scratch
    // ownership across yields, leaving any old channel intact until a match.
    parsed.media = reference;
    parsed.track = directory_track(model);
    parsed.sector = DOS_DIRECTORY_FIRST_SECTOR;
    parsed.secondary = secondary;
    parsed.scratch = scratch;
    parsed.scratch_second = scratch_second;
    parsed.pending = true;
    parsed.creation_drive = drive;
    unit->open = parsed;
}

// NXDRBK links the old tail before initializing its new directory block.
static bool finish_directory_growth(dos_unit_t* const unit, dos_media_bank_t* const media,
                                    dos_channel_t* const channel) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tst4
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tst4
    //
    // NXDRBK writes the old tail's successor before clearing the new block
    // and installing its terminal 0/$FF link. Allocation already happened.
    uint8_t bytes[DISKIMAGE_SECTOR_SIZE];
    // Reread the old tail so unrelated entries survive a delayed retry.
    if (!storage_error(
            unit, media, channel->media,
            read_sector(unit, media, channel->media, channel->directory_track, channel->grow_from_sector, bytes), false,
            channel->directory_track, channel->grow_from_sector)) {
        return false;
    }
    bytes[0] = channel->directory_track;
    bytes[1] = channel->directory_sector;
    if (!write_sector(unit, media, channel->media, channel->directory_track, channel->grow_from_sector, bytes)) {
        return false;
    }
    // Do not publish the first entry until this empty successor is durable.
    memset(bytes, 0, sizeof(bytes));
    bytes[1] = DOS_UNUSED;
    if (!write_sector(unit, media, channel->media, channel->directory_track, channel->directory_sector, bytes)) {
        return false;
    }
    // Keep both coordinates pending on failure so either write can be retried.
    channel->grow_pending = false;
    return true;
}

// APPEND traverses through GCBYTE/RDLNK, yielding between synchronous host reads.
static void append_work(dos_unit_t* const unit, dos_media_bank_t* const media, dos_open_work_t* const work,
                        const bool report) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/open
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/open
    //
    // APPEND reads through GCBYTE until the last-record flag, then RDLNK
    // positions after the final occupied byte (or WRT0 obtains a new block).
    // C follows one sector link per call rather than blocking the scheduler.
    const uint8_t index = work->append_channel - 1u;
    dos_channel_t* const channel = &unit->channels[index];
    const dos_model_t model = media->units[channel->media.unit].model;
    dos_buffer_t* const buffer = &unit->buffers[channel->buffers[channel->active]];
    if (buffer->bytes[0] != 0) {
        // The image-size visit limit is a host corruption safeguard.
        const unsigned int limit =
            media->units[channel->media.unit].slots[channel->media.slot].io.image.size / DISKIMAGE_SECTOR_SIZE;
        if (channel->traversed++ >= limit) {
            dos_status(unit, model, DOS_STATUS_DIRECTORY_ERROR, buffer->track, buffer->sector);
        } else {
            const uint8_t track = buffer->bytes[0], sector = buffer->bytes[1];
            channel->active ^= 1u;
            if (load_buffer(unit, media, channel, track, sector)) {
                ++channel->blocks;
                return;
            }
            dos_status(unit, model, DOS_STATUS_READ_ERROR, track, sector);
        }
        // Before reaching the tail this is still a read-only traversal.
        free_channel(unit, index);
        // Byte 1 holds the last occupied offset, so append starts one byte later.
        work->pending = false;
        return;
    }
    work->pending = false;
    channel->position = buffer->bytes[1] + 1u;
    if (channel->position < DISKIMAGE_SECTOR_LINK_SIZE) {
        dos_status(unit, model, DOS_STATUS_DIRECTORY_ERROR, buffer->track, buffer->sector);
        free_channel(unit, index);
        return;
    }
    // Mark the entry unclosed before accepting PUT data. Storage failures
    // here retain the channel, unlike failures during the read-only walk.
    if ((report && !update_directory(unit, media, channel, false)) ||
        (channel->position == DISKIMAGE_SECTOR_SIZE && !advance_write(unit, media, channel))) {
        channel->failed = true;
        if (unit->status_code == DOS_STATUS_DISK_FULL) {
            free_channel(unit, index);
        }
        return;
    }
    if (report) {
        command_end(unit, model);
    }
}

// OPNWCH/ADDFIL construct a new chain, or reserve a replacement's alternate link.
static bool open_write(dos_unit_t* const unit, dos_media_bank_t* const media, dos_channel_t* const channel,
                       const dos_open_work_t* const work, const bool existing) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/opchnl
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/opchnl
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/addfil
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/addfil
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tst4
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tst4
    //
    // OPNWCH/INTPNT allocate the initial data block and start its cursor
    // past the link. ADDFIL uses a deleted entry or NXDRBK grows the directory.
    // The C caller has already allocated the logical channel and buffers.
    channel->access = DOS_ACCESS_WRITE;
    // Until directory publication is possible, CLOSE must reclaim only the
    // initial allocation rather than write to nonexistent entry coordinates.
    channel->closing = DOS_CLOSE_ABORT_OPEN;
    channel->file_type = work->type != 0 ? work->type : existing ? channel->file_type : DISKIMAGE_FTYPE_SEQ;
    channel->replaced = existing;
    memcpy(channel->pattern, work->name, sizeof(channel->pattern));
    uint8_t track = 0, sector = work->last_sector;
    channel->first_track = 0;
    if (!allocate_sector(unit, media, channel->media, &track, &sector, true)) {
        return false;
    }
    channel->first_track = track;
    channel->first_sector = sector;
    dos_buffer_t* const buffer = &unit->buffers[channel->buffers[0]];
    buffer->track = track;
    buffer->sector = sector;
    buffer->resident = true;
    channel->position = DISKIMAGE_SECTOR_LINK_SIZE;
    channel->ready = false;
    if (!existing) {
        // Prefer the deleted slot retained by lookup. Replacement keeps its
        // original entry and publishes the new chain through alternate links.
        channel->directory_track = directory_track(media->units[channel->media.unit].model);
        channel->directory_sector = work->empty_sector;
        channel->directory_entry = work->empty_entry;
        if (work->empty_track == 0) {
            // NXDRBK temporarily uses directory interleave 3 instead of the
            // model's data interleave. Retain both ends for retryable growth.
            unsigned int sectors;
            const diskimage_type_t type = media->units[channel->media.unit].slots[channel->media.slot].io.image.type;
            if (!diskimage_track_sectors(type, channel->directory_track, &sectors)) {
                return false;
            }
            unsigned int start = work->last_sector + DOS_DIRECTORY_INTERLEAVE;
            if (start > sectors) {
                start -= sectors;
                if (start != 0) {
                    --start;
                }
            }
            if (!allocate_on_track(unit, media, channel->media, channel->directory_track, start,
                                   &channel->directory_sector)) {
                return false;
            }
            channel->directory_entry = 0;
            channel->grow_from_sector = work->last_sector;
            channel->grow_pending = true;
        }
    }
    // Once coordinates are reserved, failed publication retains writable
    // state for finalization instead of leaking the new block.
    channel->closing = DOS_CLOSE_DATA;
    channel->directory_dirty = true;
    return update_directory(unit, media, channel, false);
}

// Complete OPNRCH/OPNWCH, then ADDFIL, without borrowing a fourth REL page.
static void public_rel_open_work(dos_unit_t* const unit, dos_media_bank_t* const media) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/addfil
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/addfil
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tst4
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tst4
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/opchnl
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/opchnl
    //
    // OPEN runs OPNRCH/OPNWCH before ADDFIL, whose NXDRBK may extend the
    // directory. This host continuation retains publication context separately
    // from the channel's three pages. Late directory allocation is tracked for
    // lifecycle persistence rather than silently adding MAPOUT to CLSREL.
    dos_open_work_t* const work = &unit->open;
    const uint8_t index = work->append_channel - 1u;
    dos_channel_t* const state = &unit->channels[index];
    const dos_model_t model = state->rel_model;
    const bool creation = work->access == DOS_ACCESS_WRITE;
    vet(state->allocated && state->file_type == DISKIMAGE_FTYPE_REL, "public REL OPEN requires its retained owner");
    if (work->rel_phase == DOS_OPEN_REL_PREPARE && !state->failed) {
        if (state->rel.record.result == DOS_REL_RECORD_PENDING) {
            if (creation) {
                rel_create_work(unit, media, state);
            } else {
                rel_work(unit, media);
            }
        }
        if (!state->failed && state->rel.record.result == DOS_REL_RECORD_PENDING) {
            return;
        }
        if (!state->failed) {
            state->ready = false;
            work->rel_phase = creation ? DOS_OPEN_REL_DIRECTORY : DOS_OPEN_REL_NONE;
        }
    }
    if (!state->failed && work->rel_phase == DOS_OPEN_REL_DIRECTORY) {
        if (work->empty_track == 0) {
            // NXDRBK reserves its successor only after OPNWCH/OROW.
            unsigned int sectors;
            const uint8_t track = directory_track(model);
            const diskimage_type_t type = media->units[state->media.unit].slots[state->media.slot].io.image.type;
            vet(diskimage_track_sectors(type, track, &sectors), "REL directory requires native geometry");
            unsigned int start = work->last_sector + DOS_DIRECTORY_INTERLEAVE;
            if (start > sectors) {
                start -= sectors;
                if (start != 0) {
                    --start;
                }
            }
            state->failed = !allocate_on_track(unit, media, state->media, track, start, &work->empty_sector);
            if (!state->failed) {
                unit->rel_directory_bam |= (uint8_t)(1u << state->media.slot);
                work->empty_track = track;
                work->empty_entry = 0;
                work->last_track = 0;
                state->directory_track = track;
                state->directory_sector = work->empty_sector;
                state->directory_entry = 0;
                work->rel_phase = DOS_OPEN_REL_GROW_LINK;
            }
        } else {
            work->rel_phase = DOS_OPEN_REL_PUBLISH;
        }
        return;
    }
    if (!state->failed && work->rel_phase == DOS_OPEN_REL_GROW_LINK) {
        uint8_t bytes[DISKIMAGE_SECTOR_SIZE];
        state->failed =
            !storage_error(unit, media, state->media,
                           read_sector(unit, media, state->media, work->empty_track, work->last_sector, bytes), false,
                           work->empty_track, work->last_sector);
        if (!state->failed) {
            // NXDRBK persists the old tail, not an empty new directory page.
            bytes[0] = work->empty_track;
            bytes[1] = work->empty_sector;
            state->failed = !write_sector(unit, media, state->media, work->empty_track, work->last_sector, bytes);
            if (!state->failed) {
                work->rel_phase = DOS_OPEN_REL_PUBLISH;
            }
        }
        return;
    }
    if (!state->failed && work->rel_phase == DOS_OPEN_REL_PUBLISH) {
        uint8_t bytes[DISKIMAGE_SECTOR_SIZE];
        if (work->last_track == 0) {
            memset(bytes, 0, sizeof(bytes));
            bytes[1] = DOS_DIRECTORY_LAST_MARKER;
        } else {
            state->failed =
                !storage_error(unit, media, state->media,
                               read_sector(unit, media, state->media, work->empty_track, work->empty_sector, bytes),
                               false, work->empty_track, work->empty_sector);
        }
        if (!state->failed) {
            // ADDFIL preserves the slot's link bytes, publishes closed REL
            // immediately and leaves its block count zero until CLSDIR.
            uint8_t* const entry = bytes + work->empty_entry;
            const dos_buffer_t* const first = &unit->buffers[state->buffers[0]];
            memset(entry + DOS_DIRECTORY_TYPE_OFFSET, 0, DISKIMAGE_DIRECTORY_ENTRY_SIZE - DOS_DIRECTORY_TYPE_OFFSET);
            entry[DOS_DIRECTORY_TYPE_OFFSET] = DOS_FILE_CLOSED_MASK | DISKIMAGE_FTYPE_REL;
            entry[DOS_DIRECTORY_TRACK_OFFSET] = first->track;
            entry[DOS_DIRECTORY_SECTOR_OFFSET] = first->sector;
            memcpy(entry + DOS_DIRECTORY_NAME_OFFSET, work->name, sizeof(work->name));
            entry[DOS_DIRECTORY_SIDE_TRACK] = state->rel_root_track;
            entry[DOS_DIRECTORY_SIDE_SECTOR] = state->rel_root_sector;
            entry[DOS_DIRECTORY_RECORD_SIZE] = state->rel.record.size;
            state->failed = !write_sector(unit, media, state->media, work->empty_track, work->empty_sector, bytes);
            if (!state->failed) {
                state->directory_track = work->empty_track;
                state->directory_sector = work->empty_sector;
                state->directory_entry = work->empty_entry;
                work->rel_phase = DOS_OPEN_REL_NONE;
            }
        }
    }
    if (state->failed) {
        // Read-only OPEN has no persistent mutation to retain. Creation
        // keeps its pages, allocations, name and exact publication phase.
        work->pending = false;
        if (!creation) {
            free_channel(unit, index);
        }
        return;
    }
    if (work->rel_phase == DOS_OPEN_REL_NONE) {
        work->pending = false;
        work->append_channel = 0;
        rel_read_state(unit, state);
        if (state->secondary < 2) {
            const dos_buffer_t* const active = &unit->buffers[state->buffers[state->rel.record.active]];
            unit->last_program_track = active->track;
            unit->last_program_sector = active->sector;
            unit->last_program_drive = state->media.slot;
        }
        if (unit->command != DOS_COMMAND_COPY) {
            command_end(unit, model);
        }
    }
}

// Retry only a retained public OPEN before CLOSE or storage-only finalization.
static bool finish_public_rel_open(dos_unit_t* const unit, dos_media_bank_t* const media, const uint8_t channel) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/opchnl
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/opchnl
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/addfil
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/addfil
    //
    // No direct ROM entry: CLOSE/lifecycle teardown may retry retained host
    // OPNWCH/ADDFIL work before touching its owner. Preserve phase and resources,
    // and return incomplete for RS=0 instead of hanging in native NULBUF.
    dos_open_work_t* const work = &unit->open;
    if (work->rel_phase == DOS_OPEN_REL_NONE || work->append_channel != channel + 1u) {
        return true;
    }
    dos_channel_t* const state = &unit->channels[channel];
    state->failed = false;
    work->pending = true;
    while (work->pending) {
        if (state->rel.record.size == 0 && state->rel.record.phase == DOS_REL_RECORD_CREATE_DATA) {
            return false;
        }
        public_rel_open_work(unit, media);
    }
    return !state->failed && work->rel_phase == DOS_OPEN_REL_NONE;
}

// Release COPY's internal channels and retire its job without changing status.
// Finalize successful output before calling: this cleanup never closes a writer.
static void copy_finish(dos_unit_t* const unit) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tst4
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tst4
    //
    // FREICH frees IRSA and IWSA through FRECHN, not CLSCHN. Mirror that
    // resource release so error cleanup does not mark partial output closed.
    // Pending/command fields are cooperative scheduling state, not ROM fields.
    dos_copy_work_t* const work = &unit->copy;

    // Release only allocated channels, including partially constructed jobs.
    if (work->reader != DOS_UNUSED && unit->channels[work->reader].allocated) {
        free_channel(unit, work->reader);
    }
    if (work->writer != DOS_UNUSED && unit->channels[work->writer].allocated) {
        free_channel(unit, work->writer);
    }
    // Preserve the completion/error record already selected by the caller.
    work->pending = false;
    unit->command = DOS_COMMAND_IDLE;
}

// Reuse an internal reader for an ordinary or three-page REL COPY source.
// Return false with status on failure, leaving channel cleanup to the caller.
static bool copy_read_start(dos_unit_t* const unit, dos_media_bank_t* const media, const uint8_t index,
                            const dos_copy_file_t* const file) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/rename
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/rename
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/opchnl
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/opchnl
    //
    // OPIRFL opens the source directory through OPNIRD, then OPREAD reuses
    // that channel for file data. For ordinary files it resets SETPNT to 2,
    // so GIBYTE starts at payload rather than IEEE's prepared-byte cursor.
    dos_copy_work_t* const work = &unit->copy;
    dos_channel_t* const channel = &unit->channels[index];
    if (channel->buffers[2] != DOS_UNUSED) {
        unit->buffer_use &= (uint16_t)~(1u << channel->buffers[2]);
        channel->buffers[2] = DOS_UNUSED;
    }

    // Bind the matched disk/entry and restart traversal without reallocating
    // the two pages, preserving the ROM's allocation-visible page contents.
    channel->media = work->media[file->drive & 1u];
    const dos_model_t model = media->units[channel->media.unit].model;
    const uint8_t first_track = model == DOS_MODEL_4040 ? (uint8_t)(file->track & 0x3fu) : file->track;
    channel->active = 0;
    channel->traversed = 1;
    channel->blocks = 0;
    channel->file_type = file->type & DOS_FILE_TYPE_MASK;
    channel->first_track = first_track;
    channel->first_sector = file->sector;
    channel->directory_track = file->directory_track;
    channel->directory_sector = file->directory_sector;
    channel->directory_entry = file->directory_entry;
    memcpy(channel->pattern, file->name, sizeof(channel->pattern));
    // The same raw coordinates on another disk must not hit the old buffer.
    unit->buffers[channel->buffers[0]].resident = false;
    unit->buffers[channel->buffers[1]].resident = false;
    unit->selected_drive = channel->media.slot;
    // OPIRFL first opens the directory on IRSA. STRDBL can prefetch its
    // successor before OPREAD reuses those same two buffers for file data.
    // Unused bytes survive this reuse and later COPY allocations expose them.
    dos_buffer_t* const initial = &unit->buffers[channel->buffers[0]];
    dos_buffer_t* const alternate = &unit->buffers[channel->buffers[1]];
    if (!storage_error(
            unit, media, channel->media,
            read_sector(unit, media, channel->media, file->directory_track, file->directory_sector, initial->bytes),
            false, file->directory_track, file->directory_sector)) {
        return false;
    }
    if (initial->bytes[0] != 0 &&
        !storage_error(unit, media, channel->media,
                       read_sector(unit, media, channel->media, initial->bytes[0], initial->bytes[1], alternate->bytes),
                       false, initial->bytes[0], initial->bytes[1])) {
        return false;
    }
    const uint8_t root_track = initial->bytes[file->directory_entry + DOS_DIRECTORY_SIDE_TRACK];
    const uint8_t root_sector = initial->bytes[file->directory_entry + DOS_DIRECTORY_SIDE_SECTOR];
    const uint8_t record_size = initial->bytes[file->directory_entry + DOS_DIRECTORY_RECORD_SIZE];
    // OPNRCH/STRDBL replace the first page with file data, then prefetch its
    // successor when linked. A terminal first block leaves alternate residue.
    if (!load_buffer(unit, media, channel, first_track, file->sector)) {
        dos_status(unit, model, DOS_STATUS_READ_ERROR, first_track, file->sector);
        return false;
    }
    dos_media_result_t prefetch_result = DOS_MEDIA_OK;
    if (initial->bytes[0] != 0) {
        alternate->track = initial->bytes[0];
        alternate->sector = initial->bytes[1];
        prefetch_result =
            read_sector(unit, media, channel->media, alternate->track, alternate->sector, alternate->bytes);
        alternate->failed = prefetch_result != DOS_MEDIA_OK;
        alternate->resident = !alternate->failed;
        // STRDBL submits REL prefetch without waiting. SETLST/NRBUF must
        // observe its failure only when that following page is needed.
        if (channel->file_type != DISKIMAGE_FTYPE_REL &&
            !storage_error(unit, media, channel->media, prefetch_result, false, alternate->track, alternate->sector)) {
            return false;
        }
    }
    if (channel->file_type == DISKIMAGE_FTYPE_REL) {
        channel->buffers[2] = get_buffer(unit);
        if (channel->buffers[2] == DOS_UNUSED) {
            dos_status(unit, model, DOS_STATUS_NO_CHANNEL, 0, 0);
            return false;
        }
        if (record_size == 0) {
            dos_status(unit, model, DOS_STATUS_DIRECTORY_ERROR, 0, 0);
            return false;
        }
        channel->rel = (dos_rel_reader_t){0};
        dos_rel_channel_prepare_open(unit, index, model, root_track, root_sector, first_track, file->sector,
                                     record_size);
        channel->rel.record.phase = DOS_REL_RECORD_OPEN_SIDE;
        if (initial->bytes[0] != 0) {
            channel->rel.record.following = alternate->resident;
            channel->rel.record.following_failed = alternate->failed;
            if (alternate->failed) {
                channel->rel.record.lookup.media_result = prefetch_result;
            }
        }
    }
    return true;
}

// Resolve COPY lookup results into an append or new-output job.
// Publish failures and release internal resources before returning.
static void copy_lookup_finish(dos_unit_t* const unit, dos_media_bank_t* const media) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/rename
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/rename
    //
    // CHKIN checks all source entries before CHKIO rejects existing output.
    // COPY/COP05 instead rebinds the first source as IWSA for self-concat,
    // while CY creates a new file whose type comes from the first source.
    dos_copy_work_t* const work = &unit->copy;
    const dos_copy_file_t* const target = &work->files[0];
    const dos_copy_file_t* const first = &work->files[1];
    const dos_model_t model = media->units[work->media[0].unit].model;
    // DOS 2.7 CMPCHK keeps PATTYP's pattern flag after FIXIT replaces the
    // target name. A matching existing target makes LK25/COMPAR repeat
    // the same entry forever. 4040 tests FILTRK instead and reaches 63.
    // Retain the pending command cooperatively rather than spinning the MCU.
    if (model != DOS_MODEL_4040 && work->all_files &&
        work->files[DOS_COPY_PATTERN_INDEX].type == DOS_COPY_PATTERN_FLAG && (work->found & 1u)) {
        work->phase = DOS_COPY_MATCH_WAIT;
        return;
    }
    // Preserve missing-source precedence even when the target already exists.
    // 4040 CHKIN masks FILTRK with $7F, while DOS 2.7 tests all 8 bits.
    for (unsigned int index = work->count - 1u; index != 0; --index) {
        const uint8_t valid_track =
            model == DOS_MODEL_4040 ? (uint8_t)(work->files[index].track & 0x7fu) : work->files[index].track;
        if (!(work->found & (1u << index)) || valid_track == 0) {
            dos_status(unit, model, DOS_STATUS_NOT_FOUND, 0, 0);
            copy_finish(unit);
            return;
        }
    }
    work->source = 1;
    // Self-concat requires the same resolved entry and additional sources,
    // not merely equal filename bytes. COPY rejects PRG/REL append types.
    if ((work->found & 1u) && work->count >= 3u && target->drive == first->drive &&
        target->directory_track == first->directory_track && target->directory_sector == first->directory_sector &&
        target->directory_entry == first->directory_entry) {
        const uint8_t type = first->type & DOS_FILE_TYPE_MASK;
        if (type != DISKIMAGE_FTYPE_SEQ && type != DISKIMAGE_FTYPE_USR) {
            dos_status(unit, model, DOS_STATUS_TYPE_MISMATCH, 0, 0);
            copy_finish(unit);
            return;
        }
        // Native COPY moves IRSA's existing channel to IWSA before APPEND.
        work->writer = work->reader;
        work->reader = DOS_UNUSED;
        dos_channel_t* const writer = &unit->channels[work->writer];
        writer->secondary = DOS_INTERNAL_WRITE_SECONDARY;
        writer->access = DOS_ACCESS_APPEND;
        if (!copy_read_start(unit, media, work->writer, first)) {
            copy_finish(unit);
            return;
        }
        // STRDBL/RDBUF count the initial read too. COPY keeps that count
        // when converting the source channel to a writer, then CLSWRT adds
        // its write count. Native self-concat can overstate the chain length.
        writer->blocks = 1;
        work->source = 2;
        work->phase = DOS_COPY_APPEND;
        return;
    }
    // CY runs CHKIO before loading the target's DRVNUM, so error 63 retains
    // LOOKUP's final drive in DOS 2.7's status suffix.
    if (work->found & 1u) {
        dos_status(unit, model, DOS_STATUS_FILE_EXISTS, 0, 0);
        copy_finish(unit);
        return;
    }
    // CY opens IWSA and ADDFIL publishes an unclosed entry before data copying.
    const dos_media_ref_t reference = work->media[target->drive];
    unit->selected_drive = target->drive;
    const bool relative = (first->type & DOS_FILE_TYPE_MASK) == DISKIMAGE_FTYPE_REL;
    uint8_t initial_track = 0, initial_sector = work->last_sector;
    if (relative && !allocate_sector(unit, media, reference, &initial_track, &initial_sector, true)) {
        copy_finish(unit);
        return;
    }
    work->writer = allocate_channel(unit, reference, DOS_INTERNAL_WRITE_SECONDARY, 2);
    if (work->writer == DOS_UNUSED) {
        dos_status(unit, model, DOS_STATUS_NO_CHANNEL, 0, 0);
        copy_finish(unit);
        return;
    }
    dos_open_work_t creation = {
        .type = first->type & DOS_FILE_TYPE_MASK,
        .empty_track = work->empty_track,
        .empty_sector = work->empty_sector,
        .empty_entry = work->empty_entry,
        .last_sector = work->last_sector,
        .last_track = directory_track(model),
    };
    memcpy(creation.name, target->name, sizeof(creation.name));
    if (work->empty_target) {
        // TRCMBF reads '=' once even for an empty target. ADDFIL then clears
        // the reserved fields, unlike RENAME's extra padding-byte spill.
        creation.name[0] = '=';
    }
    if (relative) {
        dos_channel_t* const state = &unit->channels[work->writer];
        state->buffers[2] = get_buffer(unit);
        if (state->buffers[2] == DOS_UNUSED) {
            dos_status(unit, model, DOS_STATUS_NO_CHANNEL, 0, 0);
            copy_finish(unit);
            return;
        }
        state->file_type = DISKIMAGE_FTYPE_REL;
        state->rel = (dos_rel_reader_t){0};
        state->ready = false;
        dos_rel_channel_create(unit, work->writer, model, initial_track, initial_sector, work->record_size);
        creation.media = reference;
        creation.access = DOS_ACCESS_WRITE;
        creation.pending = true;
        creation.append_channel = work->writer + 1u;
        creation.rel_phase = DOS_OPEN_REL_PREPARE;
        unit->open = creation;
        work->phase = DOS_COPY_REL_CREATE;
        return;
    }
    if (!open_write(unit, media, &unit->channels[work->writer], &creation, false)) {
        copy_finish(unit);
        return;
    }
    work->phase = DOS_COPY_SOURCE;
}

// Search one directory sector for COPY's unresolved source and target names.
// Retain search/allocation hints across yields and finish lookup at exhaustion.
static void copy_search(dos_unit_t* const unit, dos_media_bank_t* const media) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/lookup
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/lookup
    //
    // LOOKUP/SRCHST/SEARCH collect entry descriptors and COMPAR applies
    // OPTSCH's drive/default ordering. C retains that search in work instead
    // of blocking across the directory chain. COPY's names are literal here.
    dos_copy_work_t* const work = &unit->copy;
    const dos_media_ref_t reference = work->media[work->drive];
    const dos_model_t model = media->units[reference.unit].model;
    uint8_t* const bytes = unit->buffers[unit->channels[work->reader].buffers[0]].bytes;
    unit->selected_drive = work->drive;
    auto_initialize(unit, work->drive);
    // Bound chain visits by image size as a host corruption safeguard.
    const unsigned int limit = media->units[reference.unit].slots[reference.slot].io.image.size / DISKIMAGE_SECTOR_SIZE;
    if (++work->visited > limit) {
        dos_status(unit, model, DOS_STATUS_DIRECTORY_ERROR, work->track, work->sector);
        copy_finish(unit);
        return;
    }
    if (!storage_error(unit, media, reference, read_sector(unit, media, reference, work->track, work->sector, bytes),
                       false, work->track, work->sector)) {
        copy_finish(unit);
        return;
    }
    if (work->drive == work->files[0].drive) {
        work->last_sector = work->sector;
    }
    for (unsigned int offset = 0; offset < DISKIMAGE_SECTOR_SIZE; offset += DOS_DIRECTORY_LINE_SIZE) {
        const uint8_t* const entry = bytes + offset;
        if (entry[DOS_DIRECTORY_TYPE_OFFSET] == 0) {
            // Remember a deleted slot only on the destination disk for ADDFIL.
            if (work->drive == work->files[0].drive && work->empty_track == 0) {
                work->empty_track = work->track;
                work->empty_sector = work->sector;
                work->empty_entry = offset;
            }
            continue;
        }
        for (unsigned int index = work->count; index-- != 0;) {
            dos_copy_file_t* const file = &work->files[index];
            if (work->found & (1u << index)) {
                continue;
            }
            // An omitted drive becomes eligible on the alternate pass, while
            // an explicit drive remains restricted to its selected disk.
            if ((file->drive & 1u) != work->drive && (!(file->drive & DOS_COPY_DEFAULT_DRIVE) || work->scans == 2u)) {
                continue;
            }
            if (!name_matches(file->name, file->length, entry + DOS_DIRECTORY_NAME_OFFSET)) {
                continue;
            }
            // Save exact entry coordinates for source reads and self-concat.
            file->drive = (file->drive & DOS_COPY_DEFAULT_DRIVE) | work->drive;
            file->type = entry[DOS_DIRECTORY_TYPE_OFFSET];
            file->track = entry[DOS_DIRECTORY_TRACK_OFFSET];
            file->sector = entry[DOS_DIRECTORY_SECTOR_OFFSET];
            file->directory_track = work->track;
            file->directory_sector = work->sector;
            file->directory_entry = offset;
            if (work->record_size == 0) {
                work->record_size = entry[DOS_DIRECTORY_RECORD_SIZE];
            }
            if (file->track == 0 || (model == DOS_MODEL_4040 && (file->track & 0x80u) != 0) ||
                (model != DOS_MODEL_4040 && index == 0 && work->all_files &&
                 work->files[DOS_COPY_PATTERN_INDEX].type == DOS_COPY_PATTERN_FLAG)) {
                // CMPCHK leaves zero-track, 4040 bit-7 track, and DOS 2.7
                // pattern entries unresolved, making LK25/LK26 repeat COMPAR.
                work->phase = DOS_COPY_MATCH_WAIT;
                return;
            }
            work->found |= 1u << index;
        }
        if (work->found == (1u << work->count) - 1u) {
            copy_lookup_finish(unit, media);
            return;
        }
    }
    // Follow this directory before toggling drives. Yield after each sector.
    if (bytes[0] != 0) {
        work->track = bytes[0];
        work->sector = bytes[1];
        return;
    }
    if (work->scans != 0 && work->media[work->drive ^ 1u].identity != 0) {
        --work->scans;
        work->drive ^= 1u;
        work->track = directory_track(model);
        work->sector = DOS_DIRECTORY_FIRST_SECTOR;
        work->visited = 0;
        return;
    }
    copy_lookup_finish(unit, media);
}

// Select the next copy-all source and schedule its destination lookup.
// Retain the source directory iterator across each per-file COPY operation.
static void copy_all_next(dos_unit_t* const unit, dos_media_bank_t* const media) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/copyall
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/copyall
    //
    // MOVLP2/EXLP1 enumerate through FFST/FFRE. FIXIT saves search state,
    // TRFNME supplies the target name, and CY copies one entry before EXLP0
    // restores iteration. C uses saved coordinates rather than the ROM stack.
    dos_copy_work_t* const work = &unit->copy;
    const dos_media_ref_t reference = work->media[work->files[1].drive];
    const dos_model_t model = media->units[reference.unit].model;
    unit->selected_drive = reference.slot;
    auto_initialize(unit, reference.slot);
    // Limit sector visits as a host corruption safeguard, not a ROM timeout.
    const unsigned int limit = media->units[reference.unit].slots[reference.slot].io.image.size / DISKIMAGE_SECTOR_SIZE;
    if (work->all_entry == 0 && ++work->all_visited > limit) {
        dos_status(unit, model, DOS_STATUS_DIRECTORY_ERROR, work->all_track, work->all_sector);
        copy_finish(unit);
        return;
    }
    dos_channel_t* const reader = &unit->channels[work->reader];
    if (reader->buffers[2] != DOS_UNUSED) {
        unit->buffer_use &= (uint16_t)~(1u << reader->buffers[2]);
        reader->buffers[2] = DOS_UNUSED;
    }
    reader->file_type = DISKIMAGE_FTYPE_SEQ;
    dos_buffer_t* const buffer = &unit->buffers[reader->buffers[0]];
    dos_buffer_t* const alternate = &unit->buffers[reader->buffers[1]];
    reader->media = reference;
    reader->active = 0;
    // Per-file lookup/data reads reuse these pages, so reload the iterator's
    // saved sector rather than trusting its previous residency.
    buffer->resident = false;
    if (!load_buffer(unit, media, reader, work->all_track, work->all_sector)) {
        dos_status(unit, model, DOS_STATUS_READ_ERROR, work->all_track, work->all_sector);
        copy_finish(unit);
        return;
    }
    // OPNIRD/STRDBL prefetch the directory successor before CY reuses these pages.
    if (buffer->bytes[0] != 0 &&
        !storage_error(unit, media, reference,
                       read_sector(unit, media, reference, buffer->bytes[0], buffer->bytes[1], alternate->bytes), false,
                       buffer->bytes[0], buffer->bytes[1])) {
        copy_finish(unit);
        return;
    }
    // Save the next slot before handing this entry to the per-file state machine.
    while (work->all_entry < DISKIMAGE_SECTOR_SIZE / DOS_DIRECTORY_LINE_SIZE) {
        const unsigned int offset = work->all_entry++ * DOS_DIRECTORY_LINE_SIZE;
        const uint8_t* const entry = buffer->bytes + offset;
        if (entry[DOS_DIRECTORY_TYPE_OFFSET] == 0 ||
            !name_matches(work->files[DOS_COPY_PATTERN_INDEX].name, work->files[DOS_COPY_PATTERN_INDEX].length,
                          entry + DOS_DIRECTORY_NAME_OFFSET)) {
            continue;
        }
        dos_copy_file_t* const source = &work->files[1];
        source->type = entry[DOS_DIRECTORY_TYPE_OFFSET];
        source->track = entry[DOS_DIRECTORY_TRACK_OFFSET];
        source->sector = entry[DOS_DIRECTORY_SECTOR_OFFSET];
        source->directory_track = work->all_track;
        source->directory_sector = work->all_sector;
        source->directory_entry = offset;
        work->record_size = entry[DOS_DIRECTORY_RECORD_SIZE];
        memcpy(source->name, entry + DOS_DIRECTORY_NAME_OFFSET, sizeof(source->name));
        work->files[0].length =
            (uint8_t)command_name(source->name, DISKIMAGE_FILENAME_SIZE, 0, work->files[0].name);
        work->empty_target = work->files[0].length == 0;
        // FIXIT's LOOKUP searches only the destination. Preserve the source
        // descriptor obtained by FFST/FFRE and reset per-file creation state.
        work->files[0].track = 0;
        work->found = 1u << 1;
        work->drive = work->files[0].drive;
        work->scans = 0;
        work->visited = 0;
        work->track = directory_track(model);
        work->sector = DOS_DIRECTORY_FIRST_SECTOR;
        work->empty_track = 0;
        work->empty_sector = 0;
        work->empty_entry = 0;
        work->last_sector = 0;
        work->phase = DOS_COPY_SEARCH;
        return;
    }
    if (buffer->bytes[0] != 0) {
        work->all_track = buffer->bytes[0];
        work->all_sector = buffer->bytes[1];
        work->all_entry = 0;
        return;
    }
    // ENDIT reports success only after enumeration reaches the terminal link.
    command_end(unit, model);
    copy_finish(unit);
}

// Deliver one COPY byte or retain it in the REL writer with a resume phase.
// A queued REL byte is accepted, not yet committed or ready for the next byte.
static bool copy_put(dos_unit_t* const unit, dos_media_bank_t* const media, const uint8_t byte, const bool eoi,
                     const uint8_t resume) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/rename
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/rename
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/rel2
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/rel2
    //
    // COPY:CY15 sends DATA through PIBYTE, using the same WRTREL path as
    // bus input. No direct ROM entry for this host routing/queue helper:
    // ordinary output stores synchronously, REL retains byte/EOI across yields.
    dos_copy_work_t* const work = &unit->copy;
    dos_channel_t* const writer = &unit->channels[work->writer];
    if (writer->file_type != DISKIMAGE_FTYPE_REL) {
        return write_byte(unit, media, writer, byte);
    }
    // PIBYTE enters the same retained WRTREL owner as IEEE LISTEN.
    vet(writer->rel.input_phase == DOS_REL_INPUT_IDLE, "COPY requires its previous REL byte to complete");
    writer->rel.input = byte;
    writer->rel.input_eoi = eoi;
    writer->rel.input_phase = DOS_REL_INPUT_PUT;
    writer->ready = false;
    work->resume_phase = resume;
    work->phase = DOS_COPY_REL_PUT;
    return true;
}

// Advance ordered COPY, preserving native GIBYTE-before-CHNDAT semantics.
static void copy_work(dos_unit_t* const unit, dos_media_bank_t* const media) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/rename
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/rename
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tst4
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tst4
    //
    // COPY/CY10/CY15/CY20 stream each source through GIBYTE/PIBYTE, then
    // CLSCHN closes IWSA. C separates these operations into cooperative phases.
    // Internal GET calls tst4:GBYTE before sampling CHNDAT. It must not use
    // externally staged reads, whose singleton EOF behavior is different.
    dos_copy_work_t* const work = &unit->copy;
    const dos_model_t model = media->units[work->media[0].unit].model;
    if (work->phase == DOS_COPY_MATCH_WAIT || work->phase == DOS_COPY_REL_WAIT) {
        return;
    }
    if (work->phase == DOS_COPY_ALL_NEXT) {
        copy_all_next(unit, media);
        return;
    }
    if (work->phase == DOS_COPY_SEARCH) {
        copy_search(unit, media);
        return;
    }
    if (work->phase == DOS_COPY_REL_CREATE) {
        public_rel_open_work(unit, media);
        if (unit->channels[work->writer].failed) {
            copy_finish(unit);
        } else if (!unit->open.pending) {
            work->phase = DOS_COPY_SOURCE;
        }
        return;
    }
    if (work->phase == DOS_COPY_REL_END) {
        dos_channel_t* const reader = &unit->channels[work->reader];
        if (reader->failed) {
            copy_finish(unit);
            return;
        }
        if (reader->rel.record.result == DOS_REL_RECORD_PENDING) {
            rel_position_index_work(unit, media, reader);
            return;
        }
        vet(reader->rel.record.result == DOS_REL_RECORD_MISSING, "COPY requires completed source SSEND");
        work->end_group = reader->rel.record.lookup.address.group;
        work->end_side = reader->rel.record.lookup.address.side;
        work->end_index = reader->rel.record.lookup.address.index;
        reader->rel.record.result = work->resume_phase;
        reader->rel.record.phase = DOS_REL_RECORD_FOLLOWING;
        dos_channel_t* const writer = &unit->channels[work->writer];
        if (writer->file_type != DISKIMAGE_FTYPE_REL) {
            // CYEXT does not type-check IWSA. A fresh ordinary 8050 owner
            // waits on an unsubmitted side job. 8250 instead reaches 66.
            if (model == DOS_MODEL_8050) {
                work->phase = DOS_COPY_REL_WAIT;
            } else {
                dos_status(unit, model, DOS_STATUS_ILLEGAL_TRACK_SECTOR, 0, 0);
                copy_finish(unit);
            }
            return;
        }
        work->missing_writer = writer->rel.record.result == DOS_REL_RECORD_MISSING;
        writer->ready = false;
        writer->access = DOS_ACCESS_MODIFY;
        writer->rel_write &= DOS_REL_DIRTY_FIRST | DOS_REL_DIRTY_FOLLOWING | DOS_REL_WRITE_MODIFIED;
        writer->closing = DOS_GROW_REL_END;
        writer->rel.record.result = DOS_REL_RECORD_PENDING;
        writer->rel.record.phase = DOS_REL_RECORD_POSITION_END;
        work->phase = DOS_COPY_REL_EXTEND;
        return;
    }
    if (work->phase == DOS_COPY_REL_EXTEND) {
        dos_channel_t* const writer = &unit->channels[work->writer];
        if (writer->failed) {
            copy_finish(unit);
        } else if (rel_growth_pending(writer)) {
            rel_growth_work(unit, media, work->writer);
        } else {
            if (work->missing_writer) {
                // CYEXT's POSITN does not clear an inherited LRF. WR60
                // must still run ADDREL, even after preallocation found data.
                writer->rel.record.result = DOS_REL_RECORD_MISSING;
                writer->rel.no_record = true;
            }
            work->phase = DOS_COPY_REL_FIRST_PEEK;
        }
        return;
    }
    if (work->phase == DOS_COPY_REL_PUT) {
        dos_channel_t* const writer = &unit->channels[work->writer];
        if (writer->failed) {
            copy_finish(unit);
            return;
        }
        if (writer->rel.input_phase != DOS_REL_INPUT_IDLE || rel_write_pending(writer) ||
            rel_owned_job_pending(writer)) {
            rel_work(unit, media);
            return;
        }
        if (writer->rel.input_eoi && writer->rel.input_overflow) {
            copy_finish(unit);
            return;
        }
        work->phase = work->resume_phase;
        return;
    }
    if (work->phase == DOS_COPY_REL_FIRST || work->phase == DOS_COPY_REL_FIRST_PEEK ||
        work->phase == DOS_COPY_REL_GET || work->phase == DOS_COPY_REL_PEEK) {
        dos_channel_t* const reader = &unit->channels[work->reader];
        unit->selected_drive = reader->media.slot;
        if (reader->failed) {
            copy_finish(unit);
            return;
        }
        if (reader->rel.record.result == DOS_REL_RECORD_PENDING) {
            rel_work(unit, media);
            return;
        }
        if (work->phase == DOS_COPY_REL_FIRST && model != DOS_MODEL_4040) {
            // DOS 2.7 preallocates from SSEND before the first GIBYTE. 4040
            // deliberately grows only as PIBYTE reaches missing records.
            work->resume_phase = reader->rel.record.result;
            reader->ready = false;
            reader->rel.record.result = DOS_REL_RECORD_PENDING;
            reader->rel.record.phase = DOS_REL_RECORD_POSITION_END;
            work->phase = DOS_COPY_REL_END;
            return;
        }
        if (work->phase == DOS_COPY_REL_GET) {
            // OPIRFL initially rewinds to one before the first byte. Later
            // GIBYTE calls advance the previously returned prepared byte.
            dos_get(unit, media, work->reader, 1);
            work->phase = DOS_COPY_REL_PEEK;
            return;
        }
        if (reader->rel.record.result == DOS_REL_RECORD_MISSING) {
            if (work->phase == DOS_COPY_REL_FIRST || work->phase == DOS_COPY_REL_FIRST_PEEK) {
                dos_status(unit, model, DOS_STATUS_NO_RECORD, 0, 0);
                copy_finish(unit);
            } else {
                // CY30 excludes the EOF CR prepared by NXTREC/LRF.
                ++work->source;
                work->phase = DOS_COPY_SOURCE;
            }
            return;
        }
        uint8_t byte;
        bool eoi;
        if (!dos_rel_record_peek(&reader->rel.record, media, unit->buffers[reader->buffers[0]].bytes,
                                 unit->buffers[reader->buffers[1]].bytes, &byte, &eoi) ||
            !copy_put(unit, media, byte, eoi, DOS_COPY_REL_GET)) {
            copy_finish(unit);
            return;
        }
        if (unit->channels[work->writer].file_type != DISKIMAGE_FTYPE_REL) {
            work->phase = DOS_COPY_REL_GET;
        }
        return;
    }
    if (work->phase == DOS_COPY_APPEND) {
        // Continue finding the self-concat tail without publishing an OPEN
        // completion status. Only a successful append proceeds to new sources.
        dos_open_work_t append = {.append_channel = work->writer + 1u, .pending = true};
        append_work(unit, media, &append, false);
        if (append.pending) {
            return;
        }
        if (!unit->channels[work->writer].allocated || unit->channels[work->writer].failed) {
            copy_finish(unit);
            return;
        }
        work->phase = DOS_COPY_SOURCE;
        return;
    }
    if (work->phase == DOS_COPY_SOURCE) {
        if (work->source == work->count) {
            work->phase = DOS_COPY_CLOSE;
            return;
        }
        const dos_copy_file_t* const file = &work->files[work->source];
        // Self-concat moved the original reader to IWSA. Allocate a replacement
        // IRSA only when needed, then reuse it for later sources.
        if (work->reader == DOS_UNUSED) {
            work->reader = allocate_channel(unit, work->media[file->drive & 1u], DOS_INTERNAL_READ_SECONDARY, 2);
            if (work->reader == DOS_UNUSED) {
                dos_status(unit, model, DOS_STATUS_NO_CHANNEL, 0, 0);
                copy_finish(unit);
                return;
            }
            unit->channels[work->reader].ready = false;
        }
        if (!copy_read_start(unit, media, work->reader, file)) {
            copy_finish(unit);
            return;
        }
        work->phase =
            unit->channels[work->reader].file_type == DISKIMAGE_FTYPE_REL ? DOS_COPY_REL_FIRST : DOS_COPY_BYTES;
        return;
    }
    if (work->phase == DOS_COPY_CLOSE) {
        // Persist data, directory metadata, and BAM before releasing output.
        // A failure abandons internal channels without a second CLOSE attempt.
        dos_channel_t* const writer = &unit->channels[work->writer];
        if (writer->allocated && writer->file_type == DISKIMAGE_FTYPE_REL) {
            unit->selected_drive = writer->media.slot;
            if (writer->failed || (!rel_close_pending(writer) && !dos_rel_channel_close(unit, work->writer))) {
                copy_finish(unit);
                return;
            }
            rel_close_work(unit, media, work->writer);
            return;
        }
        if (writer->allocated && !finish_channel(unit, media, writer)) {
            copy_finish(unit);
            return;
        }
        // Copy-all retains its reader/iterator but releases each finished writer.
        if (work->all_files) {
            if (writer->allocated) {
                free_channel(unit, work->writer);
            }
            work->writer = DOS_UNUSED;
            work->phase = DOS_COPY_ALL_NEXT;
            return;
        }
        command_end(unit, model);
        copy_finish(unit);
        return;
    }
    dos_channel_t* const reader = &unit->channels[work->reader];
    dos_buffer_t* const buffer = &unit->buffers[reader->buffers[reader->active]];
    unit->selected_drive = reader->media.slot;
    // A final link's second byte is the last occupied offset. Include that
    // payload byte, but never copy the two-byte sector link as file data.
    const unsigned int end = buffer->bytes[0] == 0 ? buffer->bytes[1] + 1u : DISKIMAGE_SECTOR_SIZE;
    if (end < DISKIMAGE_SECTOR_LINK_SIZE) {
        dos_status(unit, model, DOS_STATUS_DIRECTORY_ERROR, buffer->track, buffer->sector);
        copy_finish(unit);
        return;
    }
    if (unit->channels[work->writer].file_type == DISKIMAGE_FTYPE_REL && reader->position < end) {
        const uint8_t byte = buffer->bytes[reader->position++];
        const bool final_sector = buffer->bytes[0] == 0;
        const bool eoi = final_sector && reader->position == end;
        if (!final_sector && reader->position == DISKIMAGE_SECTOR_SIZE) {
            // CY20 -> GIBYTE -> RDBYT switches buffers and checks the successor
            // read at offset 255 before CY15 -> PIBYTE writes that byte.
            const unsigned int limit =
                media->units[reader->media.unit].slots[reader->media.slot].io.image.size / DISKIMAGE_SECTOR_SIZE;
            if (reader->traversed++ >= limit) {
                dos_status(unit, model, DOS_STATUS_DIRECTORY_ERROR, buffer->track, buffer->sector);
                copy_finish(unit);
                return;
            }
            const uint8_t track = buffer->bytes[0], sector = buffer->bytes[1];
            reader->active ^= 1u;
            if (!load_buffer(unit, media, reader, track, sector)) {
                dos_status(unit, model, DOS_STATUS_READ_ERROR, track, sector);
                copy_finish(unit);
                return;
            }
            const uint8_t* const next_page = unit->buffers[reader->buffers[reader->active]].bytes;
            if (next_page[0] != 0) {
                dos_buffer_t* const alt = &unit->buffers[reader->buffers[reader->active ^ 1u]];
                if (!alt->resident || alt->track != next_page[0] || alt->sector != next_page[1]) {
                    alt->track = next_page[0];
                    alt->sector = next_page[1];
                    alt->failed =
                        read_sector(unit, media, reader->media, next_page[0], next_page[1], alt->bytes) != DOS_MEDIA_OK;
                    alt->resident = true;
                }
            }
        }
        if (!copy_put(unit, media, byte, eoi, DOS_COPY_BYTES)) {
            copy_finish(unit);
        }
        return;
    }
    // Reuse the burst bound for scheduler fairness, not IEEE preview/GET.
    for (unsigned int copied = 0; copied < DOS_STAGE_CAPACITY && reader->position < end; ++copied) {
        if (!write_byte(unit, media, &unit->channels[work->writer], buffer->bytes[reader->position++])) {
            copy_finish(unit);
            return;
        }
    }
    if (reader->position != end) {
        return;
    }
    // Concatenate the next source immediately after this terminal payload.
    if (buffer->bytes[0] == 0) {
        ++work->source;
        work->phase = DOS_COPY_SOURCE;
        return;
    }
    // Bound linked reads against corrupt cycles before switching owned pages.
    const unsigned int limit =
        media->units[reader->media.unit].slots[reader->media.slot].io.image.size / DISKIMAGE_SECTOR_SIZE;
    if (reader->traversed++ >= limit) {
        dos_status(unit, model, DOS_STATUS_DIRECTORY_ERROR, buffer->track, buffer->sector);
        copy_finish(unit);
        return;
    }
    const uint8_t track = buffer->bytes[0], sector = buffer->bytes[1];
    reader->active ^= 1u;
    if (!load_buffer(unit, media, reader, track, sector)) {
        dos_status(unit, model, DOS_STATUS_READ_ERROR, track, sector);
        copy_finish(unit);
    }
}

// Load the linked successor page and commit a channel switch only on success.
// Leave its prepared byte/EOI fields intact for the caller's pointer conversion.
static bool pointer_next_buffer(dos_unit_t* const unit, dos_media_bank_t* const media, dos_channel_t* const channel) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tst2
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tst2
    //
    // RDBYT/RD1 switch through DBLBUF while retaining the old page's last
    // prepared byte in DATA. This host helper has no direct ROM entry: it
    // materializes that switch for the lazy C cursor before applying B-P.
    const uint8_t* const bytes = unit->buffers[channel->buffers[channel->active]].bytes;
    const uint8_t track = channel->pointer_mode ? channel->next_track : bytes[0];
    const uint8_t sector = channel->pointer_mode ? channel->next_sector : bytes[1];
    const unsigned int limit =
        media->units[channel->media.unit].slots[channel->media.slot].io.image.size / DISKIMAGE_SECTOR_SIZE;
    // Outside pointer mode a zero link has no successor. In pointer mode RD1
    // calls DBLBUF even when LSTCHR=0 had no queued prefetch, switching to the
    // channel's alternate RAM buffer without issuing a disk read.
    if ((!channel->pointer_mode && track == 0) || channel->traversed >= limit) {
        return false;
    }
    // Read through a tentative cursor so failure does not advance channel
    // state, although load_buffer may still touch the shared page cache.
    dos_channel_t next = *channel;
    ++next.traversed;
    next.active ^= 1u;
    // A block read can replace the active page without changing the already
    // prefetched alternate or its job drive. DBLBUF selects that old job.
    const uint8_t buffer = next.buffers[next.active];
    const uint8_t drive = (unit->buffer_drives >> buffer) & 1u;
    if (drive != next.media.slot) {
        dos_media_ref_t other;
        if (dos_media_reference(media, next.media.unit, drive, &other) != DOS_MEDIA_OK ||
            other.identity != next.media.identity) {
            return false;
        }
        next.media = other;
    }
    if (track != 0) {
        if (!load_buffer(unit, media, &next, track, sector)) {
            return false;
        }
    } else {
        if (unit->buffers[buffer].failed) {
            return false;
        }
        next.position = DISKIMAGE_SECTOR_LINK_SIZE;
    }
    if (next.pointer_mode) {
        const uint8_t* const page = unit->buffers[buffer].bytes;
        next.read_last = page[0] == 0 ? page[1] : 0;
        next.next_track = page[0];
        next.next_sector = page[1];
    }
    *channel = next;
    return true;
}

// Materialize the native prepared byte, post-GET pointer and active page before edits.
static bool materialize_reader(dos_unit_t* const unit, dos_media_bank_t* const media, dos_channel_t* const channel) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tst2
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tst2
    //
    // GETBYT/RDBYT advance BUFTAB before CHNDAT is transmitted. GETPNT
    // observes that advanced pointer, including the singleton OPEN wrap.
    // No direct ROM entry: convert the host's lazy transmit cursor to this
    // prepared-byte representation before B-P or a descriptor-changing edit.
    vet(channel->allocated && channel->file_type != DISKIMAGE_FTYPE_REL,
        "ordinary reader materialization cannot access a REL channel");
    if (channel->pointer_mode) {
        return true;
    }
    const uint8_t* bytes = unit->buffers[channel->buffers[channel->active]].bytes;
    const uint8_t singleton = channel->singleton;
    // Lazy position names the next transmitted byte. GETPNT instead observes
    // BUFTAB after RDBYT has already prepared CHNDAT (and possibly wrapped).
    if (channel->ready && channel->singleton == 0 && channel->position == DISKIMAGE_SECTOR_SIZE) {
        if (!pointer_next_buffer(unit, media, channel)) {
            return false;
        }
        bytes = unit->buffers[channel->buffers[channel->active]].bytes;
    }
    const uint8_t last = bytes[0] == 0 ? bytes[1] : 0;
    if (singleton != 0) {
        static const uint8_t offsets[] = {2, 0, 1, 2};
        const uint8_t offset = offsets[singleton - 1u];
        channel->read_byte = bytes[offset];
        channel->position = offset == 2 ? 0 : offset + 1u;
    } else if (channel->ready) {
        channel->read_byte = bytes[channel->position];
        channel->position = last != 0 && channel->position == last ? 0 : channel->position + 1u;
    } else {
        // GET0 retires readiness but leaves the final prepared byte in CHNDAT.
        channel->read_byte = bytes[(uint8_t)(channel->position - 1u)];
        channel->position = 0;
    }
    channel->read_eoi = channel->ready && (singleton == DOS_SINGLETON_LAST_PHASE ||
                                           (singleton == 0 && last != 0 && channel->position == 0));
    // Native RDBYT has already switched when the old page's byte 255 is prepared.
    if (channel->ready && singleton == 0 && channel->position == DISKIMAGE_SECTOR_SIZE && bytes[0] != 0 &&
        !pointer_next_buffer(unit, media, channel)) {
        return false;
    }
    bytes = unit->buffers[channel->buffers[channel->active]].bytes;
    channel->pointer_mode = true;
    channel->read_last = bytes[0] == 0 ? bytes[1] : 0;
    channel->next_track = bytes[0];
    channel->next_sector = bytes[1];
    return true;
}

// Apply B-P to an ordinary read channel, preserving prepared-byte boundary state.
// Restore the channel cursor and report READ ERROR if successor loading fails.
static void read_pointer_work(dos_unit_t* const unit, dos_media_bank_t* const media) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/block
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/block
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tst4
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tst4
    //
    // BLKPTR sets BUFTAB and calls RNGET2 to replace CHNDAT without a GET
    // increment. RNGET2 sets EOI on LSTCHR equality but does not clear an
    // older EOI on inequality. C first materializes the ordinary lazy cursor.
    const dos_block_work_t work = unit->block;
    dos_channel_t* const channel = &unit->channels[work.channel];
    const dos_channel_t before = *channel;
    unit->command = DOS_COMMAND_IDLE;
    if (!materialize_reader(unit, media, channel)) {
        goto read_error;
    }
    // B-P changes the shared pointer and prepared byte, not the underlying
    // page contents. Only last-character equality forces readiness/EOI.
    const uint8_t* const bytes = unit->buffers[channel->buffers[channel->active]].bytes;
    channel->position = work.offset;
    channel->read_byte = bytes[work.offset];
    if (work.offset == channel->read_last) {
        channel->read_eoi = true;
        channel->ready = true;
    }
    command_end(unit, media->units[channel->media.unit].model);
    return;

read_error:
    // Roll back channel metadata, not any shared cache I/O already attempted.
    *channel = before;
    dos_status(unit, media->units[channel->media.unit].model, DOS_STATUS_READ_ERROR, 0, 0);
}

// Read the native active page and prepare B-R/U1 without changing its file type.
// Ordinary GET retains sequential readiness and its already prefetched alternate.
static void block_read_work(dos_unit_t* const unit, dos_media_bank_t* const media) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/block
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/block
    //
    // BLKRD2 reads the sector, then BLKRD3 clears old EOI and takes LSTCHR
    // from byte 0. BLKRD/RNGET1 prepares byte 1, whereas UBLKRD prepares
    // byte 0 and sets LSTCHR=$FF to expose a full raw page.
    const dos_block_work_t work = unit->block;
    const dos_model_t model = media->units[work.media.unit].model;
    dos_channel_t* const channel = &unit->channels[work.channel];
    vet(channel->allocated && channel->file_type != DISKIMAGE_FTYPE_REL,
        "block_read_work cannot access a REL channel");
    unit->command = DOS_COMMAND_IDLE;
    if (channel->access != DOS_ACCESS_DIRECT) {
        const dos_channel_t before = *channel;
        if (!materialize_reader(unit, media, channel)) {
            *channel = before;
            dos_status(unit, model, DOS_STATUS_READ_ERROR, 0, 0);
            return;
        }
    }
    dos_buffer_t* const buffer = &unit->buffers[channel->buffers[channel->active]];
    channel->media = work.media;
    unit->selected_drive = work.media.slot;
    // Retire this scheduled operation before synchronous I/O. Failure leaves
    // error reporting to storage_error without publishing successful residency.
    if (!storage_error(unit, media, work.media,
                       read_sector(unit, media, work.media, work.track, work.sector, buffer->bytes), false, work.track,
                       work.sector)) {
        return;
    }
    buffer->track = work.track;
    buffer->sector = work.sector;
    buffer->resident = true;
    buffer->failed = false;
    // Replace, rather than preserve, direct EOI state for the newly read page.
    // On a pointer-mode ordinary reader, U1 prepares bytes[0] at position 0 and
    // SEQGET rereads bytes[0] on the first GET (emitting 257 bytes total before
    // retiring readiness), whereas direct channels stay circular after EOI.
    channel->direct_last = work.raw ? DISKIMAGE_SECTOR_SIZE - 1u : buffer->bytes[0];
    channel->position = work.raw ? 0 : 1;
    channel->direct_byte = buffer->bytes[channel->position];
    channel->direct_eoi = !work.raw && channel->position == channel->direct_last;
    channel->failed = false;
    channel->ready = true;
    command_end(unit, model);
}

// Write the native active page without changing direct/ordinary channel type.
// Report completion only after version checks, storage write, and host flush succeed.
static void block_write_work(dos_unit_t* const unit, dos_media_bank_t* const media) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/block
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/block
    //
    // BLKWT/BW10 replace byte 0 with max(1, pointer-1), leaving the pointer
    // at 1 before DRTWRT. BW20/RNGET2 (including the 4040 revision-2 block:337
    // LINDX reload overlay) then refresh CHNDAT. UBLKWT skips count/pointer
    // changes and writes the page as-is. RNGET2 equality also restores ordinary
    // readiness, without changing its sequential file type. Host flushes and
    // media-generation rejection are policy, not ROM fields.
    const dos_block_work_t work = unit->block;
    const dos_model_t model = media->units[work.media.unit].model;
    dos_channel_t* const channel = &unit->channels[work.channel];
    vet(channel->allocated && channel->file_type != DISKIMAGE_FTYPE_REL,
        "block_write_work cannot access a REL channel");
    unit->command = DOS_COMMAND_IDLE;
    if (channel->access != DOS_ACCESS_DIRECT) {
        const dos_channel_t before = *channel;
        if (!materialize_reader(unit, media, channel)) {
            *channel = before;
            dos_status(unit, model, DOS_STATUS_READ_ERROR, 0, 0);
            return;
        }
    }
    dos_buffer_t* const buffer = &unit->buffers[channel->buffers[channel->active]];
    unit->selected_drive = work.media.slot;
    if (!work.raw) {
        // These pre-write changes remain even if persistence fails.
        buffer->bytes[0] = channel->position <= DOS_BLOCK_MIN_COUNT ? DOS_BLOCK_MIN_COUNT : channel->position - 1u;
        channel->position = 1;
    }
    // DRTWRT enters SETJOB without WRTAB's earlier LSTJOB update. Reject its
    // version before the common write helper rebinds the page or this channel.
    if (!write_version(unit, media, work.media, work.track, work.sector)) {
        return;
    }
    channel->media = work.media;
    if (!write_sector(unit, media, work.media, work.track, work.sector, buffer->bytes)) {
        return;
    }
    // Revalidate the captured media generation before the host durability
    // boundary, so stale state cannot be acknowledged as completed output.
    dos_media_ref_t current = {0};
    if (dos_media_reference(media, work.media.unit, work.media.slot, &current) != DOS_MEDIA_OK ||
        current.identity != work.media.identity) {
        storage_error(unit, media, work.media, DOS_MEDIA_STALE, true, work.track, work.sector);
        return;
    }
    if (!storage_error(unit, media, work.media, dos_media_flush_unit(media, work.media.unit), true, work.track,
                       work.sector)) {
        return;
    }
    if (!work.raw) {
        // RNGET2 sets EOI on equality without clearing previously sticky EOI.
        channel->direct_byte = buffer->bytes[channel->position];
        if (channel->position == channel->direct_last) {
            channel->direct_eoi = true;
            channel->ready = true;
        }
    }
    command_end(unit, model);
}

// Free a requested BAM sector or advance a B-A allocation/suggestion search.
// Claim only the exact requested free sector, never a suggested alternative.
static void block_map_work(dos_unit_t* const unit, dos_media_bank_t* const media) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/block
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/block
    //
    // BLKFRE calls FRETS and succeeds even for an already-free bit. BLKALC
    // uses AVAIL/AV2 (4040) or GETSEC (DOS 2.7), claiming through USEDTS only
    // if the request itself is free. Otherwise NO BLOCK carries a suggestion.
    dos_block_map_work_t* const work = &unit->block_map;
    const dos_model_t model = media->units[work->media.unit].model;
    unit->selected_drive = work->media.slot;
    uint8_t* const entry = bam_entry(unit, media, work->media, work->track);
    if (entry == NULL) {
        unit->command = DOS_COMMAND_IDLE;
        return;
    }
    if (!work->allocate) {
        // Modify the cached map only. This command does not flush it to disk.
        if (mark_sector(unit, media, work->media, work->track, work->sector, true)) {
            command_end(unit, model);
        }
        unit->command = DOS_COMMAND_IDLE;
        return;
    }
    if (!valid_bitmap(unit, media, work->media, work->track, entry)) {
        unit->command = DOS_COMMAND_IDLE;
        return;
    }
    const diskimage_type_t type = media->units[work->media.unit].slots[work->media.slot].io.image.type;
    unsigned int sectors;
    vet(diskimage_track_sectors(type, work->track, &sectors), "invalid block allocation track: %u", work->track);
    // Search forward on this track without wrapping to earlier sectors.
    for (unsigned int sector = work->sector; sector < sectors; ++sector) {
        if (entry[1u + sector / 8u] & (1u << (sector & 7u))) {
            if (work->suggestion || sector != work->sector) {
                dos_status(unit, model, DOS_STATUS_NO_BLOCK, work->track, sector);
            } else if (mark_sector(unit, media, work->media, work->track, (uint8_t)sector, false)) {
                command_end(unit, model);
            }
            unit->command = DOS_COMMAND_IDLE;
            return;
        }
    }
    // Yield between tracks as a host scheduling adaptation. Once searching
    // alternatives, even a free sector is a suggestion, not an allocation.
    ++work->track;
    work->sector = 0;
    work->suggestion = true;
    if (!diskimage_track_sectors(type, work->track, &sectors)) {
        // Exhaustion reports NO BLOCK with zero track/sector, not a claim.
        dos_status(unit, model, DOS_STATUS_NO_BLOCK, 0, 0);
        unit->command = DOS_COMMAND_IDLE;
    }
}

// Service the ordered command or a queued OPEN/REL continuation.
// Directory lookup yields at an unmatched link, then constructs the matched
// channel or reports failure. Initial data jobs may also run on a match.
void dos_work(dos_unit_t* const unit, dos_media_bank_t* const media) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/lookup
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/lookup
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/open
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/open
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tst3
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tst3
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/opchnl
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/opchnl
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tst2
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tst2
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tst4
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tst4
    //
    // No direct ROM entry for this cooperative dispatcher. Its OPEN path
    // splits FFST/SRCHST/SEARCH and GETRCH/OPNRCH/OPNWCH into retained work.
    // Other native commands keep their own worker documentation and ordering.

    // Preserve the unit command's tagged ownership before servicing channel
    // cursors. A worker may yield without permitting another command to enter.
    if (unit->command == DOS_COMMAND_CLOSE) {
        close_work(unit, media);
        return;
    }
    if (unit->command == DOS_COMMAND_RECORD) {
        record_work(unit, media);
        return;
    }
    if (unit->command == DOS_COMMAND_FORMAT) {
        format_work(unit, media);
        return;
    }
    if (unit->command == DOS_COMMAND_READ_POINTER) {
        read_pointer_work(unit, media);
        return;
    }
    if (unit->command == DOS_COMMAND_BLOCK_MAP) {
        block_map_work(unit, media);
        return;
    }
    if (unit->command == DOS_COMMAND_BLOCK_WRITE) {
        block_write_work(unit, media);
        return;
    }
    if (unit->command == DOS_COMMAND_BLOCK_READ) {
        block_read_work(unit, media);
        return;
    }
    if (unit->command == DOS_COMMAND_VALIDATE) {
        validate_work(unit, media);
        return;
    }
    if (unit->command == DOS_COMMAND_COPY) {
        copy_work(unit, media);
        return;
    }
    if (unit->command == DOS_COMMAND_SCRATCH) {
        scratch_work(unit, media);
        return;
    }
    if (unit->command == DOS_COMMAND_RENAME) {
        rename_work(unit, media);
        return;
    }
    if (unit->initialize.pending) {
        initialize_work(unit, media);
        return;
    }
    if (unit->directory_work.phase != DOS_DIRECTORY_WORK_IDLE) {
        directory_snapshot_work(unit, media);
        return;
    }
    // ROM lookup:FFST/SRCHST/SEARCH walk linked directory sectors and COMPAR
    // saves a match's type and first link. Resume that search from the saved
    // C job, doing no work when there is no pending OPEN.
    dos_open_work_t* const work = &unit->open;
    if (!work->pending) {
        rel_work(unit, media);
        return;
    }
    if (work->rel_phase != DOS_OPEN_REL_NONE) {
        public_rel_open_work(unit, media);
        return;
    }
    if (work->append_channel != 0) {
        append_work(unit, media, work, true);
        return;
    }
    const dos_model_t model = media->units[work->media.unit].model;
    const uint8_t secondary = work->secondary, type = work->type;
    dos_media_ref_t reference = work->media;
    auto_initialize(unit, reference.slot);
    uint8_t found_track = 0, found_sector = 0, found_type = 0, found_entry = 0;
    uint8_t found_root_track = 0, found_root_sector = 0, found_record_size = 0;
    uint16_t found_blocks = 0;
    const bool wildcard = work->wildcard;
    bool matched = work->zero_track_match;
    uint8_t searched_track = work->track, searched_sector = work->sector;

    // Bound directory visits by image size as a corruption safeguard, not a
    // native ROM timeout. Read one sector into the job's retained scratch.
    const unsigned int limit = media->units[reference.unit].slots[reference.slot].io.image.size / DISKIMAGE_SECTOR_SIZE;
    bool failed = work->visited++ >= limit;
    uint8_t* const bytes = unit->buffers[work->scratch].bytes;
    for (unsigned int index = 0; index < DOS_FILE_CHANNEL_COUNT; ++index) {
        const dos_channel_t* const channel = &unit->channels[index];
        if (channel->allocated && channel->file_type != DISKIMAGE_FTYPE_REL && channel->grow_pending &&
            channel->media.identity == reference.identity && channel->directory_track == searched_track &&
            channel->directory_sector == searched_sector) {
            dos_status(unit, model, DOS_STATUS_WRITE_ERROR, searched_track, searched_sector);
            work->pending = false;
            unit->buffer_use &= (uint16_t)~((1u << work->scratch) | (1u << work->scratch_second));
            return;
        }
    }
    if (!failed) {
        failed = read_sector(unit, media, reference, work->track, work->sector, bytes) != DOS_MEDIA_OK;
    }
    if (!failed) {
        // ROM SEARCH steps 32 bytes and COMPAR compares up to 16 name bytes.
        // Retain closed and unclosed matches for OPEN's mode-specific checks.
        for (unsigned int entry = 0; entry < DISKIMAGE_SECTOR_SIZE; entry += DISKIMAGE_DIRECTORY_ENTRY_SIZE) {
            const uint8_t* const file = bytes + entry;
            if ((file[DOS_DIRECTORY_TYPE_OFFSET] & DOS_FILE_TYPE_MASK) == DISKIMAGE_FTYPE_DEL) {
                bool reserved = false;
                for (unsigned int index = 0; index < DOS_FILE_CHANNEL_COUNT; ++index) {
                    const dos_channel_t* const channel = &unit->channels[index];
                    reserved |= channel->allocated && channel->access != DOS_ACCESS_READ &&
                                channel->media.identity == reference.identity &&
                                channel->directory_sector == searched_sector &&
                                (channel->grow_pending || channel->directory_entry == entry);
                }
                if (work->empty_track == 0 && !reserved) {
                    work->empty_track = searched_track;
                    work->empty_sector = searched_sector;
                    work->empty_entry = (uint8_t)entry;
                }
            } else if (!matched && name_matches(work->name, work->name_length, file + DOS_DIRECTORY_NAME_OFFSET)) {
                const uint8_t candidate_type = file[DOS_DIRECTORY_TYPE_OFFSET] & DOS_FILE_TYPE_MASK;
                const uint8_t raw_track = file[DOS_DIRECTORY_TRACK_OFFSET];
                const uint8_t entry_track =
                    model == DOS_MODEL_4040 ? (uint8_t)(raw_track & 0x3fu) : raw_track;
                if (work->first_program && candidate_type != DISKIMAGE_FTYPE_PRG) {
                    dos_open_candidate_t candidate = {0};
                    candidate.media = reference;
                    candidate.blocks = file[DOS_DIRECTORY_BLOCKS_LOW] |
                                       ((uint16_t)file[DOS_DIRECTORY_BLOCKS_HIGH] << 8u);
                    candidate.track = entry_track;
                    candidate.sector = file[DOS_DIRECTORY_SECTOR_OFFSET];
                    candidate.type = file[DOS_DIRECTORY_TYPE_OFFSET];
                    candidate.entry = (uint8_t)entry;
                    candidate.directory_track = searched_track;
                    candidate.directory_sector = searched_sector;
                    candidate.root_track = file[DOS_DIRECTORY_SIDE_TRACK];
                    candidate.root_sector = file[DOS_DIRECTORY_SIDE_SECTOR];
                    candidate.record_size = file[DOS_DIRECTORY_RECORD_SIZE];
                    memcpy(unit->buffers[work->scratch_second].bytes, &candidate, sizeof(candidate));
                    work->first_program_candidate = true;
                    continue;
                }
                work->first_program_candidate = false;
                // Record the first eligible match and stop scanning.
                found_type = file[DOS_DIRECTORY_TYPE_OFFSET];
                found_track = entry_track;
                found_sector = file[DOS_DIRECTORY_SECTOR_OFFSET];
                found_entry = (uint8_t)entry;
                found_blocks = file[DOS_DIRECTORY_BLOCKS_LOW] | ((uint16_t)file[DOS_DIRECTORY_BLOCKS_HIGH] << 8u);
                found_root_track = file[DOS_DIRECTORY_SIDE_TRACK];
                found_root_sector = file[DOS_DIRECTORY_SIDE_SECTOR];
                found_record_size = file[DOS_DIRECTORY_RECORD_SIZE];
                matched = true;
                const bool write_match =
                    work->access == DOS_ACCESS_WRITE ||
                    (work->type == DISKIMAGE_FTYPE_REL && work->record_parameter && secondary >= 2);
                if (found_track == 0 && write_match) {
                    work->zero_track_match = true;
                    work->zero_track_unclosed =
                        !(found_type & DOS_FILE_CLOSED_MASK) && write_match && !wildcard;
                    if (work->zero_track_unclosed) {
                        if (work->empty_track == 0) {
                            work->empty_track = searched_track;
                            work->empty_sector = searched_sector;
                            work->empty_entry = found_entry;
                        }
                    } else if (work->empty_track == 0) {
                        continue;
                    }
                }
                break;
            }
        }
        work->last_track = searched_track;
        work->last_sector = searched_sector;
        work->track = bytes[0];
        work->sector = bytes[1];
    }

    // ROM SR40/NXTBUF follow the directory link until its track is zero.
    // Yield at a live link, otherwise return the scratch buffer before any
    // GETRCH-style allocation so lookup does not permanently cost a buffer.
    // FFST returns a zero-track name match to OP90, not another search pass.
    if (!failed && (!matched || (work->zero_track_match && work->empty_track == 0)) && work->track != 0) {
        return;
    }
    if (!failed && !matched && work->default_drive) {
        unsigned int next_drive = reference.slot;
        bool retry = false;
        if (!work->tried_other) {
            next_drive ^= 1u;
            work->tried_other = true;
            retry = dos_media_reference(media, reference.unit, next_drive, &work->media) == DOS_MEDIA_OK;
        } else if (!wildcard &&
                   (work->access == DOS_ACCESS_WRITE ||
                    (work->type == DISKIMAGE_FTYPE_REL && work->record_parameter && secondary >= 2)) &&
                   reference.slot != work->creation_drive) {
            next_drive = work->creation_drive;
            work->default_drive = false;
            retry = dos_media_reference(media, reference.unit, next_drive, &work->media) == DOS_MEDIA_OK;
        }
        if (retry) {
            unit->selected_drive = (uint8_t)next_drive;
            work->track = directory_track(model);
            work->sector = DOS_DIRECTORY_FIRST_SECTOR;
            work->visited = 0;
            work->empty_track = 0;
            return;
        }
    }
    bool using_candidate = false;
    if (!failed && found_track == 0 && work->first_program_candidate) {
        dos_open_candidate_t candidate;
        memcpy(&candidate, unit->buffers[work->scratch_second].bytes, sizeof(candidate));
        reference = candidate.media;
        work->media = reference;
        using_candidate = true;
        found_track = candidate.track;
        found_sector = candidate.sector;
        found_type = candidate.type;
        found_entry = candidate.entry;
        found_blocks = candidate.blocks;
        found_root_track = candidate.root_track;
        found_root_sector = candidate.root_sector;
        found_record_size = candidate.record_size;
        searched_track = candidate.directory_track;
        searched_sector = candidate.directory_sector;
    }
    work->pending = false;
    dos_status_code_t error = DOS_STATUS_OK;
    if (found_track == 0 && work->type == DISKIMAGE_FTYPE_REL && work->record_parameter && secondary >= 2) {
        // OP60 promotes only a missing file, then OP40 applies SA defaults.
        work->access = DOS_ACCESS_WRITE;
    }

    // ROM open:OP95 reports 62 for a missing file. Host read failures instead
    // become generic 23 with zero track/sector, not full controller recovery.
    if (failed) {
        error = DOS_STATUS_READ_ERROR;
    } else if (found_track == 0 && work->access != DOS_ACCESS_WRITE) {
        error = DOS_STATUS_NOT_FOUND;
    }

    // ROM open:OP110/OP115 compare the requested file type and report 64.
    // A zero C type means infer it from the match.
    const uint8_t file_type = found_type & DOS_FILE_TYPE_MASK;
    const bool unclosed_write = (found_track != 0 || work->zero_track_unclosed) &&
                                !(found_type & DOS_FILE_CLOSED_MASK) && work->access == DOS_ACCESS_WRITE && !wildcard;
    if (found_track != 0) {
        if (work->access == DOS_ACCESS_WRITE && !work->replace && !unclosed_write) {
            error = DOS_STATUS_FILE_EXISTS;
        } else if (work->access == DOS_ACCESS_WRITE && work->replace && file_type == DISKIMAGE_FTYPE_REL &&
                   !unclosed_write) {
            error = DOS_STATUS_TYPE_MISMATCH;
        } else if (!(found_type & DOS_FILE_CLOSED_MASK) && work->access != DOS_ACCESS_MODIFY &&
                   work->access != DOS_ACCESS_WRITE) {
            error = DOS_STATUS_FILE_OPEN;
        } else if (type != 0 && type != file_type && !unclosed_write) {
            error = DOS_STATUS_TYPE_MISMATCH;
        } else if (work->access == DOS_ACCESS_APPEND && file_type == DISKIMAGE_FTYPE_REL) {
            error = DOS_STATUS_TYPE_MISMATCH;
        } else if (work->access != DOS_ACCESS_WRITE && work->record_parameter && work->record_size != 0 &&
                   work->record_size != found_record_size) {
            error = DOS_STATUS_NO_RECORD;
        } else if (file_type == DISKIMAGE_FTYPE_REL && found_record_size == 0) {
            // A corrupt zero-length entry is a bounded host-image rejection,
            // not a native DOS status claim. Zero-length creation is separate.
            error = DOS_STATUS_DIRECTORY_ERROR;
        }
    }
    if (work->access == DOS_ACCESS_WRITE && wildcard) {
        if (!work->replace) {
            error = DOS_STATUS_INVALID_NAME;
        } else if (found_track == 0) {
            error = DOS_STATUS_TYPE_MISMATCH;
        }
    }
    if (error == DOS_STATUS_OK && (work->access == DOS_ACCESS_WRITE || work->access == DOS_ACCESS_APPEND) &&
        media->units[reference.unit].slots[reference.slot].io.image.write == NULL) {
        error = DOS_STATUS_WRITE_PROTECT;
    }
    if (error != DOS_STATUS_OK) {
        unit->buffer_use &= (uint16_t)~((1u << work->scratch) | (1u << work->scratch_second));
        command_error(unit, model, secondary, error);
        return;
    }
    if (using_candidate) {
        unit->selected_drive = reference.slot;
    }
    if (unclosed_write) {
        // OP77/DELDIR removes only the entry, deliberately not the abandoned chain.
        bytes[found_entry + DOS_DIRECTORY_TYPE_OFFSET] = DISKIMAGE_FTYPE_DEL;
        if (!write_sector(unit, media, reference, searched_track, searched_sector, bytes)) {
            unit->buffer_use &= (uint16_t)~((1u << work->scratch) | (1u << work->scratch_second));
            return;
        }
        if (work->empty_track == 0) {
            work->empty_track = searched_track;
            work->empty_sector = searched_sector;
            work->empty_entry = found_entry;
        }
        // OP40 preserves a nonzero-track type but defaults a zero-track match to SEQ.
        if (work->type == 0 && found_track != 0) {
            work->type = file_type;
        }
        found_track = 0;
    }
    const bool relative = (found_track == 0 ? work->type : file_type) == DISKIMAGE_FTYPE_REL;
    // FFST's IRSA still occupies one logical channel while OPNRCH/OPNWCH
    // claims its public owner. Its two pages are the retained lookup scratch.
    const uint8_t internal = relative ? allocate_channel(unit, reference, DOS_INTERNAL_READ_SECONDARY, 0) : DOS_UNUSED;
    if (relative && internal == DOS_UNUSED) {
        unit->buffer_use &= (uint16_t)~((1u << work->scratch) | (1u << work->scratch_second));
        dos_status(unit, model, DOS_STATUS_NO_CHANNEL, 0, 0);
        return;
    }
    uint8_t initial_track = 0, initial_sector = work->last_sector;
    if (relative && work->access == DOS_ACCESS_WRITE &&
        !allocate_sector(unit, media, reference, &initial_track, &initial_sector, true)) {
        free_channel(unit, internal);
        unit->buffer_use &= (uint16_t)~((1u << work->scratch) | (1u << work->scratch_second));
        return;
    }

    // ROM tst3:GETRCH first calls FRECHN, then FNDLNX picks the lowest free
    // logical index and GETBUF claims the requested two buffers. Preserve
    // that order after successful lookup, rolling back partial buffer claims
    // on exhaustion. Only ordinary indices participate in this scan.
    const uint8_t previous = dos_find_channel(unit, secondary);
    if (previous != DOS_UNUSED) {
        if (unit->channels[previous].file_type != DISKIMAGE_FTYPE_REL &&
            unit->channels[previous].access != DOS_ACCESS_READ &&
            unit->channels[previous].access != DOS_ACCESS_DIRECT &&
            !finish_channel(unit, media, &unit->channels[previous])) {
            if (relative) {
                free_channel(unit, internal);
            }
            unit->buffer_use &= (uint16_t)~((1u << work->scratch) | (1u << work->scratch_second));
            return;
        }
        free_channel(unit, previous);
    }
    const uint8_t channel = allocate_channel(unit, reference, secondary, 2);
    if (channel == DOS_UNUSED) {
        if (relative) {
            free_channel(unit, internal);
        }
        unit->buffer_use &= (uint16_t)~((1u << work->scratch) | (1u << work->scratch_second));
        dos_status(unit, model, DOS_STATUS_NO_CHANNEL, 0, 0);
        return;
    }

    // ROM OPNRCH/INTPNT select BUF0, initialize both data pointers to 2, and
    // STRDBL reads the initial sector (and prefetches a successor if present).
    // Retain the prefetched successor even if INITDR abandons this reader.
    // A later writer can expose those bytes in its unused sector tail.
    // Failure of the first read releases this newly allocated channel.
    dos_channel_t* const state = &unit->channels[channel];
    if (relative && work->access == DOS_ACCESS_WRITE) {
        state->directory_track = work->empty_track;
        state->directory_sector = work->empty_sector;
        state->directory_entry = work->empty_entry;
    } else {
        state->directory_track = searched_track;
        state->directory_sector = searched_sector;
        state->directory_entry = found_entry;
    }
    state->file_type = file_type;
    state->first_track = found_track;
    state->first_sector = found_sector;
    state->blocks = found_blocks;
    if (relative) {
        state->file_type = DISKIMAGE_FTYPE_REL;
        state->rel = (dos_rel_reader_t){0};
        if (work->access != DOS_ACCESS_WRITE) {
            // OPNRCH runs STRDBL before asking GETBUF for its side page.
            dos_buffer_t* const first = &unit->buffers[state->buffers[0]];
            first->track = found_track;
            first->sector = found_sector;
            first->failed = !storage_error(unit, media, reference,
                                           read_sector(unit, media, reference, found_track, found_sector, first->bytes),
                                           false, found_track, found_sector);
            first->resident = !first->failed;
            if (!first->failed && first->bytes[0] != 0) {
                dos_buffer_t* const alternate = &unit->buffers[state->buffers[1]];
                alternate->track = first->bytes[0];
                alternate->sector = first->bytes[1];
                alternate->failed = read_sector(unit, media, reference, alternate->track, alternate->sector,
                                                alternate->bytes) != DOS_MEDIA_OK;
                alternate->resident = !alternate->failed;
            }
            if (first->failed) {
                free_channel(unit, channel);
                free_channel(unit, internal);
                unit->buffer_use &= (uint16_t)~((1u << work->scratch) | (1u << work->scratch_second));
                return;
            }
        }
        // Keep lookup's two pages reserved through the third GETBUF. It
        // must not succeed under pressure by prematurely releasing IRSA.
        state->buffers[2] = get_buffer(unit);
        free_channel(unit, internal);
        unit->buffer_use &= (uint16_t)~((1u << work->scratch) | (1u << work->scratch_second));
        if (state->buffers[2] == DOS_UNUSED) {
            free_channel(unit, channel);
            dos_status(unit, model, DOS_STATUS_NO_CHANNEL, 0, 0);
            return;
        }
        state->ready = false;
        if (work->access == DOS_ACCESS_WRITE) {
            state->blocks = 0;
            dos_rel_channel_create(unit, channel, model, initial_track, initial_sector, work->record_size);
        } else {
            dos_rel_channel_prepare_open(unit, channel, model, found_root_track, found_root_sector, found_track,
                                         found_sector, found_record_size);
            dos_rel_record_t* const record = &state->rel.record;
            record->phase = DOS_REL_RECORD_OPEN_SIDE;
            if (unit->buffers[state->buffers[0]].bytes[0] != 0) {
                record->following = unit->buffers[state->buffers[1]].resident;
                record->following_failed = unit->buffers[state->buffers[1]].failed;
            }
        }
        work->append_channel = channel + 1u;
        work->rel_phase = DOS_OPEN_REL_PREPARE;
        work->pending = true;
        return;
    }
    unit->buffer_use &= (uint16_t)~((1u << work->scratch) | (1u << work->scratch_second));
    if (work->access == DOS_ACCESS_WRITE) {
        state->old_track = found_track;
        state->old_sector = found_sector;
        state->blocks = 0;
        if (!open_write(unit, media, state, work, found_track != 0)) {
            state->failed = true;
            if (state->first_track == 0 || unit->status_code == DOS_STATUS_DISK_FULL) {
                free_channel(unit, channel);
            }
            return;
        }
        if (secondary < 2) {
            unit->last_program_track = state->first_track;
            unit->last_program_sector = state->first_sector;
            unit->last_program_drive = reference.slot;
        }
        command_end(unit, model);
        return;
    }
    if (!load_buffer(unit, media, state, found_track, found_sector)) {
        free_channel(unit, channel);
        dos_status(unit, model, DOS_STATUS_READ_ERROR, 0, 0);
        return;
    }
    const uint8_t* const first = unit->buffers[state->buffers[0]].bytes;
    if (first[0] != 0) {
        dos_buffer_t* const alternate = &unit->buffers[state->buffers[1]];
        alternate->track = first[0];
        alternate->sector = first[1];
        alternate->failed = read_sector(unit, media, reference, first[0], first[1], alternate->bytes) != DOS_MEDIA_OK;
        alternate->resident = true;
        // STRDBL submits the alternate job without waiting for it. Report
        // its failure only when RDBYT/DBLBUF actually selects that buffer.
    }

    // ROM OPNRCH saves the final-sector marker in LSTCHR, then OR30 calls
    // RDBYT and unconditionally overwrites CHNRDY with RDYTLK. For a one-byte
    // first sector (link 0/2), that loses the just-prepared EOI. Remember this
    // special initial state so next_byte reproduces it rather than "fixing"
    // the ROM. Other files use the ordinary payload cursor.
    if (work->access == DOS_ACCESS_APPEND) {
        // STRDBL/RDBUF count the initial read before APPEND/CLSWRT add writes.
        state->access = DOS_ACCESS_APPEND;
        state->ready = false;
        state->blocks = 1;
        work->append_channel = channel + 1u;
        work->pending = true;
        return;
    }
    const uint8_t* const initial = unit->buffers[state->buffers[0]].bytes;
    if (state->access == DOS_ACCESS_READ && initial[0] == 0 && initial[1] == DISKIMAGE_SECTOR_LINK_SIZE) {
        state->singleton = 1;
    }
    if (secondary < 2) {
        unit->last_program_track = found_track;
        unit->last_program_sector = found_sector;
        unit->last_program_drive = reference.slot;
    }
    command_end(unit, model);
}

// GETNAM/BLKNB construct one native 27-byte, PETSCII directory name field.
static void directory_name(const uint8_t* const entry, uint8_t* const name) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/trnsfr
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/trnsfr
    //
    // GETNAM adjusts NAMBUF spacing for the decimal block count before
    // adding type text, '<' for locked files, and '*' for unclosed files.
    static const char types[][4] = {"DEL", "SEQ", "PRG", "USR", "REL"};
    memset(name, ' ', DOS_DIRECTORY_NAME_SIZE);
    const unsigned int blocks =
        entry[DOS_DIRECTORY_BLOCKS_LOW] | ((unsigned int)entry[DOS_DIRECTORY_BLOCKS_HIGH] << 8u);
    const unsigned int end = blocks < 10u ? 24u : blocks < 100u ? 23u : 22u;
    const uint8_t type = entry[DOS_DIRECTORY_TYPE_OFFSET];
    const unsigned int file_type = type & DOS_FILE_TYPE_MASK;
    memcpy(name + end - 2u, types[file_type < count_of(types) ? file_type : 0], 3);
    if (type & DOS_FILE_LOCKED_MASK) {
        name[end + 1u] = '<';
    }
    if (!(type & DOS_FILE_CLOSED_MASK)) {
        name[end - 3u] = '*';
    }
    // Copy all 16 PETSCII name bytes without folding case. GETNAM terminates
    // the quoted name at the first quote or $A0, then clears trailing bit 7.
    const unsigned int quote = end - 21u;
    name[quote] = '"';
    memcpy(name + quote + 1u, entry + DOS_DIRECTORY_NAME_OFFSET, DISKIMAGE_FILENAME_SIZE);
    name[end - 4u] = DISKIMAGE_FILENAME_PADDING;
    unsigned int index = quote + 1u;
    while (index < DOS_DIRECTORY_NAME_SIZE && name[index] != '"' && name[index] != DISKIMAGE_FILENAME_PADDING) {
        ++index;
    }
    if (index < DOS_DIRECTORY_NAME_SIZE) {
        name[index++] = '"';
    }
    for (; index < DOS_DIRECTORY_NAME_SIZE; ++index) {
        name[index] &= 0x7fu;
    }
}

// Match one directory entry through FNDFIL -> COMPAR/CMPCHK -> FF30.
// Exact patterns mark matched on their first name match, even if FF30 rejects =type.
static bool directory_entry_matches(const dos_unit_t* const unit, const dos_channel_t* const channel,
                                    const uint8_t slot, const uint8_t* const entry, uint8_t* const matched,
                                    const uint8_t scans) {
    const uint8_t type = entry[DOS_DIRECTORY_TYPE_OFFSET] & DOS_FILE_TYPE_MASK;
    if (type == DISKIMAGE_FTYPE_DEL) {
        return false;
    }
    const uint8_t* const patterns = unit->buffers[channel->buffers[2]].bytes;
    bool name_ok = false;
    for (unsigned int index = channel->pattern_count; index-- != 0;) {
        const uint8_t bit = (uint8_t)(1u << index);
        const uint8_t* const pattern = patterns + index * DOS_DIRECTORY_PATTERN_SIZE;
        const uint8_t flags = pattern[DOS_DIRECTORY_PATTERN_FLAGS_OFFSET];
        if ((*matched & bit) != 0 && (flags & DOS_DIRECTORY_PATTERN_WILDCARD) == 0) {
            continue;
        }
        const uint8_t drive = pattern[DOS_DIRECTORY_PATTERN_DRIVE_OFFSET];
        if (slot != drive && ((flags & DOS_DIRECTORY_PATTERN_OMITTED) == 0 || scans == 2u)) {
            continue;
        }
        if (name_matches(pattern, pattern[DOS_DIRECTORY_PATTERN_LENGTH_OFFSET], entry + DOS_DIRECTORY_NAME_OFFSET)) {
            *matched |= bit;
            name_ok = true;
            break;
        }
    }
    if (!name_ok) {
        return false;
    }
    return channel->directory_file_type == 0 || type == channel->directory_file_type;
}

static bool directory_patterns_exhausted(const dos_unit_t* const unit, const dos_channel_t* const channel,
                                         const uint8_t matched) {
    const uint8_t* const patterns = unit->buffers[channel->buffers[2]].bytes;
    const uint8_t all_mask = (uint8_t)((1u << channel->pattern_count) - 1u);
    return patterns[DOS_DIRECTORY_WILDCARDS_OFFSET] == 0 && (matched & all_mask) == all_mask;
}

// Check whether the channel source page contains a directory sector for one drive.
static bool directory_source_matches(const dos_unit_t* const unit, const dos_channel_t* const channel,
                                     const uint8_t slot, const uint8_t track, const uint8_t sector) {
    const dos_buffer_t* const source = &unit->buffers[channel->buffers[1]];
    const uint16_t source_bit = (uint16_t)(1u << channel->buffers[1]);
    return source->resident && source->track == track && source->sector == sector &&
           (((unit->buffer_drives & source_bit) != 0) == (slot != 0));
}

// Prepare one directory row at the requested offset, retaining any unconsumed row.
static bool prepare_directory_line(dos_unit_t* const unit, dos_media_bank_t* const media,
                                   dos_channel_t* const channel, const unsigned int line_offset) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/trnsfr
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/trnsfr
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/lstdir
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/lstdir
    //
    // NEWDIR, GETNAM, and MSGFRE supply header, file, and free-block text.
    // STDIR/DIR1/DIR3 wrap those fields as BASIC lines. The scheduler retains
    // the initial fill and one GETNAM lookup before making the channel readable.
    const dos_model_t model = media->units[channel->media.unit].model;
    uint8_t* const line = unit->buffers[channel->buffers[0]].bytes + line_offset;
    dos_buffer_t* const source = &unit->buffers[channel->buffers[1]];
    uint8_t name[DOS_DIRECTORY_NAME_SIZE];
    uint16_t number = 0;
    unsigned int prefix = 0;
    channel->line_eoi = false;
    if (channel->directory == DOS_DIRECTORY_HEADER) {
        // DOS 2.7 NEWDIR runs AUTOI before reading each drive's directory header.
        if (model != DOS_MODEL_4040) {
            auto_initialize(unit, channel->media.slot);
        }
        // NEWDIR quotes the disk name and substitutes header $A0 padding.
        // Only the first drive header carries the BASIC load address $0401.
        const uint8_t track = directory_track(model);
        uint8_t header[DISKIMAGE_SECTOR_SIZE];
        if (!storage_error(unit, media, channel->media,
                           read_sector(unit, media, channel->media, track, 0, header), false, track, 0)) {
            channel->ready = false;
            return false;
        }
        memset(name, ' ', sizeof(name));
        const unsigned int offset = model == DOS_MODEL_4040 ? DOS_HEADER_NAME_4040 : DOS_HEADER_NAME_8050;
        for (unsigned int index = 0; index < 23u; ++index) {
            const uint8_t byte = header[offset + index];
            name[index + 2u] = byte == DISKIMAGE_FILENAME_PADDING ? (index == 22u ? '1' : ' ') : byte;
        }
        name[0] = 0x12;
        name[1] = name[18] = '"';
        name[19] = ' ';
        number = channel->media.slot;
        if (channel->singleton == 0) {
            line[0] = 1;
            line[1] = 4;
            prefix = 2;
            channel->singleton = 1;
        }
        channel->directory = channel->directory_track == 0 ? DOS_DIRECTORY_FOOTER : DOS_DIRECTORY_ENTRIES;
        if (!directory_source_matches(unit, channel, channel->media.slot, channel->directory_track,
                                      channel->directory_sector)) {
            source->resident = false;
        }
    } else if (channel->directory == DOS_DIRECTORY_ENTRIES) {
        // Retain the directory sector while scanning its slots. Pattern
        // drive/type filtering corresponds to lookup's COMPAR/FNDFIL work.
        if (!source->resident || source->track != channel->directory_track ||
            source->sector != channel->directory_sector) {
            const unsigned int limit =
                media->units[channel->media.unit].slots[channel->media.slot].io.image.size / DISKIMAGE_SECTOR_SIZE;
            if (channel->traversed >= limit) {
                channel->ready = false;
                dos_status(unit, model, DOS_STATUS_READ_ERROR, channel->directory_track, channel->directory_sector);
                return false;
            }
            ++channel->traversed;
            if (!storage_error(unit, media, channel->media,
                               read_sector(unit, media, channel->media, channel->directory_track,
                                           channel->directory_sector, source->bytes),
                               false, channel->directory_track, channel->directory_sector)) {
                channel->ready = false;
                return false;
            }
            source->track = channel->directory_track;
            source->sector = channel->directory_sector;
            source->resident = true;
        }
        uint8_t* const patterns = unit->buffers[channel->buffers[2]].bytes;
        bool found = false;
        while (channel->directory_entry != DOS_UNUSED) {
            if (directory_patterns_exhausted(unit, channel, patterns[DOS_DIRECTORY_MATCHED_OFFSET])) {
                channel->directory_entry = DOS_UNUSED;
                break;
            }
            const uint8_t* const entry = source->bytes + channel->directory_entry;
            channel->directory_entry =
                channel->directory_entry == DISKIMAGE_SECTOR_SIZE - DISKIMAGE_DIRECTORY_ENTRY_SIZE
                    ? DOS_UNUSED
                    : channel->directory_entry + DISKIMAGE_DIRECTORY_ENTRY_SIZE;
            if (directory_entry_matches(unit, channel, channel->media.slot, entry,
                                        &patterns[DOS_DIRECTORY_MATCHED_OFFSET],
                                        patterns[DOS_DIRECTORY_SCANS_OFFSET])) {
                directory_name(entry, name);
                number = entry[DOS_DIRECTORY_BLOCKS_LOW] | ((uint16_t)entry[DOS_DIRECTORY_BLOCKS_HIGH] << 8u);
                found = true;
                break;
            }
        }
        if (!found) {
            // Yield even at the terminal link. The next call formats MSGFRE.
            const bool exhausted = directory_patterns_exhausted(unit, channel, patterns[DOS_DIRECTORY_MATCHED_OFFSET]);
            const uint8_t next_track = exhausted ? 0 : source->bytes[0];
            const uint8_t next_sector = exhausted ? 0 : source->bytes[1];
            source->resident = false;
            if (!exhausted && next_track == channel->directory_track && next_sector == channel->directory_sector) {
                channel->ready = false;
                dos_status(unit, model, DOS_STATUS_READ_ERROR, next_track, next_sector);
                return false;
            }
            channel->directory_track = next_track;
            channel->directory_sector = next_sector;
            channel->directory_entry = 0;
            if (channel->directory_track == 0) {
                if (exhausted) {
                    channel->both_drives = false;
                }
                channel->directory = DOS_DIRECTORY_FOOTER;
            }
            return false;
        }
    } else if (channel->directory == DOS_DIRECTORY_FOOTER) {
        if (!free_blocks(unit, media, channel->media, &number)) {
            channel->ready = false;
            return false;
        }
        memset(name, ' ', sizeof(name));
        memcpy(name, "BLOCKS FREE.", sizeof("BLOCKS FREE.") - 1u);
        uint8_t* const patterns = unit->buffers[channel->buffers[2]].bytes;
        if (directory_patterns_exhausted(unit, channel, patterns[DOS_DIRECTORY_MATCHED_OFFSET])) {
            channel->both_drives = false;
        }
        if (channel->both_drives) {
            dos_media_ref_t other;
            if (dos_media_reference(media, channel->media.unit, channel->media.slot ^ 1u, &other) != DOS_MEDIA_OK ||
                other.identity != channel->media.identity) {
                channel->ready = false;
                dos_status(unit, model, DOS_STATUS_READ_ERROR, 0, 0);
                return false;
            }
            // Continue with the peer's header after this drive's footer,
            // without repeating the load address or ending the stream.
            channel->media = other;
            unit->selected_drive = other.slot;
            channel->both_drives = false;
            if (patterns[DOS_DIRECTORY_SCANS_OFFSET] != 0) {
                --patterns[DOS_DIRECTORY_SCANS_OFFSET];
            }
            channel->directory = DOS_DIRECTORY_HEADER;
            const dos_directory_cursor_t* const resume = &channel->directory_resume;
            const bool resume_matches =
                channel->directory_resume_pending && resume->identity == other.identity &&
                resume->slot == other.slot && resume->phase == DOS_DIRECTORY_ENTRIES;
            if (resume_matches) {
                patterns[DOS_DIRECTORY_MATCHED_OFFSET] = resume->matched;
                channel->directory_track = resume->track;
                channel->directory_sector = resume->sector;
                channel->directory_entry = resume->entry;
                channel->traversed = resume->traversed;
                if (!directory_source_matches(unit, channel, other.slot, resume->track, resume->sector)) {
                    source->resident = false;
                }
            } else {
                channel->directory_track = directory_track(model);
                channel->directory_sector = DOS_DIRECTORY_FIRST_SECTOR;
                channel->directory_entry = 0;
                channel->traversed = 0;
                source->resident = false;
            }
            channel->directory_resume_pending = false;
        } else {
            // DIR3 terminates the BASIC listing with zero bytes and EOI.
            channel->directory = DOS_DIRECTORY_END;
            channel->line_eoi = true;
        }
    } else {
        return false;
    }
    // STDIR uses synthetic $0101 links and little-endian line numbers.
    // The header/footer shorten the text field to keep each row at 32 bytes.
    line[prefix] = line[prefix + 1u] = 1;
    line[prefix + 2u] = (uint8_t)number;
    line[prefix + 3u] = (uint8_t)(number >> 8u);
    const unsigned int name_length =
        channel->line_eoi || prefix != 0 ? DOS_DIRECTORY_NAME_SIZE - 2u : DOS_DIRECTORY_NAME_SIZE;
    memcpy(line + prefix + 4u, name, name_length);
    memset(line + prefix + 4u + name_length, 0, DOS_DIRECTORY_LINE_SIZE - prefix - 4u - name_length);
    channel->position = 0;
    channel->line_length = DOS_DIRECTORY_LINE_SIZE;
    return true;
}

// Search one directory sector for a later row without rendering headers or footers.
static bool directory_lookahead_step(dos_unit_t* const unit, dos_media_bank_t* const media,
                                     dos_channel_t* const channel, dos_directory_cursor_t* const cursor,
                                     bool* const complete) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/open
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/open
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/lstdir
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/lstdir
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/trnsfr
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/trnsfr
    //
    // LOADIR/STDIR fill the initial 256-byte listing buffer (eight 32-byte
    // rows) and invoke one trailing GETNAM/FNDFIL search before LOADIR copies
    // DRVNUM to LSTDRV and returns without ENDCMD. Advance that trailing
    // search one sector per cooperative pass so DRVNUM/LSTDRV reflect any
    // peer-drive switch without rendering extra rows prematurely.
    const dos_model_t model = media->units[channel->media.unit].model;
    dos_buffer_t* const source = &unit->buffers[channel->buffers[1]];
    *complete = false;

    if (cursor->phase == DOS_DIRECTORY_HEADER) {
        cursor->phase = DOS_DIRECTORY_ENTRIES;
        cursor->track = directory_track(model);
        cursor->sector = DOS_DIRECTORY_FIRST_SECTOR;
        cursor->entry = 0;
        cursor->traversed = 0;
        source->resident = false;
    }
    if (cursor->phase != DOS_DIRECTORY_ENTRIES) {
        *complete = true;
        return true;
    }
    if (cursor->track == 0) {
        if (directory_patterns_exhausted(unit, channel, cursor->matched)) {
            cursor->both_drives = false;
        }
        if (!cursor->both_drives) {
            *complete = true;
            return true;
        }
        dos_media_ref_t other;
        if (dos_media_reference(media, channel->media.unit, cursor->slot ^ 1u, &other) != DOS_MEDIA_OK ||
            other.identity != cursor->identity) {
            channel->ready = false;
            dos_status(unit, model, DOS_STATUS_READ_ERROR, 0, 0);
            return false;
        }
        cursor->slot = other.slot;
        cursor->track = directory_track(model);
        cursor->sector = DOS_DIRECTORY_FIRST_SECTOR;
        cursor->entry = 0;
        cursor->traversed = 0;
        cursor->both_drives = false;
        source->resident = false;
    }
    unit->selected_drive = cursor->slot;
    dos_media_ref_t reference;
    if (dos_media_reference(media, channel->media.unit, cursor->slot, &reference) != DOS_MEDIA_OK ||
        reference.identity != cursor->identity) {
        channel->ready = false;
        dos_status(unit, model, DOS_STATUS_READ_ERROR, cursor->track, cursor->sector);
        return false;
    }

    const unsigned int limit =
        media->units[reference.unit].slots[reference.slot].io.image.size / DISKIMAGE_SECTOR_SIZE;
    if (!source->resident || source->track != cursor->track || source->sector != cursor->sector) {
        if (cursor->traversed >= limit) {
            channel->ready = false;
            dos_status(unit, model, DOS_STATUS_READ_ERROR, cursor->track, cursor->sector);
            return false;
        }
        ++cursor->traversed;
        if (!storage_error(unit, media, reference,
                           read_sector(unit, media, reference, cursor->track, cursor->sector, source->bytes),
                           false, cursor->track, cursor->sector)) {
            channel->ready = false;
            return false;
        }
        source->track = cursor->track;
        source->sector = cursor->sector;
        source->resident = true;
    }

    const uint8_t* const patterns = unit->buffers[channel->buffers[2]].bytes;
    const uint8_t base_scans = patterns[DOS_DIRECTORY_SCANS_OFFSET];
    const uint8_t scans = cursor->slot != channel->media.slot && base_scans != 0 ? (uint8_t)(base_scans - 1u)
                                                                                 : base_scans;
    while (cursor->entry != DOS_UNUSED) {
        if (directory_patterns_exhausted(unit, channel, cursor->matched)) {
            cursor->track = 0;
            cursor->sector = 0;
            cursor->entry = 0;
            if (cursor->slot == channel->media.slot) {
                cursor->both_drives = false;
            }
            *complete = true;
            return true;
        }
        const uint8_t* const entry = source->bytes + cursor->entry;
        cursor->entry = cursor->entry == DISKIMAGE_SECTOR_SIZE - DISKIMAGE_DIRECTORY_ENTRY_SIZE
                            ? DOS_UNUSED
                            : cursor->entry + DISKIMAGE_DIRECTORY_ENTRY_SIZE;
        uint8_t candidate_matched = cursor->matched;
        if (directory_entry_matches(unit, channel, cursor->slot, entry, &candidate_matched, scans)) {
            *complete = true;
            return true;
        }
        cursor->matched = candidate_matched;
    }

    const bool exhausted = directory_patterns_exhausted(unit, channel, cursor->matched);
    const uint8_t next_track = exhausted ? 0 : source->bytes[0];
    const uint8_t next_sector = exhausted ? 0 : source->bytes[1];
    source->resident = false;
    if (!exhausted && next_track == cursor->track && next_sector == cursor->sector) {
        channel->ready = false;
        dos_status(unit, model, DOS_STATUS_READ_ERROR, next_track, next_sector);
        return false;
    }
    cursor->track = next_track;
    cursor->sector = next_sector;
    cursor->entry = 0;
    if (exhausted && cursor->slot == channel->media.slot) {
        cursor->both_drives = false;
    }
    return true;
}

// Commit same-drive lookahead progress so the next row does not repeat the search.
static bool directory_snapshot_commit_lookahead(dos_unit_t* const unit, dos_channel_t* const channel,
                                                const dos_directory_cursor_t* const cursor) {
    if (cursor->phase != DOS_DIRECTORY_ENTRIES) {
        return false;
    }

    if ((channel->directory == DOS_DIRECTORY_ENTRIES || channel->directory == DOS_DIRECTORY_HEADER) &&
        cursor->identity == channel->media.identity && cursor->slot == channel->media.slot) {
        unit->buffers[channel->buffers[2]].bytes[DOS_DIRECTORY_MATCHED_OFFSET] = cursor->matched;
        channel->directory_track = cursor->track;
        channel->directory_sector = cursor->sector;
        channel->traversed = cursor->traversed;
        channel->both_drives = cursor->both_drives;
        if (cursor->track == 0) {
            channel->directory_entry = cursor->entry;
            if (channel->directory == DOS_DIRECTORY_ENTRIES) {
                channel->directory = DOS_DIRECTORY_FOOTER;
            }
            return false;
        }
        channel->directory_entry =
            cursor->entry == DOS_UNUSED ? DISKIMAGE_SECTOR_SIZE - DISKIMAGE_DIRECTORY_ENTRY_SIZE
                                        : cursor->entry - DISKIMAGE_DIRECTORY_ENTRY_SIZE;
        return directory_source_matches(unit, channel, channel->media.slot, cursor->track, cursor->sector);
    }

    if (channel->directory == DOS_DIRECTORY_ENTRIES && channel->both_drives &&
        cursor->slot == (channel->media.slot ^ 1u)) {
        channel->directory_resume = *cursor;
        if (cursor->track != 0) {
            channel->directory_resume.entry =
                cursor->entry == DOS_UNUSED ? DISKIMAGE_SECTOR_SIZE - DISKIMAGE_DIRECTORY_ENTRY_SIZE
                                            : cursor->entry - DISKIMAGE_DIRECTORY_ENTRY_SIZE;
        }
        channel->directory_resume_pending = true;
        channel->directory_track = 0;
        channel->directory_sector = 0;
        channel->directory_entry = 0;
        channel->directory = DOS_DIRECTORY_FOOTER;
        return directory_source_matches(unit, channel, cursor->slot, cursor->track, cursor->sector);
    }

    return false;
}

// Publish the buffered rows and LSTDRV after STDIR's bounded initial work completes.
static void directory_snapshot_finish(dos_unit_t* const unit, dos_channel_t* const channel,
                                     const bool preserve_source) {
    dos_directory_work_t* const work = &unit->directory_work;
    if (!preserve_source) {
        unit->buffers[channel->buffers[1]].resident = false;
    }
    channel->singleton = (uint8_t)(DOS_DIRECTORY_PREFILL_FLAG | work->rows);
    channel->position = 0;
    channel->line_length = 0;
    channel->ready = true;
    unit->last_drive = unit->selected_drive;
    *work = (dos_directory_work_t){0};
}

// Abort the pending listing after a read or corrupt-link failure.
static void directory_snapshot_abort(dos_unit_t* const unit) {
    const uint8_t channel = unit->directory_work.channel;
    unit->directory_work = (dos_directory_work_t){0};
    free_channel(unit, channel);
}

// Advance one bounded fill or lookup-only lookahead step for a directory OPEN.
static void directory_snapshot_work(dos_unit_t* const unit, dos_media_bank_t* const media) {
    dos_directory_work_t* const work = &unit->directory_work;
    vet(work->channel < DOS_FILE_CHANNEL_COUNT, "directory work has an invalid channel");
    dos_channel_t* const channel = &unit->channels[work->channel];
    vet(channel->allocated && channel->directory != DOS_DIRECTORY_NONE, "directory work lost its channel");
    if (!channel->ready) {
        directory_snapshot_abort(unit);
        return;
    }

    if (work->phase == DOS_DIRECTORY_WORK_FILL) {
        if (work->rows < DOS_DIRECTORY_INITIAL_FILL_ROWS && !channel->line_eoi &&
            channel->directory != DOS_DIRECTORY_END) {
            if (prepare_directory_line(unit, media, channel, work->rows * DOS_DIRECTORY_LINE_SIZE)) {
                ++work->rows;
            } else if (!channel->ready) {
                directory_snapshot_abort(unit);
                return;
            } else if (channel->directory != DOS_DIRECTORY_END) {
                return;
            }
        }
        if (work->rows == DOS_DIRECTORY_INITIAL_FILL_ROWS && !channel->line_eoi &&
            channel->directory != DOS_DIRECTORY_END) {
            work->lookahead = (dos_directory_cursor_t){
                .identity = channel->media.identity,
                .traversed = channel->traversed,
                .track = channel->directory_track,
                .sector = channel->directory_sector,
                .entry = channel->directory_entry,
                .phase = channel->directory,
                .slot = channel->media.slot,
                .matched = unit->buffers[channel->buffers[2]].bytes[DOS_DIRECTORY_MATCHED_OFFSET],
                .both_drives = channel->both_drives,
            };
            work->phase = DOS_DIRECTORY_WORK_LOOKAHEAD;
            return;
        }
        if (channel->line_eoi || channel->directory == DOS_DIRECTORY_END) {
            directory_snapshot_finish(unit, channel, true);
        }
        return;
    }

    bool complete = false;
    if (!directory_lookahead_step(unit, media, channel, &work->lookahead, &complete)) {
        directory_snapshot_abort(unit);
    } else if (complete) {
        const bool preserve_source = directory_snapshot_commit_lookahead(unit, channel, &work->lookahead);
        directory_snapshot_finish(unit, channel, preserve_source);
    }
}

// Directory preview ends at a retained row, so a cancelled suffix cannot be evicted.
static unsigned int directory_stage(dos_unit_t* const unit, dos_media_bank_t* const media, dos_channel_t* const channel,
                                    uint8_t* const output, const unsigned int capacity, bool* const eoi) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/lstdir
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/lstdir
    //
    // GETDIR advances listing bytes as they are consumed. FIFO preview leaves
    // the initial fill and each later row resident across interruptions.
    *eoi = false;
    if (capacity == 0 || !channel->ready ||
        (unit->directory_work.phase != DOS_DIRECTORY_WORK_IDLE &&
         unit->directory_work.channel < DOS_FILE_CHANNEL_COUNT &&
         channel == &unit->channels[unit->directory_work.channel])) {
        return 0;
    }
    const uint8_t* const line = unit->buffers[channel->buffers[0]].bytes;
    if ((channel->singleton & DOS_DIRECTORY_PREFILL_FLAG) != 0) {
        const unsigned int prefill_length =
            (channel->singleton & DOS_DIRECTORY_PREFILL_COUNT_MASK) * DOS_DIRECTORY_LINE_SIZE;
        vet(channel->position <= prefill_length, "directory prefill cursor exceeds its contents");
        unsigned int count = prefill_length - channel->position;
        const unsigned int row_remaining =
            DOS_DIRECTORY_LINE_SIZE - channel->position % DOS_DIRECTORY_LINE_SIZE;
        if (count > row_remaining) {
            count = row_remaining;
        }
        if (count > capacity) {
            count = capacity;
        }
        memcpy(output, line + channel->position, count);
        *eoi = channel->line_eoi && channel->position + count == prefill_length;
        return count;
    }
    if (channel->position == channel->line_length && !prepare_directory_line(unit, media, channel, 0)) {
        return 0;
    }
    unsigned int count = channel->line_length - channel->position;
    if (count > capacity) {
        count = capacity;
    }
    memcpy(output, line + channel->position, count);
    // Only a preview reaching the final row's end carries listing EOI.
    *eoi = channel->line_eoi && channel->position + count == channel->line_length;
    return count;
}

// Produce one ordinary-file byte and its EOI, advancing the supplied cursor.
// Return false when not ready, exhausted, or unable to read the next byte.
static bool next_byte(dos_unit_t* const unit, dos_media_bank_t* const media, dos_channel_t* const channel,
                      uint8_t* const byte, bool* const eoi) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tst4
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tst4
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/opchnl
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/opchnl
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tst2
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tst2
    //
    // ROM tst4:GET0 makes a channel NOTRDY after its EOI byte is sent.
    // The C ready flag likewise prevents subsequent reads after completion.
    if (!channel->ready) {
        return false;
    }
    const uint8_t* bytes = unit->buffers[channel->buffers[channel->active]].bytes;
    if (channel->access == DOS_ACCESS_DIRECT) {
        // tst4:GET/RNDGET retain direct readiness after EOI and skip byte zero
        // when the pointer reaches LSTCHR. PUT and GET share this cursor.
        *byte = channel->direct_byte;
        *eoi = channel->direct_eoi;
        if (channel->secondary == IEEE_LOAD_CHANNEL && !*eoi) {
            // GET1 dispatches SA 0 through SEQGET/RDBYT before testing type.
            // GETBYT reads before incrementing, so the prepared byte repeats.
            // After EOI, GET00 instead takes the ordinary direct RNDGET path.
            channel->direct_byte = bytes[channel->position];
            channel->direct_eoi = channel->position == channel->direct_last;
            channel->position = channel->direct_eoi ? 0 : (uint8_t)(channel->position + 1u);
            return true;
        }
        if (*eoi) {
            channel->direct_eoi = false;
        }
        channel->position = channel->position == channel->direct_last ? 1 : (uint8_t)(channel->position + 1u);
        channel->direct_byte = bytes[channel->position];
        if (channel->position == channel->direct_last) {
            channel->direct_eoi = true;
        }
        return true;
    }
    if (channel->pointer_mode) {
        if (channel->failed) {
            return false;
        }
        *byte = channel->read_byte;
        *eoi = channel->read_eoi;
        if (*eoi) {
            channel->ready = false;
            return true;
        }
        // SEQGET rereads the selected byte. GETBYT wraps at LSTCHR or 255,
        // and RDBYT prepares EOI or switches pages before this byte is sent.
        const uint8_t last = channel->read_last;
        channel->read_byte = bytes[channel->position];
        channel->position = last != 0 && channel->position == last ? 0 : (uint8_t)(channel->position + 1u);
        if (channel->position == 0) {
            if (last != 0) {
                channel->read_eoi = true;
            } else if (!pointer_next_buffer(unit, media, channel)) {
                channel->failed = true;
            }
        }
        return true;
    }

    // ROM opchnl:OPNRCH/OR30 loses the initial one-byte EOF: RDBYT reads
    // offset 2 and wraps BUFTAB on equality with LSTCHR, but OR30 overwrites
    // its EOI state. Later reads expose offsets 0, 1, and 2, finally with EOI.
    // Reproduce payload, 0, 2, payload only for a final first-sector link 0/2.
    if (channel->singleton != 0) {
        static const uint8_t offsets[] = {2, 0, 1, 2};
        *byte = bytes[offsets[channel->singleton - 1]];
        *eoi = channel->singleton == count_of(offsets);
        if (*eoi) {
            channel->ready = false;
        } else {
            ++channel->singleton;
        }
        return true;
    }

    // ROM tst4:GET/SEQGET calls tst2:RDBYT. GETBYT advances BUFTAB, while
    // RDBYT/DBLBUF switch and refill buffers at a sector boundary. Here
    // position 256 selects the other owned buffer and follows the old link,
    // with load_buffer restarting the payload at 2. The traversed-sector
    // bound and failed-read returns are host safeguards, not retry emulation.
    if (channel->position == DISKIMAGE_SECTOR_SIZE) {
        if (bytes[0] == 0 ||
            channel->traversed++ >=
                media->units[channel->media.unit].slots[channel->media.slot].io.image.size / DISKIMAGE_SECTOR_SIZE) {
            return false;
        }
        const uint8_t track = bytes[0], sector = bytes[1];
        channel->active ^= 1u;
        if (!load_buffer(unit, media, channel, track, sector)) {
            return false;
        }
        bytes = unit->buffers[channel->buffers[channel->active]].bytes;
    }

    // ROM RDBYT records LSTCHR when the next-track byte is zero and marks
    // that last byte EOIOUT. Byte 1 is the last occupied offset, not a payload
    // count. Emit EOI when advancing beyond it, then retire C readiness.
    if (bytes[0] == 0 && channel->position > bytes[1]) {
        return false;
    }
    *byte = bytes[channel->position++];
    *eoi = bytes[0] == 0 && channel->position > bytes[1];
    if (*eoi) {
        channel->ready = false;
    }
    return true;
}

// Resolve a selected secondary and preview output with a retained source owner.
unsigned int dos_output_stage(dos_unit_t* const unit, dos_media_bank_t* const media, const uint8_t secondary,
                              uint8_t* const output, const unsigned int capacity, bool* const eoi,
                              dos_source_t* const source) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tst2
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tst2
    //
    // FNDRCH maps command SA 15 to ERRSA and resolves ordinary SA through
    // LINTAB. Keep that semantic decision here, not in the FIFO adapter.
    // The captured logical source remains authoritative until its staged
    // suffix is consumed or discarded, even if another TALK is selected.
    source->status = secondary == IEEE_COMMAND_CHANNEL;
    source->channel = source->status ? DOS_UNUSED : dos_find_channel(unit, secondary);
    if (source->status) {
        return dos_status_stage(unit, output, capacity, eoi);
    }
    if (source->channel == DOS_UNUSED) {
        *eoi = false;
        return 0;
    }
    return dos_stage(unit, media, source->channel, output, capacity, eoi);
}

// Commit a consumed prefix to the captured source, not the current selection.
void dos_output_get(dos_unit_t* const unit, dos_media_bank_t* const media, const dos_model_t model,
                    const dos_source_t source, const unsigned int count) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tst4
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tst4
    //
    // GET dispatches ordinary reads versus GETERC. Hardware supplies only
    // actual GET counts. Status CR clearing and file cursor advancement remain
    // DOS decisions, independent of SPI writes, DAV, and NDAC completion.
    if (source.status) {
        dos_status_get(unit, model, count);
    } else {
        dos_get(unit, media, source.channel, count);
    }
}

// Snapshot status progress for logging without exposing mutable DOS state.
dos_status_progress_t dos_status_progress(const dos_unit_t* const unit) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tst4
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tst4
    //
    // GETERC owns native error-channel progress. This host-only snapshot
    // reports the C retained-record cursor, with no equivalent ROM operation.
    // Diagnostics must not stage bytes or acknowledge GET as a side effect.
    return (dos_status_progress_t){.position = unit->status_position, .length = unit->status_length};
}

// Preview a bounded transmit prefix without committing the channel's GET cursor.
// Stop at capacity or EOI. Report a read error if a ready channel yields no byte.
unsigned int dos_stage(dos_unit_t* const unit, dos_media_bank_t* const media, const uint8_t channel,
                       uint8_t* const output, const unsigned int capacity, bool* const eoi) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tst4
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tst4
    //
    // ROM CHNDAT holds a prepared byte, advanced by tst4:GET as IEEE transfer
    // progresses. A FIFO burst may contain an unconsumed suffix after TALK
    // interruption, so preview must not commit that suffix as ROM GET progress.
    // The burst limit also bounds preview's use of the two shared buffer caches.
    vet(channel < DOS_FILE_CHANNEL_COUNT && capacity <= DOS_STAGE_CAPACITY && eoi != NULL &&
            (capacity == 0 || output != NULL),
        "invalid native staging window");
    *eoi = false;
    if (capacity == 0) {
        return 0;
    }
    dos_channel_t* const state = &unit->channels[channel];
    if (state->allocated && state->file_type == DISKIMAGE_FTYPE_REL) {
        if (!state->ready) {
            return 0;
        }
        // NRBUF can write, await a reused page or prefetch into the old page.
        // Commit the seam before staging bytes that depend on those jobs.
        const unsigned int limit = MIN(capacity, DISKIMAGE_SECTOR_SIZE - state->rel.record.pointer);
        const unsigned int length = dos_rel_reader_stage(&state->rel, media, unit->buffers[state->buffers[0]].bytes,
                                                         unit->buffers[state->buffers[1]].bytes, output, limit, eoi);
        if (state->rel.record.result == DOS_REL_RECORD_FAILED) {
            rel_read_state(unit, state);
        }
        return length;
    }
    if (unit->channels[channel].directory != DOS_DIRECTORY_NONE) {
        return directory_stage(unit, media, &unit->channels[channel], output, capacity, eoi);
    }

    // Advance a copy through next_byte until capacity or EOI. Cache fills may
    // occur, but the real position/active/ready stay unchanged on success.
    // dos_get later commits only the prefix actually taken from the FIFO.
    dos_channel_t cursor = unit->channels[channel];
    *eoi = false;
    unsigned int length = 0;
    while (length < capacity && next_byte(unit, media, &cursor, output + length, eoi)) {
        ++length;
        if (*eoi) {
            break;
        }
    }

    // Host policy retires a ready channel and publishes generic 23 if no byte
    // could be staged. Failure after a nonempty prefix returns that prefix
    // without EOI, deferring the error until progress reaches it, unlike full
    // ROM ERROR.
    if (length == 0 && unit->channels[channel].ready) {
        unit->channels[channel].ready = false;
        dos_status(unit, media->units[cursor.media.unit].model, DOS_STATUS_READ_ERROR, 0, 0);
    }
    return length;
}

// Commit ordinary-channel progress observed in the hardware FIFO GET count.
// The caller must supply only consumed bytes from a previously staged prefix.
void dos_get(dos_unit_t* const unit, dos_media_bank_t* const media, const uint8_t channel, const unsigned int count) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tst4
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tst4
    //
    // ROM tst4:GET advances after CHNDAT is taken, preparing the next byte
    // or clearing readiness after EOI. Replay next_byte against the real
    // channel to commit position, buffer switches, and readiness for count.
    // Bytes and EOI are already staged, so no second output copy is needed.
    vet(channel < DOS_FILE_CHANNEL_COUNT, "invalid native GET channel");
    dos_channel_t* const state = &unit->channels[channel];
    if (state->allocated && state->file_type == DISKIMAGE_FTYPE_REL) {
        for (unsigned int index = 0; index < count; ++index) {
            vet(state->ready, "REL GET exceeded its staged prefix");
            const uint8_t active = state->rel.record.active;
            const uint16_t number = state->rel.number;
            dos_rel_reader_get(&state->rel, state->rel_model, media, unit->buffers[state->buffers[0]].bytes,
                               unit->buffers[state->buffers[1]].bytes);
            if (state->rel.record.active != active || state->rel.record.result == DOS_REL_RECORD_NEEDS_LINK) {
                rel_queue_nrbuf(unit, state, active, state->rel.number != number);
            } else {
                if (state->rel.record.active == active) {
                    rel_next_cached(unit, media, state);
                }
                rel_read_state(unit, state);
            }
            if (state->rel.no_record) {
                unit->selected_drive = state->media.slot;
                dos_status(unit, state->rel_model, DOS_STATUS_NO_RECORD, 0, 0);
            }
        }
        return;
    }
    if (state->directory != DOS_DIRECTORY_NONE) {
        if ((state->singleton & DOS_DIRECTORY_PREFILL_FLAG) != 0) {
            const unsigned int prefill_length =
                (state->singleton & DOS_DIRECTORY_PREFILL_COUNT_MASK) * DOS_DIRECTORY_LINE_SIZE;
            vet(state->position <= prefill_length && count <= prefill_length - state->position,
                "directory GET exceeded its initial fill");
            state->position += count;
            if (state->position == prefill_length) {
                state->singleton = 1;
                state->position = 0;
                state->line_length = 0;
                if (state->line_eoi) {
                    state->ready = false;
                }
            }
            return;
        }
        vet(count <= (unsigned int)state->line_length - state->position, "directory GET exceeded its staged row");
        state->position += count;
        if (state->line_eoi && state->position == state->line_length) {
            state->ready = false;
        }
        return;
    }
    for (unsigned int index = 0; index < count; ++index) {
        uint8_t byte;
        bool eoi;
        const uint8_t before_active = state->active;
        const uint16_t before_pos = state->position;
        // Exceeding the staged prefix violates the transport/core contract.
        // Preparing or cancelling unconsumed FIFO bytes must not commit them.
        vet(next_byte(unit, media, state, &byte, &eoi), "native GET exceeded its staged prefix");
        if (state->access != DOS_ACCESS_DIRECT) {
            if (state->pointer_mode) {
                if (state->active != before_active &&
                    unit->buffers[state->buffers[state->active]].bytes[0] != 0) {
                    unit->selected_drive = state->media.slot;
                }
            } else if (before_pos == DISKIMAGE_SECTOR_SIZE - 2u &&
                       state->position == DISKIMAGE_SECTOR_SIZE - 1u) {
                const uint8_t* const cur = unit->buffers[state->buffers[state->active]].bytes;
                if (cur[0] != 0) {
                    dos_buffer_t* const alt = &unit->buffers[state->buffers[state->active ^ 1u]];
                    if (!alt->resident || alt->track != cur[0] || alt->sector != cur[1]) {
                        alt->track = cur[0];
                        alt->sector = cur[1];
                        alt->failed = read_sector(unit, media, state->media, cur[0], cur[1], alt->bytes) != DOS_MEDIA_OK;
                        alt->resident = true;
                    }
                    if (!alt->failed && alt->bytes[0] != 0) {
                        // RD1 calls SETDRN at byte 253 only when the next block links further.
                        unit->selected_drive = state->media.slot;
                    }
                }
            }
        }
    }
}

// Preview the retained error-channel suffix, including CR and its EOI.
// Do not consume status or clear the error when bytes are merely queued.
unsigned int dos_status_stage(const dos_unit_t* const unit, uint8_t* const output, const unsigned int capacity,
                              bool* const eoi) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tst4
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tst4
    //
    // ROM tst4:GETERC/GE10 presents ERRBUF text via CHNDAT. Copy the retained
    // C suffix, bounded by capacity, without changing status_position so a
    // partial or cancelled TALK preserves its still-unconsumed status.
    unsigned int length = unit->status_length - unit->status_position;
    if (length > capacity) {
        length = capacity;
    }
    memcpy(output, unit->status + unit->status_position, length);
    // ROM GETERC substitutes terminal CR with EOIOUT. The C record already
    // contains CR, so flag EOI only when preview reaches the record's end.
    *eoi = unit->status_position + length == unit->status_length;
    return length;
}

// Acknowledge consumed error-channel bytes and reset status at the CR boundary.
// Partial consumption neither clears the error nor restarts the old record.
void dos_status_get(dos_unit_t* const unit, const dos_model_t model, const unsigned int count) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tst4
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tst4
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/erproc
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/erproc
    //
    // ROM tst4:GETERC recognizes the terminal pointer, selects CR, calls
    // ERROFF and erproc:ERRTS0 with zero, then presents CR with EOIOUT.
    // The FIFO adaptation keeps the old response until actual GET includes
    // that staged CR. Validate and advance only the consumed prefix.
    vet(count <= (unsigned int)unit->status_length - unit->status_position,
        "native status GET exceeded its staged prefix");
    unit->status_position += count;

    // ROM ERRTS0 clears track/sector and formats the next OK response.
    // Publish that model-specific record only after CR consumption. The
    // ROM's LED manipulation is outside this retained-status implementation.
    if (unit->status_position == unit->status_length) {
        dos_status(unit, model, DOS_STATUS_OK, 0, 0);
    }
}
