/*
 * Copyright (c) 2026 The ZMK Contributors
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * Test stand-in for cyw43-driver's cyw43.h, declaring only what hci_cyw43.c
 * uses. The test fakes these with FFF.
 */

#pragma once

#include <stddef.h>
#include <stdint.h>

int cyw43_bluetooth_hci_init(void);
int cyw43_bluetooth_hci_read(uint8_t *buf, uint32_t max_size, uint32_t *len);
int cyw43_bluetooth_hci_write(uint8_t *buf, size_t len);
void cyw43_bluetooth_hci_process(void);

void cyw43_thread_enter(void);
void cyw43_thread_exit(void);
void cyw43_hal_get_mac(int idx, uint8_t *buf);
