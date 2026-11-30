// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#include "pch.h"
#include "keyscan_test.h"

#include "system/state.h"
#include "usb/keyscan.h"

START_TEST(test_keyscan_next_key_event) {
    uint8_t matrix[ECONOPET_KBD_COL_COUNT] = {
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00
    };

    for (int c = 0; c < ECONOPET_KBD_COL_COUNT; c++) {
        for (int r = 0; r < ECONOPET_KBD_ROW_COUNT; r++) {
            key_event_t expected = PET_KEY_EVENT(true, r, c);
            key_event_t actual = next_key_event(matrix);
            ck_assert_int_eq(actual, expected);
        }
    }

    ck_assert_int_eq(next_key_event(matrix), key_event_none);
    ck_assert_int_eq(next_key_event(matrix), key_event_none);

    memset(matrix, 0xFF, sizeof(matrix));
    
    for (int c = 0; c < ECONOPET_KBD_COL_COUNT; c++) {
        for (int r = 0; r < ECONOPET_KBD_ROW_COUNT; r++) {
            key_event_t expected = PET_KEY_EVENT(false, r, c);
            key_event_t actual = next_key_event(matrix);
            ck_assert_int_eq(actual, expected);
        }
    }

    ck_assert_int_eq(next_key_event(matrix), key_event_none);
    ck_assert_int_eq(next_key_event(matrix), key_event_none);
}

void press_key(uint8_t matrix[ECONOPET_KBD_COL_COUNT], key_event_t key) {
    unsigned int row = PET_KEY_ROW(key);
    unsigned int col = PET_KEY_COL(key);

    ck_assert_uint_lt(row, ECONOPET_KBD_ROW_COUNT);
    ck_assert_uint_lt(col, ECONOPET_KBD_COL_COUNT);

    matrix[col] &= ~(1 << row);
}

void release_key(uint8_t matrix[ECONOPET_KBD_COL_COUNT], key_event_t key) {
    unsigned int row = PET_KEY_ROW(key);
    unsigned int col = PET_KEY_COL(key);

    ck_assert_uint_lt(row, ECONOPET_KBD_ROW_COUNT);
    ck_assert_uint_lt(col, ECONOPET_KBD_COL_COUNT);

    matrix[col] |= (1 << row);
}

/** Both physical layouts must navigate regardless of the configured model. */
START_TEST(test_keyscan_navigation) {
    const pet_keyboard_model_t saved_model = system_state.pet_keyboard_model;
    uint8_t matrix[ECONOPET_KBD_COL_COUNT];
    static const pet_keyboard_model_t models[] = {
        pet_keyboard_model_graphics,
        pet_keyboard_model_business,
    };
    static const struct {
        key_event_t key;
        tui_action_t unshifted;
        tui_action_t shifted;
    } cases[] = {
        {PET_KEY_DOWN_N, tui_action_down, tui_action_up},
        {PET_KEY_RIGHT_N, tui_action_page_down, tui_action_page_up},
        {PET_KEY_RETURN_N, tui_action_activate, tui_action_activate},
        {PET_KEY_DELETE_N, tui_action_back, tui_action_back},
        {PET_KEY_DOWN_B, tui_action_down, tui_action_up},
        {PET_KEY_RIGHT_B, tui_action_page_down, tui_action_page_up},
        {PET_KEY_RETURN_B, tui_action_activate, tui_action_activate},
        {PET_KEY_DELETE_B, tui_action_back, tui_action_back},
        {PET_KEY_RUNSTOP_N, tui_action_back, tui_action_back},
    };
    const key_event_t modifiers[] = {
        key_event_none,
        PET_KEY_LSHIFT_N,
        PET_KEY_RSHIFT_N,
        PET_KEY_LSHIFT_B,
        PET_KEY_RSHIFT_B,
    };

    memset(matrix, 0xff, sizeof(matrix));
    keyscan_reset(matrix);
    for (size_t i = 0; i < count_of(models); ++i) {
        system_state.pet_keyboard_model = models[i];
        for (size_t j = 0; j < count_of(modifiers); ++j) {
            const key_event_t modifier = modifiers[j];
            const bool shifted = modifier != key_event_none;
            if (shifted) {
                press_key(matrix, modifier);
            }
            ck_assert_int_eq(keyscan_navigation(matrix), tui_action_none);
            for (size_t k = 0; k < count_of(cases); ++k) {
                press_key(matrix, cases[k].key);
                ck_assert_int_eq(keyscan_navigation(matrix), shifted ? cases[k].shifted : cases[k].unshifted);
                ck_assert_int_eq(keyscan_navigation(matrix), tui_action_none);
                release_key(matrix, cases[k].key);
                ck_assert_int_eq(keyscan_navigation(matrix), tui_action_none);
            }
            if (shifted) {
                release_key(matrix, modifier);
                ck_assert_int_eq(keyscan_navigation(matrix), tui_action_none);
            }
        }
    }
    keyscan_reset(matrix);
    system_state.pet_keyboard_model = saved_model;
}

Suite *keyscan_suite(void) {
    Suite *s;
    TCase *tc_core;

    s = suite_create("keyscan");
    tc_core = tcase_create("Core");

    tcase_add_test(tc_core, test_keyscan_next_key_event);
    tcase_add_test(tc_core, test_keyscan_navigation);
    suite_add_tcase(s, tc_core);

    return s;
}
