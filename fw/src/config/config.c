// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#include "pch.h"
#include "config.h"

#include "driver.h"
#include "fatal.h"
#include "sd/sd.h"
#include "system/state.h"

typedef struct parser_s {
    yaml_parser_t parser;
    yaml_event_t event;
    const char* filename;
    FILE* file;
    const config_sink_t* sink;
    struct parser_s* previous;
    int depth;
    
    // CONFIG_ENUMERATE enumerates all, >= 0 executes a specific configuration.
    int target_index;
    int current_index;
    bool executing;
} parser_t;

typedef void (*parse_callback_t)(parser_t* parser);

static void __attribute__((format(printf, 2, 0), noreturn)) vfatal_parse_error(
    const parser_t* const parser,
    const char* const format,
    va_list args
) {
    char message[256];
    const int written = vsnprintf(message, sizeof(message), format, args);
    if (written < 0) {
        strcpy(message, "unable to display error details");
    } else if ((size_t) written >= sizeof(message)) {
        strcpy(message, "error details too long to display");
    }

    const char* const problem = parser->parser.problem;
    const yaml_mark_t* const mark = problem != NULL
        ? &parser->parser.problem_mark
        : &parser->event.start_mark;

    fatal(
        "error parsing file:\n'%s'\n\nLine %zu, Column %zu:\n%s%s%s",
        parser->filename,
        mark->line + 1,
        mark->column + 1,
        problem != NULL ? problem : "",
        problem != NULL ? "\n" : "",
        message
    );
}

static void __attribute__((format(printf, 2, 3), noreturn)) fatal_parse_error(
    const parser_t* const parser,
    const char* const format,
    ...
) {
    va_list args;
    va_start(args, format);
    vfatal_parse_error(parser, format, args);
    va_end(args);
}

static void __attribute__((format(printf, 3, 4))) vet_parser(
    const parser_t* const parser,
    bool condition,
    const char* const format,
    ...
) {
    if (!condition) {
        va_list args;
        va_start(args, format);
        vfatal_parse_error(parser, format, args);
        va_end(args);
    }
}

static void on_action_load(const parser_t* const parser, const char* file, uint32_t address) {
    if (parser->executing && parser->sink->setup && parser->sink->setup->on_load) {
        parser->sink->setup->on_load(parser->sink->setup->context, file, address);
    }
}

static void on_action_patch(const parser_t* const parser, uint32_t address, const binary_t* binary) {
    if (parser->executing && parser->sink->setup && parser->sink->setup->on_patch) {
        parser->sink->setup->on_patch(parser->sink->setup->context, address, binary);
    }
}

static void on_action_copy(const parser_t* const parser, uint32_t source, uint32_t destination, uint32_t length) {
    if (parser->executing && parser->sink->setup && parser->sink->setup->on_copy) {
        parser->sink->setup->on_copy(parser->sink->setup->context, source, destination, length);
    }
}

static void on_action_mount(const parser_t* const parser, uint32_t device, uint32_t drive, const char* filename) {
    if (parser->executing && parser->sink->setup && parser->sink->setup->on_mount) {
        parser->sink->setup->on_mount(parser->sink->setup->context, device, drive, filename);
    }
}

static void on_action_fix_checksum(const parser_t* const parser, uint32_t start_addr, uint32_t end_addr, uint32_t fix_addr, uint32_t checksum) {
    if (parser->executing && parser->sink->setup && parser->sink->setup->on_fix_checksum) {
        parser->sink->setup->on_fix_checksum(parser->sink->setup->context, start_addr, end_addr, fix_addr, checksum);
    }
}

static yaml_char_t* get_current_anchor(parser_t* parser) {
    switch (parser->event.type) {
        case YAML_MAPPING_START_EVENT: return parser->event.data.mapping_start.anchor;
        case YAML_SEQUENCE_START_EVENT: return parser->event.data.sequence_start.anchor;
        case YAML_SCALAR_EVENT: return parser->event.data.scalar.anchor;
        default: return NULL;
    }
}

