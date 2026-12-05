# Copyright (c) 2026 The ZMK Contributors
# SPDX-License-Identifier: Apache-2.0

add_subdirectory(drivers)

if(CONFIG_RPI_PICO_W_SETTINGS_RECOVER)
  zephyr_library_named(rpi_pico_w_settings_recover)
  zephyr_library_sources(src/settings_recover.c)
endif()
