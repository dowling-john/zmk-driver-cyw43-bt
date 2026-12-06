/*
 * Copyright (c) 2026 The ZMK Contributors
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * Unit tests for the gSPI bus access (drivers/cyw43/cyw43_bus_pio_spi.c),
 * against a fake SPI device that records each transfer and plays back scripted
 * replies, and the emulated GPIO controller for WL_REG_ON and the data line.
 */

#include <string.h>

#include <zephyr/device.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/gpio/gpio_emul.h>
#include <zephyr/drivers/spi.h>
#include <zephyr/fff.h>
#include <zephyr/logging/log.h>
#include <zephyr/ztest.h>

#include "cyw43.h"
#include "cyw43_internal.h"
#include "cyw43_spi.h"
#include "cyw43_zephyr.h"

LOG_MODULE_REGISTER(cyw43_gspi, CONFIG_CYW43_GSPI_LOG_LEVEL);

DEFINE_FFF_GLOBALS;

FAKE_VALUE_FUNC(bool, cyw43_gspi_pin_acquire);
FAKE_VOID_FUNC(cyw43_gspi_pin_release, bool);
FAKE_VOID_FUNC(cyw43_gspi_pin_to_gpio);

/* Fake SPI device */

struct transfer {
    uint8_t tx[64];
    size_t tx_len;
    size_t rx_len;
};

static struct transfer transfers[8];
static size_t transfer_count;
static struct transfer last_transfer;

/* Replies, one per transfer, then zeros */
static struct {
    uint8_t data[64];
    size_t len;
} replies[4];
static size_t reply_count;
static size_t reply_next;

/* Most transfers just poll a status register, which replies with this */
static uint32_t status_reply;

static int spi_result;

static void queue_reply(const void *data, size_t len) {
    __ASSERT_NO_MSG(reply_count < ARRAY_SIZE(replies) && len <= sizeof(replies[0].data));
    memcpy(replies[reply_count].data, data, len);
    replies[reply_count++].len = len;
}

static int fake_transceive(const struct device *dev, const struct spi_config *config,
                           const struct spi_buf_set *tx_bufs, const struct spi_buf_set *rx_bufs) {
    struct transfer t = {0};

    zassert_equal(tx_bufs->count, 1);
    t.tx_len = tx_bufs->buffers[0].len;
    memcpy(t.tx, tx_bufs->buffers[0].buf, MIN(t.tx_len, sizeof(t.tx)));

    if (rx_bufs != NULL) {
        zassert_equal(rx_bufs->count, 1);
        t.rx_len = rx_bufs->buffers[0].len;
        memset(rx_bufs->buffers[0].buf, 0, t.rx_len);

        if (reply_next < reply_count) {
            memcpy(rx_bufs->buffers[0].buf, replies[reply_next].data,
                   MIN(replies[reply_next].len, t.rx_len));
            reply_next++;
        } else {
            memcpy(rx_bufs->buffers[0].buf, &status_reply, MIN(sizeof(status_reply), t.rx_len));
        }
    }

    if (transfer_count < ARRAY_SIZE(transfers)) {
        transfers[transfer_count] = t;
    }
    transfer_count++;
    last_transfer = t;

    return spi_result;
}

static DEVICE_API(spi, fake_spi_api) = {
    .transceive = fake_transceive,
};

DEVICE_DEFINE(fake_spi, "fake_spi", NULL, NULL, NULL, NULL, POST_KERNEL, 0, &fake_spi_api);

/* What cyw43_zephyr.c defines from the devicetree on the Pico W */

#define GPIO_PORT DEVICE_DT_GET(DT_NODELABEL(gpio0))
#define WL_ON_PIN 23
#define HOST_WAKE_PIN 24

const struct spi_dt_spec cyw43_gspi_bus = {
    .bus = DEVICE_GET(fake_spi),
    .config = {.operation = SPI_WORD_SET(8) | SPI_HALF_DUPLEX | SPI_TRANSFER_MSB},
};
const struct gpio_dt_spec cyw43_gspi_wl_on = {.port = GPIO_PORT, .pin = WL_ON_PIN};
const struct gpio_dt_spec cyw43_gspi_host_wake = {.port = GPIO_PORT, .pin = HOST_WAKE_PIN};

static cyw43_int_t self;

