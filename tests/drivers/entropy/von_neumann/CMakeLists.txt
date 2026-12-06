# Copyright (c) 2026 The ZMK Contributors
# SPDX-License-Identifier: Apache-2.0

cmake_minimum_required(VERSION 3.20.0)

set(MODULE_ROOT ${CMAKE_CURRENT_SOURCE_DIR}/../../../..)

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(test_von_neumann)

target_include_directories(app PRIVATE ${MODULE_ROOT}/drivers/entropy)
target_sources(app PRIVATE src/main.c ${MODULE_ROOT}/drivers/entropy/von_neumann.c)
