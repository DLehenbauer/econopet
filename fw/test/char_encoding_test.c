// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#include "../src/display/char_encoding.h"
#include "char_encoding_test.h"
#include <stdbool.h>
#include <string.h>

// Test that printable ASCII characters map correctly to their corresponding
// VROM offsets.
START_TEST(test_ascii_to_vrom) {
    // Check '0-9'
    for (uint8_t i = 0; i < 10; i++) {
        ck_assert_uint_eq(ascii_to_vrom('0' + i), 0x30 + i);
    }

    // Check 'a-z' and 'A-Z'
    for (uint8_t i = 0; i < 26; i++) {
        ck_assert_uint_eq(ascii_to_vrom('a' + i), 0x01 + i);
        ck_assert_uint_eq(ascii_to_vrom('A' + i), 0x41 + i);
    }

    // Check ' !"#$%&'()*+,-./'
    for (uint8_t c = 0x20; c <= 0x2F; c++) {
        ck_assert_uint_eq(ascii_to_vrom(c), c);
    }

    // Check ':;<=>?'
    for (uint8_t c = 0x3A; c <= 0x3F; c++) {
        ck_assert_uint_eq(ascii_to_vrom(c), c);
    }

    // Check '[\]^'
    for (uint8_t c = '['; c <= '^'; c++) {
        ck_assert_uint_eq(ascii_to_vrom(c), c - 0x40);
    }

    // Remaining special characters with unique mappings
    ck_assert_uint_eq(ascii_to_vrom('@'), 0x00);    // Disjoint
    ck_assert_uint_eq(ascii_to_vrom('_'), 0x64);    // Substitute PETSCII character gfx
    ck_assert_uint_eq(ascii_to_vrom('`'), 0x27);    // Substitute single quote (')
    ck_assert_uint_eq(ascii_to_vrom('{'), 0x6B);    // Substitute PETSCII character gfx
    ck_assert_uint_eq(ascii_to_vrom('|'), 0x5B);    // Substitute PETSCII character gfx
    ck_assert_uint_eq(ascii_to_vrom('}'), 0x73);    // Substitute PETSCII character gfx
    ck_assert_uint_eq(ascii_to_vrom('~'), 0x71);    // Substitute PETSCII character gfx

    // Boundary conditions
    ck_assert_uint_eq(ascii_to_vrom(128), 0x00);  // Out of range
    ck_assert_uint_eq(ascii_to_vrom(255), 0x00);  // Out of range
} END_TEST

// Test VROM to terminal conversion returns valid strings for every quadrant and glyph
START_TEST(test_vrom_to_term_not_null) {
    for (unsigned int q = 0; q < VROM_QUADRANT_COUNT; q++) {
        for (uint8_t i = 0; i < VROM_GLYPH_COUNT; i++) {
            const char* str = vrom_to_term(q, i);
            ck_assert_ptr_nonnull(str);
            ck_assert_uint_gt(strlen(str), 0);
        }
    }
} END_TEST

// Test VROM to terminal for representative glyphs in all four character ROM quadrants
START_TEST(test_vrom_to_term_standard_chars) {
    // Quadrant 0: PET uppercase / graphics
    ck_assert_str_eq(vrom_to_term(0, 0x01), "A");
    ck_assert_str_eq(vrom_to_term(0, 0x1A), "Z");
    ck_assert_str_eq(vrom_to_term(0, 0x20), " ");
    ck_assert_str_eq(vrom_to_term(0, 0x30), "0");
    ck_assert_str_eq(vrom_to_term(0, 0x39), "9");
    ck_assert_str_eq(vrom_to_term(0, 0x5A), "\e(0`\e(B");
    ck_assert_str_eq(vrom_to_term(0, 0x5E), "\e(0{\e(B");
    ck_assert_str_eq(vrom_to_term(0, 0x60), " ");
    ck_assert_str_eq(vrom_to_term(0, 0x7A), "\e(0j\e(B");

    // Quadrant 1: PET lowercase / business
    ck_assert_str_eq(vrom_to_term(1, 0x01), "a");
    ck_assert_str_eq(vrom_to_term(1, 0x1A), "z");
    ck_assert_str_eq(vrom_to_term(1, 0x20), " ");
    ck_assert_str_eq(vrom_to_term(1, 0x30), "0");
    ck_assert_str_eq(vrom_to_term(1, 0x39), "9");
    ck_assert_str_eq(vrom_to_term(1, 0x41), "A");
    ck_assert_str_eq(vrom_to_term(1, 0x5A), "Z");
    ck_assert_str_eq(vrom_to_term(1, 0x7A), "v");

    // Quadrant 2: SuperPET ASCII
    ck_assert_str_eq(vrom_to_term(2, 0x01), "\e(0x\e(B");
    ck_assert_str_eq(vrom_to_term(2, 0x1F), "u");
    ck_assert_str_eq(vrom_to_term(2, 0x41), "A");
    ck_assert_str_eq(vrom_to_term(2, 0x61), "a");
    ck_assert_str_eq(vrom_to_term(2, 0x7B), "{");
    ck_assert_str_eq(vrom_to_term(2, 0x7E), "~");

    // Quadrant 3: SuperPET APL
    ck_assert_str_eq(vrom_to_term(3, 0x24), "\e(0y\e(B");
    ck_assert_str_eq(vrom_to_term(3, 0x2A), "\e(0|\e(B");
    ck_assert_str_eq(vrom_to_term(3, 0x4A), "\e(0f\e(B");
    ck_assert_str_eq(vrom_to_term(3, 0x5E), "\e(0z\e(B");
    ck_assert_str_eq(vrom_to_term(3, 0x5F), "-");
    ck_assert_str_eq(vrom_to_term(3, 0x60), "\e(0`\e(B");
    ck_assert_str_eq(vrom_to_term(3, 0x61), "A");
    ck_assert_str_eq(vrom_to_term(3, 0x7A), "Z");
    ck_assert_str_eq(vrom_to_term(3, 0x7C), "\e(0u\e(B");
} END_TEST

