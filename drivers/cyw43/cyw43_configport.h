/*
 * Copyright (c) 2022 Raspberry Pi (Trading) Ltd.
 * Copyright (c) 2023 Beechwoods Software, Inc.
 * Copyright (c) 2026 The ZMK Contributors
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

/* Port configuration for the georgerobotics cyw43-driver, included by its cyw43_config.h */

#ifndef ZMK_CYW43_CONFIGPORT_H
#define ZMK_CYW43_CONFIGPORT_H

#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include <zephyr/kernel.h>
#include <zephyr/sys/printk.h>
#include <zephyr/sys/util.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The driver uses the two argument form */
#undef static_assert
#define static_assert(expr, msg...) BUILD_ASSERT((expr), "" msg)

#define CYW43_USE_SPI 1
#define CYW43_SPI_PIO 1
#define CYW43_LWIP 0
#define CYW43_NETUTILS 0
#define CYW43_USE_OTP_MAC 1
#define CYW43_USE_STATS 0
#define CYW43_GPIO 0
#define CYW43_LOGIC_DEBUG 0
#define CYW43_HAL_MAC_WLAN0 0

#if defined(CONFIG_CYW43_GSPI_BT)
#define CYW43_ENABLE_BLUETOOTH 1
#define CYW43_CHIPSET_FIRMWARE_INCLUDE_FILE "wb43439A0_7_95_49_00_combined.h"
#else
#define CYW43_ENABLE_BLUETOOTH 0
#define CYW43_CHIPSET_FIRMWARE_INCLUDE_FILE "w43439A0_7_95_49_00_combined.h"
#endif
#define CYW43_WIFI_NVRAM_INCLUDE_FILE "wifi_nvram_43439.h"

#define CYW43_PRINTF(...) printk(__VA_ARGS__)
#if defined(CONFIG_CYW43_GSPI_LOG_LEVEL_DBG)
#define CYW43_DEBUG(...) printk(__VA_ARGS__)
#define CYW43_INFO(...) printk(__VA_ARGS__)
#else
#define CYW43_DEBUG(...) ((void)0)
#define CYW43_INFO(...) ((void)0)
#endif

#define CYW43_ARRAY_SIZE(a) ARRAY_SIZE(a)

/* The driver negates these when returning them */
#define CYW43_EPERM EPERM
#define CYW43_EIO EIO
#define CYW43_EINVAL EINVAL
#define CYW43_ETIMEDOUT ETIMEDOUT

#define cyw43_malloc k_malloc
#define cyw43_free k_free

/* pico-sdk's panic(), used by the cybt shared bus code; provided by Zephyr's RP2040 SoC support */
void panic(const char *fmt, ...) __attribute__((noreturn));

/* Locking and scheduling, see cyw43_zephyr.c */

void cyw43_thread_enter(void);
void cyw43_thread_exit(void);
void cyw43_post_poll_hook(void);
void cyw43_schedule_internal_poll_dispatch(void (*func)(void));
void cyw43_await_background_or_timeout_us(uint32_t timeout_us);
void cyw43_delay_ms(uint32_t ms);
void cyw43_delay_us(uint32_t us);

#define CYW43_THREAD_ENTER cyw43_thread_enter();
#define CYW43_THREAD_EXIT cyw43_thread_exit();
#define CYW43_THREAD_LOCK_CHECK
#define CYW43_EVENT_POLL_HOOK k_yield();
#define CYW43_POST_POLL_HOOK cyw43_post_poll_hook();
#define CYW43_SDPCM_SEND_COMMON_WAIT cyw43_await_background_or_timeout_us(1000);
#define CYW43_DO_IOCTL_WAIT cyw43_await_background_or_timeout_us(1000);

/* Timing */

static inline uint32_t cyw43_hal_ticks_us(void) {
    /* Truncation keeps the value wrapping modulo 2^32, which the driver relies on */
    return (uint32_t)k_ticks_to_us_floor64(k_uptime_ticks());
}

static inline uint32_t cyw43_hal_ticks_ms(void) { return k_uptime_get_32(); }

/* Pins. The driver only touches WL_REG_ON and the host wake line, see cyw43_zephyr.c */

typedef uint32_t cyw43_hal_pin_obj_t;

extern const cyw43_hal_pin_obj_t cyw43_pin_wl_reg_on;
extern const cyw43_hal_pin_obj_t cyw43_pin_wl_host_wake;

#define CYW43_PIN_WL_REG_ON cyw43_pin_wl_reg_on
#define CYW43_PIN_WL_HOST_WAKE cyw43_pin_wl_host_wake

#define CYW43_HAL_PIN_MODE_INPUT 0
#define CYW43_HAL_PIN_MODE_OUTPUT 1
#define CYW43_HAL_PIN_PULL_NONE 0
#define CYW43_HAL_PIN_PULL_UP 1
#define CYW43_HAL_PIN_PULL_DOWN 2

void cyw43_hal_pin_config(cyw43_hal_pin_obj_t pin, uint32_t mode, uint32_t pull, uint32_t alt);
int cyw43_hal_pin_read(cyw43_hal_pin_obj_t pin);
void cyw43_hal_pin_low(cyw43_hal_pin_obj_t pin);
void cyw43_hal_pin_high(cyw43_hal_pin_obj_t pin);

void cyw43_hal_get_mac(int idx, uint8_t buf[6]);
void cyw43_hal_generate_laa_mac(int idx, uint8_t buf[6]);

#ifdef __cplusplus
}
#endif

#endif /* ZMK_CYW43_CONFIGPORT_H */
