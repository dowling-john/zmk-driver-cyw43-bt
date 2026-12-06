/*
 * Copyright (c) 2026 The ZMK Contributors
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * Unit tests for src/settings_recover.c, with the settings and flash map calls
 * faked so every failure can be tried. ../nvs runs it against real NVS.
 */

#include <zephyr/fff.h>
#include <zephyr/settings/settings.h>
#include <zephyr/storage/flash_map.h>
#include <zephyr/ztest.h>

DEFINE_FFF_GLOBALS;

FAKE_VALUE_FUNC(int, settings_subsys_init);
FAKE_VALUE_FUNC(int, flash_area_open, uint8_t, const struct flash_area **);
FAKE_VALUE_FUNC(int, flash_area_erase, const struct flash_area *, off_t, size_t);
FAKE_VOID_FUNC(flash_area_close, const struct flash_area *);

/* settings_recover() is static, so build the file under test into this one */
#include "settings_recover.c"

static const struct flash_area settings_area = {.fa_size = 0x4000};

static int open_settings_area(uint8_t id, const struct flash_area **fa) {
    *fa = &settings_area;
    return 0;
}

static void before(void *fixture) {
    ARG_UNUSED(fixture);

    RESET_FAKE(settings_subsys_init);
    RESET_FAKE(flash_area_open);
    RESET_FAKE(flash_area_erase);
    RESET_FAKE(flash_area_close);
    FFF_RESET_HISTORY();

    flash_area_open_fake.custom_fake = open_settings_area;
}

ZTEST_SUITE(settings_recover, NULL, NULL, before, NULL, NULL);

ZTEST(settings_recover, test_mountable_storage_left_alone) {
    zassert_ok(settings_recover());

    zassert_equal(settings_subsys_init_fake.call_count, 1);
    zassert_equal(flash_area_erase_fake.call_count, 0);
}

ZTEST(settings_recover, test_unmountable_storage_erased_and_remounted) {
    int init_results[] = {-EDEADLK, 0};

    SET_RETURN_SEQ(settings_subsys_init, init_results, ARRAY_SIZE(init_results));

    zassert_ok(settings_recover());

    zassert_equal(flash_area_open_fake.arg0_val, SETTINGS_PARTITION);
    zassert_equal(flash_area_erase_fake.call_count, 1);
    zassert_equal_ptr(flash_area_erase_fake.arg0_val, &settings_area);
    zassert_equal(flash_area_erase_fake.arg1_val, 0, "should erase from the start");
    zassert_equal(flash_area_erase_fake.arg2_val, settings_area.fa_size,
                  "should erase the whole partition");
    zassert_equal(flash_area_close_fake.call_count, 1);
    zassert_equal(settings_subsys_init_fake.call_count, 2);

    /* Erased before the second mount */
    zassert_equal(fff.call_history[2], (void *)flash_area_erase);
    zassert_equal(fff.call_history[4], (void *)settings_subsys_init);
}

/* Failures are only logged: the board should still boot */

ZTEST(settings_recover, test_partition_open_failure_does_not_stop_boot) {
    settings_subsys_init_fake.return_val = -EDEADLK;
    flash_area_open_fake.custom_fake = NULL;
    flash_area_open_fake.return_val = -ENOENT;

    zassert_ok(settings_recover());

    zassert_equal(flash_area_erase_fake.call_count, 0);
    zassert_equal(settings_subsys_init_fake.call_count, 1);
}

ZTEST(settings_recover, test_erase_failure_does_not_stop_boot) {
    settings_subsys_init_fake.return_val = -EDEADLK;
    flash_area_erase_fake.return_val = -EIO;

    zassert_ok(settings_recover());

    zassert_equal(flash_area_close_fake.call_count, 1, "partition left open");
    zassert_equal(settings_subsys_init_fake.call_count, 1, "no point mounting again");
}

ZTEST(settings_recover, test_still_unmountable_does_not_stop_boot) {
    settings_subsys_init_fake.return_val = -EDEADLK;

    zassert_ok(settings_recover());

    zassert_equal(flash_area_erase_fake.call_count, 1);
    zassert_equal(settings_subsys_init_fake.call_count, 2);
}