static char* type_to_string(yaml_event_type_t type) {
    switch (type) {
        case YAML_NO_EVENT: return "(none)";
        case YAML_STREAM_START_EVENT: return "stream start";
        case YAML_STREAM_END_EVENT: return "stream end";
        case YAML_DOCUMENT_START_EVENT: return "document start";
        case YAML_DOCUMENT_END_EVENT: return "document end";
        case YAML_MAPPING_START_EVENT: return "mapping start";
        case YAML_MAPPING_END_EVENT: return "mapping end";
        case YAML_SEQUENCE_START_EVENT: return "sequence start";
        case YAML_SEQUENCE_END_EVENT: return "sequence end";
        case YAML_SCALAR_EVENT: return "scalar";
        case YAML_ALIAS_EVENT: return "alias";

        default: return "(unknown)";
    }
}

static void assert_yaml_type(parser_t* parser, yaml_event_type_t expected_type) {
    if (parser->event.type != expected_type) {
        fatal_parse_error(parser, "Expected %s, but got %s",
            type_to_string(expected_type),
            type_to_string(parser->event.type));
    }
}

static void push_parser(parser_t* parser);
static void pop_parser(parser_t* parser);

static void mark_parser_depth(parser_t* parser) {
    switch (parser->event.type) {
        case YAML_STREAM_START_EVENT:
        case YAML_DOCUMENT_START_EVENT:
        case YAML_MAPPING_START_EVENT:
        case YAML_SEQUENCE_START_EVENT: {
            parser->depth = 0;
            break;
        }

        default: {
            parser->depth = -1;
            break;
        }
    }
}

static void vetted_yaml_parse_next(parser_t* parser) {
    if (!yaml_parser_parse(&parser->parser, &parser->event)) {
        fatal_parse_error(parser, "(YAML is malformed)");
    }
}

static void parse_next(parser_t* parser) {
    if (parser->depth < 0) {
        pop_parser(parser);
        assert_yaml_type(parser, YAML_ALIAS_EVENT);
    }

    yaml_event_delete(&parser->event);
    vetted_yaml_parse_next(parser);

    switch (parser->event.type) {
        case YAML_STREAM_START_EVENT: { parser->depth++; break; }
        case YAML_STREAM_END_EVENT: { parser->depth--; break; }

        case YAML_DOCUMENT_START_EVENT: { parser->depth++; break; }
        case YAML_DOCUMENT_END_EVENT: { parser->depth--; break; }

        case YAML_MAPPING_START_EVENT: { parser->depth++; break; }
        case YAML_MAPPING_END_EVENT: { parser->depth--; break; }

        case YAML_SEQUENCE_START_EVENT: { parser->depth++; break; }
        case YAML_SEQUENCE_END_EVENT: { parser->depth--; break; }

        case YAML_ALIAS_EVENT: {
            const yaml_char_t* target_anchor = parser->event.data.alias.anchor;
            
            push_parser(parser);
            
            while (true) {
                const yaml_char_t* current_anchor = get_current_anchor(parser);
                
                if (current_anchor != NULL &&
                    strcmp((const char*) target_anchor, (const char*) current_anchor) == 0) {
                    mark_parser_depth(parser);
                    break;
                }
                
                parse_next(parser);
            }
            break;
        }

        default: break;
    }
}

static void parse_expect_type(parser_t* parser, yaml_event_type_t expected_type) {
    parse_next(parser);
    assert_yaml_type(parser, expected_type);
}

static void init_parser(parser_t* parser, const char* filename, const config_sink_t* const sink, int target_index) {
    memset(parser, 0, sizeof(parser_t));

    parser->filename = filename;
    parser->sink = sink;
    parser->depth = 0;
    parser->target_index = target_index;
    parser->current_index = 0;
    parser->executing = false;

    vet_parser(parser, yaml_parser_initialize(&parser->parser), "yaml_parser_initialize failed");

    parser->file = sd_open(filename, "r");
    vet_parser(parser, parser->file != NULL, "file '%s' not found", filename);

    yaml_parser_set_input_file(&parser->parser, parser->file);

    parse_expect_type(parser, YAML_STREAM_START_EVENT);
    parse_expect_type(parser, YAML_DOCUMENT_START_EVENT);
}

