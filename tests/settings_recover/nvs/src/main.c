/*
 * Copyright (c) 2026 The ZMK Contributors
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * Boots with the settings partition full of data that isn't NVS, like a Pico W
 * that ran MicroPython before, and checks that src/settings_recover.c leaves
 * working settings storage behind. Uses the real NVS and settings code on the
 * simulated flash.
 */

#include <string.h>

#include <zephyr/init.h>
#include <zephyr/settings/settings.h>
#include <zephyr/storage/flash_map.h>
#include <zephyr/ztest.h>

#define SETTINGS_PARTITION FIXED_PARTITION_ID(storage_partition)

#define GARBAGE 0x5a

/* Runs during boot, after the flash driver and just before settings_recover */
#define FILL_PRIORITY 64

BUILD_ASSERT(FILL_PRIORITY > CONFIG_FLASH_INIT_PRIORITY);
BUILD_ASSERT(FILL_PRIORITY < CONFIG_RPI_PICO_W_SETTINGS_RECOVER_INIT_PRIORITY);

static int fill_with_garbage(void) {
    static const uint8_t block[256] = {[0 ... 255] = GARBAGE};
    const struct flash_area *fa;

    __ASSERT_NO_MSG(flash_area_open(SETTINGS_PARTITION, &fa) == 0);
    __ASSERT_NO_MSG(flash_area_erase(fa, 0, fa->fa_size) == 0);
    for (off_t off = 0; off < fa->fa_size; off += sizeof(block)) {
        __ASSERT_NO_MSG(flash_area_write(fa, off, block, sizeof(block)) == 0);
    }
    flash_area_close(fa);

    return 0;
}

SYS_INIT(fill_with_garbage, POST_KERNEL, FILL_PRIORITY);

static uint32_t loaded_value;

static int test_set(const char *name, size_t len, settings_read_cb read_cb, void *cb_arg) {
    if (strcmp(name, "value") == 0 && len == sizeof(loaded_value)) {
        return read_cb(cb_arg, &loaded_value, sizeof(loaded_value)) < 0 ? -EIO : 0;
    }
    return -ENOENT;
}

SETTINGS_STATIC_HANDLER_DEFINE(test, "test", NULL, test_set, NULL, NULL);

ZTEST_SUITE(settings_recover_nvs, NULL, NULL, NULL, NULL, NULL);

ZTEST(settings_recover_nvs, test_garbage_erased) {
    const struct flash_area *fa;
    uint8_t byte;

    /* Mid partition, away from anything NVS writes when it starts up */
    zassert_ok(flash_area_open(SETTINGS_PARTITION, &fa));
    zassert_ok(flash_area_read(fa, fa->fa_size / 2 + 64, &byte, 1));
    flash_area_close(fa);

    zassert_not_equal(byte, GARBAGE, "settings partition wasn't erased");
}

ZTEST(settings_recover_nvs, test_settings_usable) {
    const uint32_t value = 0x12345678;

    zassert_ok(settings_save_one("test/value", &value, sizeof(value)));

    loaded_value = 0;
    zassert_ok(settings_load_subtree("test"));
    zassert_equal(loaded_value, value);
}
