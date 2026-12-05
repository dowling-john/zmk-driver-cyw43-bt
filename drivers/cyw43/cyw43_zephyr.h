/*
 * Copyright (c) 2026 The ZMK Contributors
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include <stdbool.h>

#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/spi.h>

#define CYW43_GSPI_NODE DT_INST(0, infineon_cyw43_gspi)

extern const struct spi_dt_spec cyw43_gspi_bus;
extern const struct gpio_dt_spec cyw43_gspi_wl_on;
extern const struct gpio_dt_spec cyw43_gspi_host_wake;

/**
 * Hand the shared data/interrupt pin to the PIO for a bus transfer, masking the
 * host wake interrupt while doing so.
 *
 * @return Whether the host wake interrupt was enabled, to pass to cyw43_gspi_pin_release().
 */
bool cyw43_gspi_pin_acquire(void);

/** Hand the shared pin back to the GPIO block, re-enabling the interrupt if it was enabled. */
void cyw43_gspi_pin_release(bool irq_was_enabled);

/** Drive the shared pin as a plain GPIO output, used to select gSPI mode at power up. */
void cyw43_gspi_pin_to_gpio(void);