static void deinit_parser(parser_t* parser) {
    vet_parser(parser, parser->previous == NULL, "deinit_parser with non-empty stack");
    vet_parser(parser, parser->depth == 0, "deinit_parser depth=%d", parser->depth);
    yaml_event_delete(&parser->event);
    yaml_parser_delete(&parser->parser);
    fclose((FILE*) parser->file);
}

static void push_parser(parser_t* parser) {
    parser_t* saved_parser = vetted_malloc(sizeof(parser_t));
    memcpy(/* dest: */ saved_parser, /* src: */ parser, sizeof(parser_t));
    init_parser(parser, saved_parser->filename, saved_parser->sink, saved_parser->target_index);
    // Reopening an alias changes the reader, not the selected configuration.
    parser->current_index = saved_parser->current_index;
    parser->executing = saved_parser->executing;
    parser->previous = saved_parser;
}

static void pop_parser(parser_t* parser) {
    vet_parser(parser->previous, parser->depth == -1, "unbalanced yaml (depth=%d)", parser->depth);

    parser_t* previous_parser = parser->previous;
    vet_parser(parser, previous_parser != NULL, "pop_parser with empty stack");
    parser->previous = NULL;
    
    parser->depth = 0;
    deinit_parser(parser);
    memcpy(/* dest: */ parser, /* src: */ previous_parser, sizeof(parser_t));
    free(previous_parser);
}

static void parse_skip(parser_t* parser, void* context, size_t context_size) {
    (void) context;
    (void) context_size;

    int start_depth = parser->depth;
    parse_next(parser);

    switch (parser->event.type) {
        case YAML_MAPPING_START_EVENT:
        case YAML_SEQUENCE_START_EVENT: {
            assert (parser->depth > start_depth);
            
            while (parser->depth > start_depth) {
                parse_next(parser);
            }
            break;
        }

        case YAML_ALIAS_EVENT:
        case YAML_SCALAR_EVENT:
            break;

        default:
            fatal_parse_error(parser, "cannot skip %s",
                type_to_string(parser->event.type));
    }
}

static const char* get_current_string(parser_t* state) {
    assert_yaml_type(state, YAML_SCALAR_EVENT);
    return (const char*) state->event.data.scalar.value;
}

// Helper function to parse a scalar value
static void parse_string(parser_t* parser, char* buffer, size_t buffer_size) {
    parse_expect_type(parser, YAML_SCALAR_EVENT);
    strncpy(buffer, get_current_string(parser), buffer_size - 1);
    buffer[buffer_size - 1] = '\0';
}

static void parse_as_string(parser_t* parser, void* context, size_t context_size) {
    return parse_string(parser, (char*) context, context_size);
}

// Keeps the output capacity and the caller's directory explicit for path parsing.
typedef struct {
    char (*output)[SD_PATH_MAX];
    sd_dir_t directory;
} path_context_t;

// Preserves the scalar, checking its full path with the caller's directory prefix.
static void parse_as_path(parser_t* parser, void* context, size_t context_size) {
    (void)context_size;
    assert(context_size == sizeof(path_context_t));
    const path_context_t* const path_context = context;
    parse_expect_type(parser, YAML_SCALAR_EVENT);
    const char* path = get_current_string(parser);
    const size_t length = strlen(path);
    const char* prefix = sd_dir_prefix(path_context->directory);
    vet_path_length(length + strlen(prefix));
    memcpy(*path_context->output, path, length + 1);
}

static void parse_uint32(parser_t* parser, uint32_t* value) {
    parse_expect_type(parser, YAML_SCALAR_EVENT);
    const char* buffer = get_current_string(parser);

    char* endptr = NULL;
    *value = strtoul(buffer, &endptr, 0);
    if (endptr == buffer || *endptr != '\0') {
        fatal_parse_error(parser, "not an unsigned integer: '%s'", buffer);
    }
}

