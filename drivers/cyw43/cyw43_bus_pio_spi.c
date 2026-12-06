/*
 * Copyright (c) 2020 Raspberry Pi (Trading) Ltd.
 * Copyright (c) 2023 Beechwoods Software, Inc.
 * Copyright (c) 2026 The ZMK Contributors
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

/*
 * gSPI bus access for cyw43-driver on top of Zephyr's RP2040 PIO SPI driver
 * running in 3-wire half duplex mode. Derived from pico-sdk's cyw43_bus_pio_spi.c.
 */

#include <string.h>

#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/spi.h>
#include <zephyr/logging/log.h>

#include "cyw43.h"
#include "cyw43_internal.h"
#include "cyw43_spi.h"
#include "cyw43_zephyr.h"

LOG_MODULE_DECLARE(cyw43_gspi, CONFIG_CYW43_GSPI_LOG_LEVEL);

#if CYW43_BUS_MAX_BLOCK_SIZE > 0x7f8
#error Block size is wrong for SPI
#endif

#define WL_REG_ON_OFF_MS 20
#define WL_REG_ON_POWER_UP_MS 250

static inline uint32_t swap16x2(uint32_t a) {
#if defined(CONFIG_ARM)
    __asm("rev16 %0, %0" : "+l"(a) : :);
    return a;
#else
    /* The same as rev16, for the unit tests on native_sim */
    return ((a & 0x00ff00ffu) << 8) | ((a >> 8) & 0x00ff00ffu);
#endif
}

static inline uint32_t make_cmd(bool write, bool inc, uint32_t fn, uint32_t addr, uint32_t sz) {
    return write << 31 | inc << 30 | fn << 28 | (addr & 0x1ffff) << 11 | sz;
}

int cyw43_spi_init(cyw43_int_t *self) {
    if (!spi_is_ready_dt(&cyw43_gspi_bus)) {
        LOG_ERR("PIO SPI bus not ready");
        return -ENODEV;
    }

    /* Nothing bus specific to keep, but the driver asserts this is set once */
    assert(!self->bus_data);
    self->bus_data = (void *)&cyw43_gspi_bus;

    return 0;
}

void cyw43_spi_deinit(cyw43_int_t *self) { self->bus_data = NULL; }

void cyw43_spi_gpio_setup(void) {
    gpio_pin_configure_dt(&cyw43_gspi_wl_on, GPIO_OUTPUT_INACTIVE);

    /* The data line must be held low while WL_REG_ON rises to select gSPI mode */
    cyw43_gspi_pin_to_gpio();
    gpio_pin_configure_dt(&cyw43_gspi_host_wake, GPIO_OUTPUT_INACTIVE);
}

void cyw43_spi_reset(void) {
    gpio_pin_set_dt(&cyw43_gspi_wl_on, 0);
    k_msleep(WL_REG_ON_OFF_MS);
    gpio_pin_set_dt(&cyw43_gspi_wl_on, 1);
    k_msleep(WL_REG_ON_POWER_UP_MS);

    /* From here on the line is the chip's data out and host wake interrupt */
    gpio_pin_configure_dt(&cyw43_gspi_host_wake, GPIO_INPUT);
}

int cyw43_spi_transfer(cyw43_int_t *self, const uint8_t *tx, size_t tx_length, uint8_t *rx,
                       size_t rx_length) {
    if (tx == NULL && rx == NULL) {
        return CYW43_FAIL_FAST_CHECK(-CYW43_EINVAL);
    }

    /* A read with no separate tx buffer sends the command from the start of rx */
    if (tx == NULL && tx_length > 0 && rx_length >= tx_length) {
        tx = rx;
    }

    /* Half duplex: rx_length counts the tx phase too, the reply lands after it */
    if (rx != NULL) {
        rx += tx_length;
    }
    rx_length = rx_length >= tx_length ? rx_length - tx_length : 0;

    const struct spi_buf tx_buf = {.buf = (uint8_t *)tx, .len = tx_length};
    const struct spi_buf_set tx_set = {.buffers = &tx_buf, .count = 1};
    const struct spi_buf rx_buf = {.buf = rx, .len = rx_length};
    const struct spi_buf_set rx_set = {.buffers = &rx_buf, .count = 1};

    bool irq_was_enabled = cyw43_gspi_pin_acquire();
    int err = spi_transceive_dt(&cyw43_gspi_bus, &tx_set, rx_length > 0 ? &rx_set : NULL);
    cyw43_gspi_pin_release(irq_was_enabled);

    if (err) {
        LOG_ERR("SPI transfer failed (%d)", err);
    }

    return err;
}

uint32_t read_reg_u32_swap(cyw43_int_t *self, uint32_t fn, uint32_t reg) {
    uint32_t buf[2] = {0};

    assert(fn != BACKPLANE_FUNCTION);
    buf[0] = swap16x2(make_cmd(false, true, fn, reg, 4));
    int ret = cyw43_spi_transfer(self, (uint8_t *)buf, 4, (uint8_t *)buf, 8);
    if (ret != 0) {
        return ret;
    }
    return swap16x2(buf[1]);
}

static inline uint32_t _cyw43_read_reg(cyw43_int_t *self, uint32_t fn, uint32_t reg,
                                       unsigned int size) {
    /* Padding plus max read size of 32 bits + another 4? */
    static_assert(CYW43_BACKPLANE_READ_PAD_LEN_BYTES % 4 == 0, "");
    int index = (CYW43_BACKPLANE_READ_PAD_LEN_BYTES / 4) + 1 + 1;
    uint32_t buf32[index];
    uint8_t *buf = (uint8_t *)buf32;
    /* Add response delay */
    const uint32_t padding = (fn == BACKPLANE_FUNCTION) ? CYW43_BACKPLANE_READ_PAD_LEN_BYTES : 0;

    buf32[0] = make_cmd(false, true, fn, reg, size + padding);
    int ret = cyw43_spi_transfer(self, NULL, 4, buf, 8 + padding);
    if (ret != 0) {
        return ret;
    }
    return buf32[padding > 0 ? index - 1 : 1];
}