// Test VROM to terminal masks high bit (reverse video)
START_TEST(test_vrom_to_term_high_bit_mask) {
    // High bit should be masked - same output regardless of bit 7
    for (unsigned int q = 0; q < VROM_QUADRANT_COUNT; q++) {
        ck_assert_str_eq(vrom_to_term(q, 0x20), vrom_to_term(q, 0xA0));
        ck_assert_str_eq(vrom_to_term(q, 0x41), vrom_to_term(q, 0xC1));
        ck_assert_str_eq(vrom_to_term(q, 0x01), vrom_to_term(q, 0x81));
    }
} END_TEST

// Test VROM to terminal for line drawing characters (use escape sequences)
START_TEST(test_vrom_to_term_line_drawing) {
    // 0x40 is horizontal line in quadrants 0 and 1 - uses VT102 DEC Special Graphics mode
    const char* hl = vrom_to_term(1, 0x40);
    ck_assert_ptr_nonnull(strstr(hl, "\e(0"));  // Enters line drawing mode
    ck_assert_ptr_nonnull(strstr(hl, "\e(B"));  // Exits line drawing mode

    // 0x5D is vertical line in quadrants 0 and 1
    const char* vl = vrom_to_term(1, 0x5D);
    ck_assert_ptr_nonnull(strstr(vl, "\e(0"));

    // 0x70 is top-left corner in quadrants 0 and 1
    const char* tl = vrom_to_term(1, 0x70);
    ck_assert_ptr_nonnull(strstr(tl, "\e(0"));

    // 0x02 is horizontal line in quadrants 2 and 3
    const char* sp_hl = vrom_to_term(2, 0x02);
    ck_assert_ptr_nonnull(strstr(sp_hl, "\e(0"));
    ck_assert_ptr_nonnull(strstr(sp_hl, "\e(B"));
} END_TEST

// Test roundtrip for common ASCII characters (lowercase PET charset = quadrant 1)
START_TEST(test_roundtrip_ascii) {
    // For simple printable ASCII, converting to VROM then to term should give recognizable output
    const char* term_space = vrom_to_term(1, ascii_to_vrom(' '));
    ck_assert_str_eq(term_space, " ");

    const char* term_A = vrom_to_term(1, ascii_to_vrom('A'));
    ck_assert_str_eq(term_A, "A");

    const char* term_0 = vrom_to_term(1, ascii_to_vrom('0'));
    ck_assert_str_eq(term_0, "0");

    const char* term_a = vrom_to_term(1, ascii_to_vrom('a'));
    ck_assert_str_eq(term_a, "a");

    const char* term_us = vrom_to_term(1, ascii_to_vrom('_'));
    ck_assert_str_eq(term_us, "_");
} END_TEST

Suite* char_encoding_suite(void) {
    Suite* s = suite_create("CharEncoding");

    TCase* ascii_tests = tcase_create("ascii_to_vrom");
    tcase_add_test(ascii_tests, test_ascii_to_vrom);
    suite_add_tcase(s, ascii_tests);

    TCase* vrom_tests = tcase_create("vrom_to_term");
    tcase_add_test(vrom_tests, test_vrom_to_term_not_null);
    tcase_add_test(vrom_tests, test_vrom_to_term_standard_chars);
    tcase_add_test(vrom_tests, test_vrom_to_term_high_bit_mask);
    tcase_add_test(vrom_tests, test_vrom_to_term_line_drawing);
    suite_add_tcase(s, vrom_tests);

    TCase* roundtrip_tests = tcase_create("roundtrip");
    tcase_add_test(roundtrip_tests, test_roundtrip_ascii);
    suite_add_tcase(s, roundtrip_tests);

    return s;
}