static void parse_as_uint32(parser_t* parser, void* context, size_t context_size) {
    (void)context_size;
    assert(context_size == sizeof(uint32_t));
    return parse_uint32(parser, (uint32_t*) context);
}

static void parse_hex(parser_t* parser, binary_t* binary, size_t expected_size) {
    parse_expect_type(parser, YAML_SCALAR_EVENT);

    if (binary->data != NULL || binary->size != 0) {
        fatal_parse_error(parser, "duplicate binary/hex entry");
    }

    const char* str = get_current_string(parser);

    size_t len = strlen(str);
    if (len == 0) {
        fatal_parse_error(parser, "hex string must not be empty");
    } else if (len % 2 != 0) {
        fatal_parse_error(parser, "hex string must have even length");
    } else if (expected_size != 0 && len != expected_size * 2) {
        fatal_parse_error(
            parser,
            "expected %zu chars, got %zu",
            expected_size * 2,
            len
        );
    }

    binary->size = len / 2;
    binary->data = vetted_malloc(binary->size);

    for (size_t write_index = 0, read_index = 0; write_index < binary->size; write_index++) {
        char hex_byte[3] = { str[read_index++], str[read_index++], '\0' };
        char* endptr = NULL;
        long value = strtol(hex_byte, &endptr, 16);

        if (*endptr != '\0') {
            fatal_parse_error(parser, "Invalid hex '%s'", hex_byte);
        }

        binary->data[write_index] = (uint8_t) value;
    }
}

static void parse_as_hex(parser_t* parser, void* context, size_t context_size) {
    (void) context_size;
    assert(context_size == sizeof(binary_t));
    parse_hex(parser, (binary_t*) context, 0);
}

typedef struct fixed_hex_context_s {
    binary_t* output;
    size_t expected_size;
} fixed_hex_context_t;

static void parse_as_fixed_hex(parser_t* parser, void* context, size_t context_size) {
    (void) context_size;
    assert(context_size == sizeof(fixed_hex_context_t));
    const fixed_hex_context_t* const fixed_hex = (const fixed_hex_context_t*) context;
    parse_hex(parser, fixed_hex->output, fixed_hex->expected_size);
}

typedef void (*map_dispatch_fn_t)(parser_t* parser, void* context, size_t context_size);

typedef struct map_dipatch_entry_s {
    const char* key;
    const map_dispatch_fn_t fn;
    void* context;
    size_t context_size;
} map_dispatch_entry_t;

static void parse_mapping_continued(parser_t* parser, const map_dispatch_entry_t dispatch[]) {
    while (true) {
        parse_next(parser);

        if (parser->event.type == YAML_MAPPING_END_EVENT) { return; }
        else {
            assert_yaml_type(parser, YAML_SCALAR_EVENT);

            const char* const key = (const char*) parser->event.data.scalar.value;

            // Scan the dispatch table for a matching key
            const map_dispatch_entry_t* pEntry = &dispatch[0];
            while (true) {
                if (pEntry->key == NULL) {
                    fatal_parse_error(parser, "Unknown key '%s'", key);
                } else if (strcmp(key, pEntry->key) == 0) {
                    pEntry->fn(parser, pEntry->context, pEntry->context_size);
                    break;
                } else {
                    pEntry++;
                }
            }
        }
    }
}

static void parse_mapping(parser_t* parser, const map_dispatch_entry_t dispatch[]) {
    assert_yaml_type(parser, YAML_MAPPING_START_EVENT);
    parse_mapping_continued(parser, dispatch);
}

static void parse_sequence(parser_t* parser, parse_callback_t on_item_fn) {
    assert_yaml_type(parser, YAML_SEQUENCE_START_EVENT);

    while (true) {
        parse_next(parser);
        
        if (parser->event.type == YAML_SEQUENCE_END_EVENT) { return; }
        else { on_item_fn(parser); }
    }
}

