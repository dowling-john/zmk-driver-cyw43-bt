# Copyright (c) 2026 The ZMK Contributors
# SPDX-License-Identifier: Apache-2.0

cmake_minimum_required(VERSION 3.20.0)

set(MODULE_ROOT ${CMAKE_CURRENT_SOURCE_DIR}/../../../..)
list(APPEND DTS_ROOT ${MODULE_ROOT})

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(test_hci_cyw43)

set(DRIVER ${MODULE_ROOT}/drivers/cyw43/hci_cyw43.c)

# include/cyw43.h stands in for cyw43-driver's header, so the driver is built
# against the fakes in src/main.c instead of the real chip driver
target_include_directories(app PRIVATE include)
target_sources(app PRIVATE src/main.c ${DRIVER})

# setup() sends its command with bt_hci_cmd_send_sync(), which needs a running
# host. Point the driver at a fake instead.
set_source_files_properties(${DRIVER} PROPERTIES
  COMPILE_DEFINITIONS bt_hci_cmd_send_sync=fake_bt_hci_cmd_send_sync)