static uint32_t tx_word(const struct transfer *t, size_t i) {
    uint32_t word;

    memcpy(&word, &t->tx[4 * i], sizeof(word));
    return word;
}

static void before(void *fixture) {
    ARG_UNUSED(fixture);

    RESET_FAKE(cyw43_gspi_pin_acquire);
    RESET_FAKE(cyw43_gspi_pin_release);
    RESET_FAKE(cyw43_gspi_pin_to_gpio);
    FFF_RESET_HISTORY();

    memset(&self, 0, sizeof(self));
    memset(transfers, 0, sizeof(transfers));
    transfer_count = 0;
    reply_count = 0;
    reply_next = 0;
    status_reply = 0;
    spi_result = 0;
}

ZTEST_SUITE(cyw43_bus, NULL, NULL, before, NULL, NULL);

/* cyw43_spi_transfer() */

ZTEST(cyw43_bus, test_write_only_transfer) {
    uint8_t tx[8] = {1, 2, 3, 4, 5, 6, 7, 8};

    zassert_ok(cyw43_spi_transfer(&self, tx, sizeof(tx), NULL, 0));

    zassert_equal(transfer_count, 1);
    zassert_equal(transfers[0].tx_len, sizeof(tx));
    zassert_mem_equal(transfers[0].tx, tx, sizeof(tx));
    zassert_equal(transfers[0].rx_len, 0, "no read phase expected");
}

ZTEST(cyw43_bus, test_read_sends_command_from_rx_buffer) {
    /* As the driver does: the command at the start of rx, the reply after it */
    uint8_t buf[12] = {0xaa, 0xbb, 0xcc, 0xdd};
    static const uint8_t reply[8] = {1, 2, 3, 4, 5, 6, 7, 8};

    queue_reply(reply, sizeof(reply));
    zassert_ok(cyw43_spi_transfer(&self, NULL, 4, buf, sizeof(buf)));

    zassert_equal(transfers[0].tx_len, 4);
    zassert_mem_equal(transfers[0].tx, "\xaa\xbb\xcc\xdd", 4);
    zassert_equal(transfers[0].rx_len, sizeof(buf) - 4, "rx_length includes the tx phase");
    zassert_mem_equal(&buf[4], reply, sizeof(reply), "reply should land after the command");
}

ZTEST(cyw43_bus, test_transfer_without_buffers_rejected) {
    zassert_equal(cyw43_spi_transfer(&self, NULL, 4, NULL, 8), -EINVAL);
    zassert_equal(transfer_count, 0);
}

ZTEST(cyw43_bus, test_transfer_borrows_shared_pin) {
    uint8_t tx[4] = {0};

    cyw43_gspi_pin_acquire_fake.return_val = true;
    zassert_ok(cyw43_spi_transfer(&self, tx, sizeof(tx), NULL, 0));
    zassert_equal(cyw43_gspi_pin_acquire_fake.call_count, 1);
    zassert_equal(cyw43_gspi_pin_release_fake.call_count, 1);
    zassert_true(cyw43_gspi_pin_release_fake.arg0_val, "interrupt should be re-enabled");

    cyw43_gspi_pin_acquire_fake.return_val = false;
    zassert_ok(cyw43_spi_transfer(&self, tx, sizeof(tx), NULL, 0));
    zassert_false(cyw43_gspi_pin_release_fake.arg0_val, "interrupt should stay disabled");
}

ZTEST(cyw43_bus, test_transfer_error_returned_and_pin_released) {
    uint8_t tx[4] = {0};

    spi_result = -EIO;
    zassert_equal(cyw43_spi_transfer(&self, tx, sizeof(tx), NULL, 0), -EIO);
    zassert_equal(cyw43_gspi_pin_release_fake.call_count, 1);
}

/* Register access. Commands are: write << 31 | increment << 30 | function << 28 |
 * address << 11 | size, see the CYW43439 datasheet's gSPI section. */

ZTEST(cyw43_bus, test_write_register) {
    zassert_ok(cyw43_write_reg_u32(&self, BACKPLANE_FUNCTION, 0x1000a, 0xdeadbeef));

    zassert_equal(transfers[0].tx_len, 8);
    zassert_equal(tx_word(&transfers[0], 0), 0xd8005004, "got 0x%08x", tx_word(&transfers[0], 0));
    zassert_equal(tx_word(&transfers[0], 1), 0xdeadbeef);
}