static void parse_action_load_file_entry(parser_t* parser) {
    char file[SD_PATH_MAX] = { 0 };
    path_context_t file_path = { &file, SD_DIR_NONE };
    uint32_t address = 0;
    
    parse_mapping(parser, (const map_dispatch_entry_t[]) {
        { "file", parse_as_path, &file_path, sizeof(file_path) },
        { "address", parse_as_uint32, &address, sizeof(address) },
        { NULL, NULL, NULL, 0 }
    });

    on_action_load(parser, file, address);
}

static void parse_action_load_files(parser_t* parser, void* context, size_t context_size) {
    (void)context;
    (void)context_size;

    parse_expect_type(parser, YAML_SEQUENCE_START_EVENT);
    parse_sequence(parser, parse_action_load_file_entry);
}

static void parse_action_load(parser_t* parser, void* context, size_t context_size) {
    (void)context;
    (void)context_size;
    
    parse_mapping_continued(parser, (const map_dispatch_entry_t[]) {
        { "files", parse_action_load_files, NULL, 0 },
        { NULL, NULL, NULL, 0 }
    });
}

static void parse_action_patch(parser_t* parser, void* context, size_t context_size) {
    (void)context;
    (void)context_size;

    uint32_t address = 0;

    binary_t binary = { 0 };

    parse_mapping_continued(parser, (const map_dispatch_entry_t[]) {
        { "address", parse_as_uint32, &address, sizeof(uint32_t) },
        { "hex", parse_as_hex, &binary, sizeof(binary) },
        { NULL, NULL, NULL, 0 }
    });

    on_action_patch(parser, address, &binary);
    free(binary.data);
}

static void parse_action_copy(parser_t* parser, void* context, size_t context_size) {
    (void)context;
    (void)context_size;

    uint32_t source = 0;
    uint32_t destination = 0;
    uint32_t length = 0;

    parse_mapping_continued(parser, (const map_dispatch_entry_t[]) {
        { "source", parse_as_uint32, &source, sizeof(uint32_t) },
        { "destination", parse_as_uint32, &destination, sizeof(uint32_t) },
        { "length", parse_as_uint32, &length, sizeof(uint32_t) },
        { NULL, NULL, NULL, 0 }
    });

    on_action_copy(parser, source, destination, length);
}

static void parse_action_mount(parser_t* parser, void* context, size_t context_size) {
    (void)context;
    (void)context_size;

    // If the user does not specify a device or drive, default to device 8, drive 0.
    uint32_t device = 8;
    uint32_t drive = 0;

    char filename[SD_PATH_MAX] = { 0 };
    path_context_t image_path = { &filename, SD_DIR_DISK };

    parse_mapping_continued(parser, (const map_dispatch_entry_t[]) {
        { "device", parse_as_uint32, &device, sizeof(device) },
        { "drive", parse_as_uint32, &drive, sizeof(drive) },
        { "file", parse_as_path, &image_path, sizeof(image_path) },
        { NULL, NULL, NULL, 0 }
    });

    if (device < 8 || device > 11) {
        fatal_parse_error(
            parser,
            "Invalid IEEE device: %lu (must be 8-11)",
            (unsigned long) device
        );
    }
    if (drive >= 2) {
        fatal_parse_error(
            parser,
            "Invalid IEEE drive: %lu (must be 0 or 1)",
            (unsigned long) drive
        );
    }
    if (filename[0] == '\0') {
        fatal_parse_error(parser, "Missing disk image filename");
    }

    on_action_mount(parser, device, drive, filename);
}

