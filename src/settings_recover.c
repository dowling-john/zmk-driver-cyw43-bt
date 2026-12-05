/*
 * Copyright (c) 2026 The ZMK Contributors
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * A Pico W that ran other firmware before (MicroPython, a pico-sdk app) can have
 * anything in the flash that ZMK uses for settings. NVS then refuses to mount it,
 * and bt_enable() gives up half way through, which crashes later on. Mount the
 * settings storage before anything else uses it, and erase it if that fails:
 * whatever is there isn't ZMK's settings, so nothing is lost.
 */

#include <zephyr/devicetree.h>
#include <zephyr/init.h>
#include <zephyr/logging/log.h>
#include <zephyr/settings/settings.h>
#include <zephyr/storage/flash_map.h>

LOG_MODULE_REGISTER(settings_recover, CONFIG_LOG_DEFAULT_LEVEL);

/* Must match settings_nvs.c */
#if DT_HAS_CHOSEN(zephyr_settings_partition)
#define SETTINGS_PARTITION DT_FIXED_PARTITION_ID(DT_CHOSEN(zephyr_settings_partition))
#else
#define SETTINGS_PARTITION FIXED_PARTITION_ID(storage_partition)
#endif

static int erase_settings_partition(void) {
    const struct flash_area *fa;
    int err = flash_area_open(SETTINGS_PARTITION, &fa);

    if (err) {
        return err;
    }

    err = flash_area_erase(fa, 0, fa->fa_size);
    flash_area_close(fa);

    return err;
}

static int settings_recover(void) {
    int err = settings_subsys_init();

    if (err == 0) {
        return 0;
    }

    LOG_WRN("Settings storage can't be mounted (%d), erasing it", err);

    err = erase_settings_partition();
    if (err) {
        LOG_ERR("Failed to erase settings storage (%d)", err);
        return 0;
    }

    err = settings_subsys_init();
    if (err) {
        LOG_ERR("Settings storage still can't be mounted after erasing (%d)", err);
    }

    /* Report problems in the log only: failing here would stop the rest of the boot */
    return 0;
}

/* After the flash driver and ZMK's settings reset, before Bluetooth starts up */
BUILD_ASSERT(CONFIG_RPI_PICO_W_SETTINGS_RECOVER_INIT_PRIORITY > CONFIG_FLASH_INIT_PRIORITY,
             "Settings recovery must run after the flash driver is initialized");

SYS_INIT(settings_recover, POST_KERNEL, CONFIG_RPI_PICO_W_SETTINGS_RECOVER_INIT_PRIORITY);