ZTEST(cyw43_bus, test_register_write_size_in_command) {
    zassert_ok(cyw43_write_reg_u8(&self, BACKPLANE_FUNCTION, 0x1000a, 0x5a));
    zassert_equal(tx_word(&transfers[0], 0), 0xd8005001);

    zassert_ok(cyw43_write_reg_u16(&self, BUS_FUNCTION, 0x14, 0x1234));
    zassert_equal(tx_word(&transfers[1], 0), 0xc000a002);
}

ZTEST(cyw43_bus, test_backplane_write_saved_for_overflow_recovery) {
    self.cur_backplane_window = 0x18000000;
    zassert_ok(cyw43_write_reg_u32(&self, BACKPLANE_FUNCTION, 0x1000a, 0xdeadbeef));

    zassert_equal(self.last_size, 8);
    zassert_equal(self.last_header[0], 0xd8005004);
    zassert_equal(self.last_header[1], 0xdeadbeef);
    zassert_equal(self.last_backplane_window, 0x18000000);
}

ZTEST(cyw43_bus, test_read_register) {
    status_reply = 0x11223344;

    zassert_equal(cyw43_read_reg_u32(&self, BUS_FUNCTION, SPI_STATUS_REGISTER), 0x11223344);
    zassert_equal(transfers[0].tx_len, 4);
    zassert_equal(tx_word(&transfers[0], 0), 0x40004004, "got 0x%08x", tx_word(&transfers[0], 0));
    zassert_equal(transfers[0].rx_len, 4);
}

ZTEST(cyw43_bus, test_backplane_read_skips_response_padding) {
    uint8_t reply[CYW43_BACKPLANE_READ_PAD_LEN_BYTES + 4];
    const uint32_t value = 0xcafef00d;

    /* The chip sends padding before the register value on the backplane function */
    memset(reply, 0xee, CYW43_BACKPLANE_READ_PAD_LEN_BYTES);
    memcpy(&reply[CYW43_BACKPLANE_READ_PAD_LEN_BYTES], &value, sizeof(value));
    queue_reply(reply, sizeof(reply));

    zassert_equal(cyw43_read_reg_u32(&self, BACKPLANE_FUNCTION, 0x1000a), value);
    zassert_equal(transfers[0].rx_len, sizeof(reply));
    /* The size in the command includes the padding */
    zassert_equal(tx_word(&transfers[0], 0), 0x58005000 | (4 + CYW43_BACKPLANE_READ_PAD_LEN_BYTES));
}

ZTEST(cyw43_bus, test_swapped_register_access) {
    /* Used before the chip is switched to 32 bit words: each 16 bit half byte swapped */
    status_reply = 0x11223344;

    zassert_equal(read_reg_u32_swap(&self, BUS_FUNCTION, 0x14), 0x22114433);
    zassert_equal(tx_word(&transfers[0], 0), 0x004004a0, "got 0x%08x", tx_word(&transfers[0], 0));

    zassert_ok(write_reg_u32_swap(&self, BUS_FUNCTION, 0x0, 0x000204b3));
    zassert_equal(tx_word(&transfers[1], 0), 0x00c00400, "got 0x%08x", tx_word(&transfers[1], 0));
    zassert_equal(tx_word(&transfers[1], 1), 0x0200b304);
}

/* Bulk access */

ZTEST(cyw43_bus, test_read_bytes) {
    static const uint8_t data[6] = {1, 2, 3, 4, 5, 6};
    uint8_t buf[6] = {0};

    queue_reply(data, sizeof(data));
    zassert_ok(cyw43_read_bytes(&self, WLAN_FUNCTION, 0x0, sizeof(buf), buf));

    zassert_equal(tx_word(&transfers[0], 0), 0x60000006, "got 0x%08x", tx_word(&transfers[0], 0));
    zassert_equal(transfers[0].rx_len, 8, "reads whole words");
    zassert_mem_equal(buf, data, sizeof(data));
}

ZTEST(cyw43_bus, test_backplane_read_bytes_skips_response_padding) {
    uint8_t reply[CYW43_BACKPLANE_READ_PAD_LEN_BYTES + 8];
    static const uint8_t data[8] = {1, 2, 3, 4, 5, 6, 7, 8};
    uint8_t buf[8] = {0};

    memset(reply, 0xee, CYW43_BACKPLANE_READ_PAD_LEN_BYTES);
    memcpy(&reply[CYW43_BACKPLANE_READ_PAD_LEN_BYTES], data, sizeof(data));
    queue_reply(reply, sizeof(reply));

    zassert_ok(cyw43_read_bytes(&self, BACKPLANE_FUNCTION, 0x1000, sizeof(buf), buf));
    zassert_mem_equal(buf, data, sizeof(data));
}