static void parse_action_set(parser_t* parser, void* context, size_t context_size) {
    (void)context;
    (void)context_size;

    // Parse video-ram-kb from YAML (1-4), then convert to mask (0-3)
    uint32_t video_ram_kb = 1;  // Default: 1KB

    binary_t tape_blob = { 0 };
    fixed_hex_context_t tape_hex = {
        .output = &tape_blob,
        .expected_size = TAPE_CONFIG_SIZE,
    };

    // 'cpu' selects the in-fabric CPU; default auto (the
    // physical 6502 when populated, else the soft core).
    char cpu_str[16] = { 0 };

    options_t options = {
        .columns = 40,          // Default value
        .video_ram_mask =       // Default value (will be derived from video_ram_kb)
            pet_video_ram_mask_1kb,
        .tape_enabled = false,  // Default: disabled
        .tape = { 0 },
        .cpu = CPU_AUTO,        // Default: physical 6502 if populated, else soft
        .superpet_io = false,   // Default: stock PET machine
        .jiffy_source = pet_jiffy_source_vert_drive,
    };
    char machine_str[16] = { 0 };
    char jiffy_str[16] = { 0 };

    parse_mapping_continued(parser, (const map_dispatch_entry_t[]) {
        { "columns", parse_as_uint32, &options.columns, sizeof(options.columns) },
        { "video-ram-kb", parse_as_uint32, &video_ram_kb, sizeof(video_ram_kb) },
        { "tape", parse_as_fixed_hex, &tape_hex, sizeof(tape_hex) },
        { "cpu", parse_as_string, &cpu_str, sizeof(cpu_str) },
        { "machine", parse_as_string, &machine_str, sizeof(machine_str) },
        { "jiffy", parse_as_string, &jiffy_str, sizeof(jiffy_str) },
        { NULL, NULL, NULL, 0 }
    });

    if (cpu_str[0] != '\0') {
        if      (strcmp(cpu_str, "6809") == 0)     options.cpu = CPU_SOFT_6809;
        else if (strcmp(cpu_str, "6502") == 0)     options.cpu = CPU_SOFT_6502;
        else if (strcmp(cpu_str, "physical") == 0) options.cpu = CPU_PHYS_6502;
        else if (strcmp(cpu_str, "auto") == 0)     options.cpu = CPU_AUTO;
        else fatal_parse_error(parser, "Invalid cpu: '%s' (expected 6809, 6502, physical, or auto)", cpu_str);
    }

    if (machine_str[0] != '\0') {
        if      (strcmp(machine_str, "superpet") == 0) options.superpet_io = true;
        else if (strcmp(machine_str, "pet") == 0)      options.superpet_io = false;
        else fatal_parse_error(parser, "Invalid machine: '%s' (expected pet or superpet)", machine_str);
    }

    if (jiffy_str[0] != '\0') {
        if      (strcmp(jiffy_str, "video-on") == 0)   options.jiffy_source = pet_jiffy_source_video_on;
        else if (strcmp(jiffy_str, "vert-drive") == 0) options.jiffy_source = pet_jiffy_source_vert_drive;
        else fatal_parse_error(parser, "Invalid jiffy: '%s' (expected vert-drive or video-on)", jiffy_str);
    }

    if (options.columns != 40 && options.columns != 80) {
        fatal_parse_error(
            parser,
            "Invalid number of columns: %lu (must be 40 or 80)",
            (unsigned long) options.columns
        );
    }

    if (video_ram_kb < 1 || video_ram_kb > 4) {
        fatal_parse_error(
            parser,
            "Invalid video RAM size: %lu KB (must be 1-4)",
            (unsigned long) video_ram_kb
        );
    }

    // Convert KB (1-4) to mask (0-3)
    options.video_ram_mask = video_ram_kb - 1;

    // If the tape hex blob was present, copy the decoded bytes into options.
    if (tape_blob.size != 0) {
        memcpy(&options.tape, tape_blob.data, TAPE_CONFIG_SIZE);
        options.tape_enabled = true;
    }

    if (parser->executing && parser->sink->setup && parser->sink->setup->on_set_options) {
        parser->sink->setup->on_set_options(parser->sink->setup->context, &options);
    }

    free(tape_blob.data);
}

