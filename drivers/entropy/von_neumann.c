/*
 * Copyright (c) 2026 The ZMK Contributors
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <errno.h>

#include "von_neumann.h"

int von_neumann_fill(uint8_t *buf, size_t len, uint32_t (*sample_bit)(void)) {
    for (size_t i = 0; i < len; i++) {
        uint8_t byte = 0;
        int discards = 0;

        for (int bit = 0; bit < 8;) {
            uint32_t a = sample_bit() & 1;
            uint32_t b = sample_bit() & 1;

            if (a == b) {
                if (++discards == VON_NEUMANN_MAX_DISCARDS) {
                    return -EIO;
                }
                continue;
            }

            byte = (byte << 1) | a;
            bit++;
            discards = 0;
        }

        buf[i] = byte;
    }

    return 0;
}
