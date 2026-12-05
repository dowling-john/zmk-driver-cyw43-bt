/*
 * Copyright (c) 2026 The ZMK Contributors
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * Entropy from the RP2040 ring oscillator's RANDOMBIT, the same source pico-sdk
 * uses to seed mbedtls. Zephyr 4.1 has no RP2040 entropy driver, and without one
 * the Bluetooth host's crypto falls back to the insecure timer based generator.
 *
 * Successive samples are spaced out so the ROSC (~6.5 MHz) has moved on, and a
 * von Neumann extractor removes bias. Consumers (mbedtls' DRBG) condition it further.
 */

#define DT_DRV_COMPAT zmk_rp2040_rosc_entropy

#include <zephyr/device.h>
#include <zephyr/drivers/entropy.h>
#include <zephyr/kernel.h>

#include <hardware/structs/rosc.h>

/* sys_clk cycles between samples, a few ROSC periods at 125 MHz */
#define SAMPLE_SPACING_CYCLES 64

static inline uint32_t rosc_sample(void) {
    for (volatile int i = 0; i < SAMPLE_SPACING_CYCLES / 4; i++) {
    }
    return rosc_hw->randombit & 1;
}

static uint8_t rosc_byte(void) {
    uint8_t byte = 0;

    for (int bit = 0; bit < 8;) {
        uint32_t a = rosc_sample();
        uint32_t b = rosc_sample();

        if (a != b) {
            byte = (byte << 1) | a;
            bit++;
        }
    }

    return byte;
}

static int entropy_rosc_get_entropy(const struct device *dev, uint8_t *buf, uint16_t len) {
    for (uint16_t i = 0; i < len; i++) {
        buf[i] = rosc_byte();
    }
    return 0;
}

static int entropy_rosc_get_entropy_isr(const struct device *dev, uint8_t *buf, uint16_t len,
                                        uint32_t flags) {
    ARG_UNUSED(flags);

    /* Never blocks, so the busy and non-busy wait variants are the same */
    entropy_rosc_get_entropy(dev, buf, len);
    return len;
}

static DEVICE_API(entropy, entropy_rosc_api) = {
    .get_entropy = entropy_rosc_get_entropy,
    .get_entropy_isr = entropy_rosc_get_entropy_isr,
};

DEVICE_DT_INST_DEFINE(0, NULL, NULL, NULL, NULL, PRE_KERNEL_1, CONFIG_ENTROPY_INIT_PRIORITY,
                      &entropy_rosc_api);
