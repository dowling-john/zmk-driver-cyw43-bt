# Copyright (c) 2026 The ZMK Contributors
# SPDX-License-Identifier: Apache-2.0

# Location of the georgerobotics cyw43-driver checkout, as fetched by this
# module's west.yml. Can be overridden with -DCYW43_DRIVER_DIR=...
set(CYW43_DRIVER_DIR ${WEST_TOPDIR}/modules/lib/cyw43-driver CACHE PATH
    "Path to the georgerobotics cyw43-driver sources")

if(NOT EXISTS ${CYW43_DRIVER_DIR}/src/cyw43_ll.c)
  message(FATAL_ERROR
    "cyw43-driver not found at ${CYW43_DRIVER_DIR}. Import zmk-driver-cyw43-bt's "
    "west.yml from your manifest and run 'west update', or set CYW43_DRIVER_DIR.")
endif()

set(CYBT_SHARED_BUS_DIR
    ${ZEPHYR_HAL_RPI_PICO_MODULE_DIR}/src/rp2_common/pico_cyw43_driver/cybt_shared_bus)

zephyr_library()

zephyr_library_include_directories(
  .
  ${CYW43_DRIVER_DIR}/src
  ${CYW43_DRIVER_DIR}/firmware
)

zephyr_library_sources(
  cyw43_zephyr.c
  cyw43_bus_pio_spi.c
  ${CYW43_DRIVER_DIR}/src/cyw43_ll.c
  ${CYW43_DRIVER_DIR}/src/cyw43_ctrl.c
)

zephyr_library_sources_ifdef(CONFIG_CYW43_GSPI_DEBUG_CRASH_RECORD cyw43_crash_record.c)

if(CONFIG_CYW43_GSPI_BT)
  zephyr_library_include_directories(${CYBT_SHARED_BUS_DIR})
  zephyr_library_sources(
    hci_cyw43.c
    ${CYBT_SHARED_BUS_DIR}/cybt_shared_bus.c
    ${CYBT_SHARED_BUS_DIR}/cybt_shared_bus_driver.c
  )
endif()

# The third party sources are not written against Zephyr's warning set (and
# assume uint32_t is a long in format strings, which it isn't with Zephyr).
set_source_files_properties(
  ${CYW43_DRIVER_DIR}/src/cyw43_ll.c
  ${CYW43_DRIVER_DIR}/src/cyw43_ctrl.c
  ${CYBT_SHARED_BUS_DIR}/cybt_shared_bus.c
  ${CYBT_SHARED_BUS_DIR}/cybt_shared_bus_driver.c
  PROPERTIES COMPILE_OPTIONS "-Wno-unused-variable;-Wno-unused-function;-Wno-format;-Wno-format-security"
)
