/*
 * Copyright (c) 2026 The ZMK Contributors
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * Unit tests for the von Neumann extractor used by the RP2040 ring oscillator
 * entropy driver (drivers/entropy/von_neumann.c), fed from scripted bit sources.
 */

#include <errno.h>
#include <string.h>

#include <zephyr/sys/util.h>
#include <zephyr/ztest.h>

#include "von_neumann.h"

/* A source that plays back a fixed pattern of bits, over and over */

static const uint8_t *pattern;
static size_t pattern_len;
static size_t samples;

static uint32_t pattern_bit(void) { return pattern[samples++ % pattern_len]; }

static void use_pattern(const uint8_t *bits, size_t len) {
    pattern = bits;
    pattern_len = len;
    samples = 0;
}

static void before(void *fixture) {
    ARG_UNUSED(fixture);
    samples = 0;
}

ZTEST_SUITE(von_neumann, NULL, NULL, before, NULL, NULL);

ZTEST(von_neumann, test_unequal_pairs_keep_first_bit) {
    static const uint8_t ones[] = {1, 0};
    static const uint8_t zeros[] = {0, 1};
    uint8_t out[2];

    use_pattern(ones, ARRAY_SIZE(ones));
    zassert_ok(von_neumann_fill(out, sizeof(out), pattern_bit));
    zassert_equal(out[0], 0xff);
    zassert_equal(out[1], 0xff);

    use_pattern(zeros, ARRAY_SIZE(zeros));
    zassert_ok(von_neumann_fill(out, sizeof(out), pattern_bit));
    zassert_equal(out[0], 0x00);
    zassert_equal(out[1], 0x00);
}

ZTEST(von_neumann, test_bit_order_and_discarded_pairs) {
    /* Pairs 10 11 01 00 10 10 01 11 01 01 01 keep 1 0 1 1 0 0 0 0 */
    static const uint8_t bits[] = {1, 0, 1, 1, 0, 1, 0, 0, 1, 0, 1,
                                   0, 0, 1, 1, 1, 0, 1, 0, 1, 0, 1};
    uint8_t out;

    use_pattern(bits, ARRAY_SIZE(bits));
    zassert_ok(von_neumann_fill(&out, 1, pattern_bit));

    /* First kept bit is the most significant */
    zassert_equal(out, 0xb0, "got 0x%02x", out);
    zassert_equal(samples, 22, "should stop as soon as the byte is complete");
}

ZTEST(von_neumann, test_only_bit_0_of_samples_used) {
    /* Bit 0 gives the pair 0 1, so a 0 is kept; the other bits must not leak in */
    static const uint8_t bits[] = {0x02, 0x03};
    uint8_t out;

    use_pattern(bits, ARRAY_SIZE(bits));
    zassert_ok(von_neumann_fill(&out, 1, pattern_bit));
    zassert_equal(out, 0x00, "got 0x%02x", out);
}

ZTEST(von_neumann, test_zero_length_takes_no_samples) {
    static const uint8_t bits[] = {1, 0};

    use_pattern(bits, ARRAY_SIZE(bits));
    zassert_ok(von_neumann_fill(NULL, 0, pattern_bit));
    zassert_equal(samples, 0);
}

ZTEST(von_neumann, test_stuck_source_fails_instead_of_hanging) {
    static const uint8_t stuck_low[] = {0};
    static const uint8_t stuck_high[] = {1};
    uint8_t out[4];

    use_pattern(stuck_low, ARRAY_SIZE(stuck_low));
    zassert_equal(von_neumann_fill(out, sizeof(out), pattern_bit), -EIO);
    zassert_equal(samples, 2 * VON_NEUMANN_MAX_DISCARDS);

    use_pattern(stuck_high, ARRAY_SIZE(stuck_high));
    zassert_equal(von_neumann_fill(out, sizeof(out), pattern_bit), -EIO);
    zassert_equal(samples, 2 * VON_NEUMANN_MAX_DISCARDS);
}

ZTEST(von_neumann, test_source_stuck_partway_fails) {
    static uint8_t bits[16 + 2 * VON_NEUMANN_MAX_DISCARDS];
    uint8_t out[4];

    /* One good byte, then stuck */
    for (size_t i = 0; i < 16; i++) {
        bits[i] = i % 2;
    }
    memset(&bits[16], 1, 2 * VON_NEUMANN_MAX_DISCARDS);

    use_pattern(bits, ARRAY_SIZE(bits));
    zassert_equal(von_neumann_fill(out, sizeof(out), pattern_bit), -EIO);
}

ZTEST(von_neumann, test_long_run_of_equal_pairs_under_limit_tolerated) {
    /* One equal pair short of the limit before every kept bit */
    static uint8_t bits[2 * VON_NEUMANN_MAX_DISCARDS];
    uint8_t out[2];

    memset(bits, 1, sizeof(bits));
    bits[sizeof(bits) - 1] = 0;

    use_pattern(bits, ARRAY_SIZE(bits));
    zassert_ok(von_neumann_fill(out, sizeof(out), pattern_bit));
    zassert_equal(out[0], 0xff);
    zassert_equal(out[1], 0xff);
}

/* Independent bits that are 1 about 80% of the time, from a fixed seed */

static uint32_t lcg_state;

static uint32_t biased_bit(void) {
    lcg_state = lcg_state * 1664525u + 1013904223u;
    return (lcg_state >> 16) % 100 < 80;
}

ZTEST(von_neumann, test_removes_bias) {
    static uint8_t out[4096];
    size_t ones = 0;

    lcg_state = 12345;
    zassert_ok(von_neumann_fill(out, sizeof(out), biased_bit));

    for (size_t i = 0; i < sizeof(out); i++) {
        ones += __builtin_popcount(out[i]);
    }

    /* 32768 fair bits have a standard deviation of about 90 ones */
    size_t bits = 8 * sizeof(out);

    zassert_within(ones, bits / 2, 500, "%zu ones in %zu bits", ones, bits);
}
