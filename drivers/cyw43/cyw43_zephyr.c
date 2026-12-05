/*
 * Copyright (c) 2023 Beechwoods Software, Inc.
 * Copyright (c) 2026 The ZMK Contributors
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * Zephyr port layer for the georgerobotics cyw43-driver: locking, timing, pin
 * access and the poll thread that services the chip's host wake interrupt.
 *
 * The scheduling mirrors pico-sdk's cyw43_driver.c: the host wake line raises a
 * level interrupt which is masked in the ISR and only unmasked again once
 * cyw43_poll() has run, and while the bus is awake the poll is re-run every
 * CONFIG_CYW43_GSPI_SLEEP_CHECK_MS so the driver can count down to bus sleep.
 */

#define DT_DRV_COMPAT infineon_cyw43_gspi

#include <string.h>

#include <zephyr/device.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/hwinfo.h>
#include <zephyr/drivers/pinctrl.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>

#include "cyw43.h"
#include "cyw43_zephyr.h"

LOG_MODULE_REGISTER(cyw43_gspi, CONFIG_CYW43_GSPI_LOG_LEVEL);

BUILD_ASSERT(DT_NUM_INST_STATUS_OKAY(DT_DRV_COMPAT) == 1,
             "Exactly one infineon,cyw43-gspi instance is supported");

#define PINCTRL_STATE_HOST_WAKE PINCTRL_STATE_PRIV_START

PINCTRL_DT_INST_DEFINE(0);
static const struct pinctrl_dev_config *pcfg = PINCTRL_DT_INST_DEV_CONFIG_GET(0);

const struct spi_dt_spec cyw43_gspi_bus =
    SPI_DT_SPEC_INST_GET(0, SPI_WORD_SET(8) | SPI_HALF_DUPLEX | SPI_TRANSFER_MSB, 0);
const struct gpio_dt_spec cyw43_gspi_wl_on = GPIO_DT_SPEC_INST_GET(0, wl_on_gpios);
const struct gpio_dt_spec cyw43_gspi_host_wake = GPIO_DT_SPEC_INST_GET(0, host_wake_gpios);

const cyw43_hal_pin_obj_t cyw43_pin_wl_reg_on = DT_INST_GPIO_PIN(0, wl_on_gpios);
const cyw43_hal_pin_obj_t cyw43_pin_wl_host_wake = DT_INST_GPIO_PIN(0, host_wake_gpios);

static K_MUTEX_DEFINE(cyw43_mutex);
static K_SEM_DEFINE(poll_sem, 0, 1);

static K_KERNEL_STACK_DEFINE(poll_thread_stack, CONFIG_CYW43_GSPI_THREAD_STACK_SIZE);
static struct k_thread poll_thread;

static struct gpio_callback host_wake_cb;
static bool host_wake_irq_enabled;

/* Host wake interrupt */

static void host_wake_irq_set(bool enable) {
    unsigned int key = irq_lock();

    host_wake_irq_enabled = enable;
    gpio_pin_interrupt_configure_dt(&cyw43_gspi_host_wake,
                                    enable ? GPIO_INT_LEVEL_HIGH : GPIO_INT_DISABLE);

    irq_unlock(key);
}

static void host_wake_isr(const struct device *port, struct gpio_callback *cb,
                          gpio_port_pins_t pins) {
    /* Level triggered, so keep it masked until the poll has serviced the chip */
    host_wake_irq_set(false);
    k_sem_give(&poll_sem);
}

bool cyw43_gspi_pin_acquire(void) {
    unsigned int key = irq_lock();
    bool was_enabled = host_wake_irq_enabled;

    if (was_enabled) {
        host_wake_irq_set(false);
    }
    irq_unlock(key);

    pinctrl_apply_state(pcfg, PINCTRL_STATE_DEFAULT);

    return was_enabled;
}

void cyw43_gspi_pin_release(bool irq_was_enabled) {
    pinctrl_apply_state(pcfg, PINCTRL_STATE_HOST_WAKE);

    if (irq_was_enabled) {
        host_wake_irq_set(true);
    }
}

void cyw43_gspi_pin_to_gpio(void) { pinctrl_apply_state(pcfg, PINCTRL_STATE_HOST_WAKE); }

/* Poll thread */

static void poll_thread_main(void *p1, void *p2, void *p3) {
    while (true) {
        k_sem_take(&poll_sem,
                   cyw43_sleep > 0 ? K_MSEC(CONFIG_CYW43_GSPI_SLEEP_CHECK_MS) : K_FOREVER);

        cyw43_thread_enter();
        if (cyw43_poll != NULL) {
            if (cyw43_sleep > 0) {
                cyw43_sleep--;
            }
            cyw43_poll();
        }
        cyw43_thread_exit();
    }
}

/* cyw43-driver port hooks */

void cyw43_thread_enter(void) { k_mutex_lock(&cyw43_mutex, K_FOREVER); }

