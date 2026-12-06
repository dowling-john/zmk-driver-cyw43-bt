# Copyright (c) 2026 The ZMK Contributors
# SPDX-License-Identifier: Apache-2.0

cmake_minimum_required(VERSION 3.20.0)

set(MODULE_ROOT ${CMAKE_CURRENT_SOURCE_DIR}/../../../..)

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(test_cyw43_bus)

# The real cyw43-driver headers, as fetched by test-config/west.yml
set(CYW43_DRIVER_DIR ${WEST_TOPDIR}/modules/lib/cyw43-driver CACHE PATH
    "Path to the georgerobotics cyw43-driver sources")

target_include_directories(app PRIVATE ${MODULE_ROOT}/drivers/cyw43 ${CYW43_DRIVER_DIR}/src)
target_sources(app PRIVATE src/main.c ${MODULE_ROOT}/drivers/cyw43/cyw43_bus_pio_spi.c)