static void parse_action_fix_checksum(parser_t* parser, void* context, size_t context_size) {
    (void)context;
    (void)context_size;

    uint32_t start_addr = 0;
    uint32_t end_addr = 0;
    uint32_t fix_addr = 0;
    uint32_t checksum = 0;

    parse_mapping_continued(parser, (const map_dispatch_entry_t[]) {
        { "start-addr", parse_as_uint32, &start_addr, sizeof(uint32_t) },
        { "end-addr", parse_as_uint32, &end_addr, sizeof(uint32_t) },
        { "fix-addr", parse_as_uint32, &fix_addr, sizeof(uint32_t) },
        { "checksum", parse_as_uint32, &checksum, sizeof(uint32_t) },
        { NULL, NULL, NULL, 0 }
    });

    on_action_fix_checksum(parser, start_addr, end_addr, fix_addr, checksum);
}

static void parse_action(parser_t* parser, void* context, size_t context_size) {
    (void)context;
    (void)context_size;
    
    parse_next(parser);
    const char* action = get_current_string(parser);

    if (strcmp(action, "load") == 0) {
        parse_action_load(parser, NULL, 0);
    } else if (strcmp(action, "patch") == 0) {
        parse_action_patch(parser, NULL, 0);
    } else if (strcmp(action, "copy") == 0) {
        parse_action_copy(parser, NULL, 0);
    } else if (strcmp(action, "mount") == 0) {
        parse_action_mount(parser, NULL, 0);
    } else if (strcmp(action, "set") == 0) {
        parse_action_set(parser, NULL, 0);
    } else if (strcmp(action, "fix-checksum") == 0) {
        parse_action_fix_checksum(parser, NULL, 0);
    } else {
        fatal_parse_error(parser, "Unknown action '%s'", action);
    }
}

static void parse_action_list(parser_t* parser, void* context, size_t context_size);

static void parse_then_else(parser_t* parser, void* context, size_t context_size) {
    (void)context_size;
    assert(context_size == sizeof(bool));
    bool condition = *((bool*)context);

    if (condition) {
        parse_action_list(parser, NULL, 0);
    } else {
        //assert_yaml_type(parser, YAML_SEQUENCE_START_EVENT);
        parse_skip(parser, NULL, 0);
    }
}

static pet_keyboard_model_t get_pet_keyboard_model(const parser_t* const parser) {
    const setup_sink_t* const setup_sink = parser->sink->setup;

    // 'setup_sink' is only defined when applying a configuration.  When not applying a
    // configuration, the returned value is unimportant.
    return setup_sink == NULL
        ? pet_keyboard_model_graphics
        : setup_sink->system_state->pet_keyboard_model;
}

static void parse_if(parser_t* parser, void* context, size_t context_size) {
    (void)context;
    (void)context_size;
    
    parse_next(parser);
    const char* condition = get_current_string(parser);
    bool then_value = false;

    if (strcmp(condition, "graphics") == 0) {
        then_value = get_pet_keyboard_model(parser) == pet_keyboard_model_graphics;
    } else {
        fatal_parse_error(parser, "Unknown if-cond '%s'", condition);
    }

    bool else_value = !then_value;

    parse_mapping_continued(parser, (const map_dispatch_entry_t[]) {
        { "then", parse_then_else, &then_value, sizeof(then_value) },
        { "else", parse_then_else, &else_value, sizeof(else_value) },
        { NULL, NULL, NULL, 0 }
    });
}

static void parse_action_list_entry(parser_t* parser) {
    assert_yaml_type(parser, YAML_MAPPING_START_EVENT);

    parse_next(parser);
    const char* action = get_current_string(parser);

    if (strcmp(action, "action") == 0) {
        parse_action(parser, NULL, 0);
    } else if (strcmp(action, "if") == 0) {
        parse_if(parser, NULL, 0);
    } else {
        fatal_parse_error(parser, "Unknown action '%s'", action);
    }
}

// Helper function to parse a list of actions
static void parse_action_list(parser_t* parser, void* context, size_t context_size) {
    (void)context;
    (void)context_size;

    parse_expect_type(parser, YAML_SEQUENCE_START_EVENT);
    parse_sequence(parser, parse_action_list_entry);
}