void cyw43_thread_exit(void) { k_mutex_unlock(&cyw43_mutex); }

void cyw43_post_poll_hook(void) { host_wake_irq_set(true); }

void cyw43_schedule_internal_poll_dispatch(void (*func)(void)) {
    ARG_UNUSED(func);
    k_sem_give(&poll_sem);
}

void cyw43_await_background_or_timeout_us(uint32_t timeout_us) { k_sleep(K_USEC(timeout_us)); }

void cyw43_delay_ms(uint32_t ms) { k_msleep(ms); }

void cyw43_delay_us(uint32_t us) { k_busy_wait(us); }

static const struct gpio_dt_spec *pin_spec(cyw43_hal_pin_obj_t pin) {
    return pin == cyw43_pin_wl_reg_on ? &cyw43_gspi_wl_on : &cyw43_gspi_host_wake;
}

void cyw43_hal_pin_config(cyw43_hal_pin_obj_t pin, uint32_t mode, uint32_t pull, uint32_t alt) {
    gpio_flags_t flags = mode == CYW43_HAL_PIN_MODE_OUTPUT ? GPIO_OUTPUT : GPIO_INPUT;

    ARG_UNUSED(alt);

    if (pull == CYW43_HAL_PIN_PULL_UP) {
        flags |= GPIO_PULL_UP;
    } else if (pull == CYW43_HAL_PIN_PULL_DOWN) {
        flags |= GPIO_PULL_DOWN;
    }

    gpio_pin_configure_dt(pin_spec(pin), flags);
}

int cyw43_hal_pin_read(cyw43_hal_pin_obj_t pin) {
    return gpio_pin_get_raw(pin_spec(pin)->port, pin_spec(pin)->pin);
}

void cyw43_hal_pin_low(cyw43_hal_pin_obj_t pin) {
    gpio_pin_set_raw(pin_spec(pin)->port, pin_spec(pin)->pin, 0);
}

void cyw43_hal_pin_high(cyw43_hal_pin_obj_t pin) {
    gpio_pin_set_raw(pin_spec(pin)->port, pin_spec(pin)->pin, 1);
}

void cyw43_hal_get_mac(int idx, uint8_t buf[6]) {
    ARG_UNUSED(idx);
    /* Read from the chip's OTP into cyw43_state once the chip is up */
    memcpy(buf, cyw43_state.mac, 6);
}

void cyw43_hal_generate_laa_mac(int idx, uint8_t buf[6]) {
    uint8_t id[8] = {0};

    ARG_UNUSED(idx);
    LOG_WRN("No MAC in CYW43 OTP, generating one from the device id");

#if defined(CONFIG_HWINFO)
    hwinfo_get_device_id(id, sizeof(id));
#endif
    memcpy(buf, &id[2], 6);
    buf[0] &= (uint8_t)~0x1; /* unicast */
    buf[0] |= 0x2;           /* locally administered */
}

void cyw43_cb_tcpip_init(cyw43_t *self, int itf) {}

void cyw43_cb_tcpip_deinit(cyw43_t *self, int itf) {}

void cyw43_cb_tcpip_set_link_up(cyw43_t *self, int itf) {}

void cyw43_cb_tcpip_set_link_down(cyw43_t *self, int itf) {}

void cyw43_cb_process_ethernet(void *cb_data, int itf, size_t len, const uint8_t *buf) {}

/* Device */

static int cyw43_gspi_init(const struct device *dev) {
    int err;

    if (!spi_is_ready_dt(&cyw43_gspi_bus) || !gpio_is_ready_dt(&cyw43_gspi_wl_on) ||
        !gpio_is_ready_dt(&cyw43_gspi_host_wake)) {
        LOG_ERR("CYW43 bus or GPIOs not ready");
        return -ENODEV;
    }

    err = pinctrl_apply_state(pcfg, PINCTRL_STATE_HOST_WAKE);
    if (err) {
        return err;
    }

    /* Only sets up driver state and holds the chip in reset; the firmware is
     * loaded on first use, e.g. when the Bluetooth HCI driver is opened. */
    cyw43_init(&cyw43_state);

    gpio_init_callback(&host_wake_cb, host_wake_isr, BIT(cyw43_gspi_host_wake.pin));
    err = gpio_add_callback_dt(&cyw43_gspi_host_wake, &host_wake_cb);
    if (err) {
        return err;
    }

    k_thread_create(&poll_thread, poll_thread_stack, K_KERNEL_STACK_SIZEOF(poll_thread_stack),
                    poll_thread_main, NULL, NULL, NULL,
                    K_PRIO_COOP(CONFIG_CYW43_GSPI_THREAD_PRIORITY), 0, K_NO_WAIT);
    k_thread_name_set(&poll_thread, "cyw43_poll");

    return 0;
}

DEVICE_DT_INST_DEFINE(0, cyw43_gspi_init, NULL, NULL, NULL, POST_KERNEL,
                      CONFIG_CYW43_GSPI_INIT_PRIORITY, NULL);