ZTEST(cyw43_bus, test_read_bytes_into_spid_buf_in_place) {
    static const uint8_t data[4] = {9, 8, 7, 6};

    queue_reply(data, sizeof(data));
    zassert_ok(cyw43_read_bytes(&self, WLAN_FUNCTION, 0x0, sizeof(data), self.spid_buf));
    zassert_mem_equal(self.spid_buf, data, sizeof(data));
}

ZTEST(cyw43_bus, test_backplane_write_bytes) {
    static const uint8_t data[6] = {1, 2, 3, 4, 5, 6};

    zassert_ok(cyw43_write_bytes(&self, BACKPLANE_FUNCTION, 0x1000, sizeof(data), data));

    zassert_equal(transfer_count, 1, "only the WLAN function waits for the FIFO");
    zassert_equal(transfers[0].tx_len, 4 + 8, "header plus whole words");
    zassert_equal(tx_word(&transfers[0], 0), 0xd0800006, "got 0x%08x", tx_word(&transfers[0], 0));
    zassert_mem_equal(&transfers[0].tx[4], data, sizeof(data));
}

ZTEST(cyw43_bus, test_wlan_write_waits_for_fifo) {
    static const uint8_t data[4] = {1, 2, 3, 4};
    const uint32_t not_ready = 0;
    const uint32_t ready = STATUS_F2_RX_READY;

    queue_reply(&not_ready, sizeof(not_ready));
    queue_reply(&not_ready, sizeof(not_ready));
    queue_reply(&ready, sizeof(ready));

    zassert_ok(cyw43_write_bytes(&self, WLAN_FUNCTION, 0x0, sizeof(data), data));

    zassert_equal(transfer_count, 4, "three status polls, then the data");
    zassert_equal(tx_word(&transfers[0], 0), 0x40004004, "should poll the status register");
    zassert_equal(transfers[3].tx_len, 4 + sizeof(data));
    zassert_mem_equal(&transfers[3].tx[4], data, sizeof(data));
}

ZTEST(cyw43_bus, test_wlan_write_gives_up_when_fifo_never_ready) {
    static const uint8_t data[4] = {1, 2, 3, 4};

    zassert_equal(cyw43_write_bytes(&self, WLAN_FUNCTION, 0x0, sizeof(data), data), -EIO);

    zassert_equal(transfer_count, 1000);
    zassert_equal(last_transfer.tx_len, 4, "data shouldn't be sent");
}

/* Power up */

ZTEST(cyw43_bus, test_init_takes_bus) {
    zassert_ok(cyw43_spi_init(&self));
    zassert_equal_ptr(self.bus_data, &cyw43_gspi_bus);

    cyw43_spi_deinit(&self);
    zassert_is_null(self.bus_data);
}

ZTEST(cyw43_bus, test_gpio_setup_selects_gspi_mode) {
    gpio_flags_t flags;

    cyw43_spi_gpio_setup();

    /* Chip held in reset, with the data line driven low so it starts up in gSPI mode */
    zassert_equal(gpio_emul_output_get(GPIO_PORT, WL_ON_PIN), 0);
    zassert_equal(cyw43_gspi_pin_to_gpio_fake.call_count, 1);
    zassert_ok(gpio_emul_flags_get(GPIO_PORT, HOST_WAKE_PIN, &flags));
    zassert_true(flags & GPIO_OUTPUT);
    zassert_equal(gpio_emul_output_get(GPIO_PORT, HOST_WAKE_PIN), 0);
}

ZTEST(cyw43_bus, test_reset_powers_up_chip) {
    gpio_flags_t flags;

    cyw43_spi_gpio_setup();
    cyw43_spi_reset();

    zassert_equal(gpio_emul_output_get(GPIO_PORT, WL_ON_PIN), 1);
    zassert_ok(gpio_emul_flags_get(GPIO_PORT, HOST_WAKE_PIN, &flags));
    zassert_true(flags & GPIO_INPUT, "data line should be handed back to the chip");
    zassert_false(flags & GPIO_OUTPUT);
}