typedef struct parse_config_context_s {
    char name[80];
} parse_config_context_t;

// Helper function to parse an individual config
static void parse_config(parser_t* parser) {
    // Update executing state based on current config index
    if (parser->target_index >= 0) {
        parser->executing = (parser->current_index == parser->target_index);
    }
    
    if (parser->sink->on_enter_config) {
        parser->sink->on_enter_config(parser->sink->context);
    }

    char id[CONFIG_TEXT_CAPACITY] = { 0 };
    char name[CONFIG_TEXT_CAPACITY] = { 0 };

    parse_mapping(parser, (const map_dispatch_entry_t[]) {
        { "id", parse_as_string, &id, sizeof(id) },
        { "name", parse_as_string, &name, sizeof(name) },
        { "setup", parse_action_list, NULL, 0 },
        { NULL, NULL, NULL, 0 }
    });

    // Menu rendering requires the stored (possibly truncated) name to contain
    // no line breaks.  Line breaks beyond the truncation point are ignored.
    vet_parser(parser, strpbrk(name, "\r\n") == NULL, "config name must be a single line");

    if (parser->sink->on_exit_config) {
        parser->sink->on_exit_config(parser->sink->context, id, name);
    }
    
    // Increment config index and clear executing flag after processing this config
    parser->current_index++;
    parser->executing = false;
}

// Helper function to parse a list of configs
static void parse_config_list(parser_t* parser, void* context, size_t context_size) {
    (void)context;
    (void)context_size;

    parse_expect_type(parser, YAML_SEQUENCE_START_EVENT);
    parse_sequence(parser, parse_config);
}

// Helper function to parse the top-level 'default' key
static void parse_default(parser_t* parser, void* context, size_t context_size) {
    (void)context;
    (void)context_size;

    parse_expect_type(parser, YAML_SCALAR_EVENT);
    const char* name = get_current_string(parser);

    if (parser->sink->on_default) {
        parser->sink->on_default(parser->sink->context, name);
    }
}

// Verifies the config format before any version-dependent entries are parsed.
static void parse_format_version(parser_t* parser) {
    parse_next(parser);
    if (parser->event.type != YAML_SCALAR_EVENT ||
        strcmp(get_current_string(parser), "format-version") != 0) {
        fatal_parse_error(
            parser,
            "config.yaml is incompatible with the installed firmware "
            "(format-version must be the first entry)"
        );
    }

    parse_next(parser);
    if (parser->event.type != YAML_SCALAR_EVENT) {
        fatal_parse_error(
            parser,
            "config.yaml is incompatible with the installed firmware "
            "(expected scalar format-version %u)",
            CONFIG_FORMAT_VERSION
        );
    }

    const char* const version_text = get_current_string(parser);
    char* end = NULL;
    const unsigned long version = strtoul(version_text, &end, 0);
    if (end == version_text || *end != '\0' || version != CONFIG_FORMAT_VERSION) {
        fatal_parse_error(
            parser,
            "config.yaml is incompatible with the installed firmware "
            "(expected format-version %u, found '%s')",
            CONFIG_FORMAT_VERSION,
            version_text
        );
    }
}

void parse_config_file(const char* filename, const config_sink_t* const sink, int target_index) {
    parser_t parser;

    init_parser(&parser, filename, sink, target_index);

    parse_expect_type(&parser, YAML_MAPPING_START_EVENT);
    parse_format_version(&parser);

    parse_mapping_continued(&parser, (const map_dispatch_entry_t[]) {
        { "configs", parse_config_list, NULL, 0 },
        { "default", parse_default, NULL, 0 },
        { "data", parse_skip, NULL, 0 },
        { NULL, NULL, NULL, 0 }
    });

    parse_expect_type(&parser, YAML_DOCUMENT_END_EVENT);
    parse_expect_type(&parser, YAML_STREAM_END_EVENT);

    deinit_parser(&parser);
}
