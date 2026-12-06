/*
 * Copyright (c) 2026 The ZMK Contributors
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include <stddef.h>
#include <stdint.h>

/*
 * Equal pairs in a row after which the source is taken to be stuck. A fair
 * source does this with a chance of 2^-256, and even one giving 1 nine times
 * out of ten only about once in 10^22 tries.
 */
#define VON_NEUMANN_MAX_DISCARDS 256

/**
 * Fill a buffer with unbiased bits using a von Neumann extractor: raw bits are
 * taken in pairs, the first bit of an unequal pair is kept and equal pairs are
 * dropped. The first bit kept becomes the most significant bit of each byte.
 *
 * @param buf Buffer to fill.
 * @param len Number of bytes to fill.
 * @param sample_bit Returns the next raw bit in bit 0.
 *
 * @retval 0 Success.
 * @retval -EIO The source gave VON_NEUMANN_MAX_DISCARDS equal pairs in a row.
 */
int von_neumann_fill(uint8_t *buf, size_t len, uint32_t (*sample_bit)(void));
