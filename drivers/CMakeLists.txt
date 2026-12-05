# Copyright (c) 2026 The ZMK Contributors
# SPDX-License-Identifier: Apache-2.0

add_subdirectory_ifdef(CONFIG_CYW43_GSPI cyw43)
add_subdirectory_ifdef(CONFIG_ENTROPY_RP2040_ROSC entropy)