uint32_t cyw43_read_reg_u32(cyw43_int_t *self, uint32_t fn, uint32_t reg) {
    return _cyw43_read_reg(self, fn, reg, 4);
}

int cyw43_read_reg_u16(cyw43_int_t *self, uint32_t fn, uint32_t reg) {
    return _cyw43_read_reg(self, fn, reg, 2);
}

int cyw43_read_reg_u8(cyw43_int_t *self, uint32_t fn, uint32_t reg) {
    return _cyw43_read_reg(self, fn, reg, 1);
}

/* This is only used to switch the word order on boot */
int write_reg_u32_swap(cyw43_int_t *self, uint32_t fn, uint32_t reg, uint32_t val) {
    uint32_t buf[2];

    /* Boots up in little endian so command needs swapping too */
    buf[0] = swap16x2(make_cmd(true, true, fn, reg, 4));
    buf[1] = swap16x2(val);
    return cyw43_spi_transfer(self, (uint8_t *)buf, 8, NULL, 0);
}

static inline int _cyw43_write_reg(cyw43_int_t *self, uint32_t fn, uint32_t reg, uint32_t val,
                                   unsigned int size) {
    uint32_t buf[2];

    buf[0] = make_cmd(true, true, fn, reg, size);
    buf[1] = val;
    if (fn == BACKPLANE_FUNCTION) {
        /* In case of f1 overflow */
        self->last_size = 8;
        self->last_header[0] = buf[0];
        self->last_header[1] = buf[1];
        self->last_backplane_window = self->cur_backplane_window;
    }
    return cyw43_spi_transfer(self, (uint8_t *)buf, 8, NULL, 0);
}

int cyw43_write_reg_u32(cyw43_int_t *self, uint32_t fn, uint32_t reg, uint32_t val) {
    return _cyw43_write_reg(self, fn, reg, val, 4);
}

int cyw43_write_reg_u16(cyw43_int_t *self, uint32_t fn, uint32_t reg, uint16_t val) {
    return _cyw43_write_reg(self, fn, reg, val, 2);
}

int cyw43_write_reg_u8(cyw43_int_t *self, uint32_t fn, uint32_t reg, uint32_t val) {
    return _cyw43_write_reg(self, fn, reg, val, 1);
}

int cyw43_read_bytes(cyw43_int_t *self, uint32_t fn, uint32_t addr, size_t len, uint8_t *buf) {
    assert(fn != BACKPLANE_FUNCTION || (len <= CYW43_BUS_MAX_BLOCK_SIZE));
    /* Add response delay */
    const uint32_t padding = (fn == BACKPLANE_FUNCTION) ? CYW43_BACKPLANE_READ_PAD_LEN_BYTES : 0;
    size_t aligned_len = (len + 3) & ~3;
    assert(aligned_len > 0 && aligned_len <= 0x7f8);
    assert(buf == self->spid_buf || buf < self->spid_buf ||
           buf >= (self->spid_buf + sizeof(self->spid_buf)));

    uint32_t *header =
        &self->spi_header[padding > 0 ? 0 : (CYW43_BACKPLANE_READ_PAD_LEN_BYTES / 4)];
    *header = make_cmd(false, true, fn, addr, len);
    int ret = cyw43_spi_transfer(self, NULL, 4, (uint8_t *)header, aligned_len + 4 + padding);
    if (ret != 0) {
        return ret;
    }

    /* Avoid a copy in the usual case where the caller reads into spid_buf */
    if (buf != self->spid_buf) {
        memcpy(buf, self->spid_buf, len);
    }
    return 0;
}

int cyw43_write_bytes(cyw43_int_t *self, uint32_t fn, uint32_t addr, size_t len,
                      const uint8_t *src) {
    assert(fn != BACKPLANE_FUNCTION || (len <= CYW43_BUS_MAX_BLOCK_SIZE));
    const size_t aligned_len = (len + 3) & ~3u;
    assert(aligned_len > 0 && aligned_len <= 0x7f8);

    if (fn == WLAN_FUNCTION) {
        /* Wait for FIFO to be ready to accept data */
        int f2_ready_attempts = 1000;
        while (f2_ready_attempts-- > 0) {
            uint32_t bus_status = cyw43_read_reg_u32(self, BUS_FUNCTION, SPI_STATUS_REGISTER);
            if (bus_status & STATUS_F2_RX_READY) {
                break;
            }
        }
        if (f2_ready_attempts <= 0) {
            LOG_ERR("F2 not ready");
            return CYW43_FAIL_FAST_CHECK(-CYW43_EIO);
        }
    }

    uint32_t *header = &self->spi_header[CYW43_BACKPLANE_READ_PAD_LEN_BYTES / 4];
    *header = make_cmd(true, true, fn, addr, len);

    /* spid_buf directly follows the header, so data already there needs no copy */
    if (src != self->spid_buf) {
        assert(src < self->spid_buf || src >= (self->spid_buf + sizeof(self->spid_buf)));
        memcpy(self->spid_buf, src, len);
    }
    return cyw43_spi_transfer(self, (uint8_t *)header, aligned_len + 4, NULL, 0);
}
