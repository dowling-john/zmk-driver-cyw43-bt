/*
 * Copyright (c) 2026 The ZMK Contributors
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * Unit tests for the CYW43 Bluetooth HCI driver (drivers/cyw43/hci_cyw43.c).
 * The shared bus functions from cyw43-driver are faked, and packets are queued
 * up for the driver to read as if the controller had sent them.
 */

#include <string.h>

#include <zephyr/bluetooth/buf.h>
#include <zephyr/bluetooth/hci.h>
#include <zephyr/drivers/bluetooth.h>
#include <zephyr/fff.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/byteorder.h>
#include <zephyr/ztest.h>

#include "cyw43.h"

DEFINE_FFF_GLOBALS;

FAKE_VALUE_FUNC(int, cyw43_bluetooth_hci_init);
FAKE_VALUE_FUNC(int, cyw43_bluetooth_hci_read, uint8_t *, uint32_t, uint32_t *);
FAKE_VALUE_FUNC(int, cyw43_bluetooth_hci_write, uint8_t *, size_t);
FAKE_VOID_FUNC(cyw43_thread_enter);
FAKE_VOID_FUNC(cyw43_thread_exit);
FAKE_VOID_FUNC(cyw43_hal_get_mac, int, uint8_t *);
FAKE_VALUE_FUNC(int, fake_bt_hci_cmd_send_sync, uint16_t, struct net_buf *, struct net_buf **);

/* Shared bus packet header: 24 bit little endian payload length, then the H:4 type */
#define HDR_SIZE 4

#define BT_HCI_OP_BCM_WRITE_BD_ADDR BT_OP(BT_OGF_VS, 0x0001)

static const struct device *const dev = DEVICE_DT_GET(DT_CHOSEN(zephyr_bt_hci));

/* Packets from the controller */

struct packet {
    uint8_t data[300];
    uint32_t len;
};

static struct packet rx_queue[8];
static size_t rx_count;
static size_t rx_next;

static void queue_rx(uint8_t type, const uint8_t *payload, size_t len) {
    struct packet *p = &rx_queue[rx_count++];

    __ASSERT_NO_MSG(rx_count <= ARRAY_SIZE(rx_queue));
    sys_put_le24(len, p->data);
    p->data[3] = type;
    memcpy(&p->data[HDR_SIZE], payload, len);
    p->len = HDR_SIZE + len;
}

/* Like the shared bus: hands out one packet per call, then a zero length when empty */
static int read_fake(uint8_t *buf, uint32_t max_size, uint32_t *len) {
    if (rx_next == rx_count) {
        *len = 0;
        return 0;
    }

    struct packet *p = &rx_queue[rx_next++];

    zassert_true(p->len <= max_size, "packet larger than the driver's buffer");
    memcpy(buf, p->data, p->len);
    *len = p->len;
    return 0;
}

static int read_error_fake(uint8_t *buf, uint32_t max_size, uint32_t *len) { return -1; }

/* Packets to the controller */

static uint8_t written[512];
static size_t written_len;

static int write_fake(uint8_t *buf, size_t len) {
    memcpy(written, buf, len);
    written_len = len;
    return 0;
}

/* Packets passed up to the host */

static struct net_buf *received[8];
static size_t received_count;

static int recv(const struct device *dev, struct net_buf *buf) {
    received[received_count++] = buf;
    return 0;
}

/* Commands sent by setup() */

static uint8_t cmd_params[16];
static size_t cmd_params_len;
static int cmd_result;

static int send_sync_fake(uint16_t opcode, struct net_buf *buf, struct net_buf **rsp) {
    cmd_params_len = buf->len - sizeof(struct bt_hci_cmd_hdr);
    memcpy(cmd_params, buf->data + sizeof(struct bt_hci_cmd_hdr), cmd_params_len);

    /* Like the real one, consumes the buffer whatever the outcome */
    net_buf_unref(buf);
    return cmd_result;
}

static const uint8_t test_mac[6] = {0x28, 0xcd, 0xc1, 0x01, 0x02, 0x03};

static void get_mac_fake(int idx, uint8_t *buf) { memcpy(buf, test_mac, sizeof(test_mac)); }

/* Buffers for the host to send, bigger than the driver accepts */
NET_BUF_POOL_FIXED_DEFINE(tx_pool, 2, 512, 8, NULL);

static struct net_buf *tx_buf(enum bt_buf_type type, const uint8_t *data, size_t len) {
    struct net_buf *buf = net_buf_alloc(&tx_pool, K_NO_WAIT);

    zassert_not_null(buf);
    bt_buf_set_type(buf, type);
    net_buf_add_mem(buf, data, len);
    return buf;
}

/* Events, as the controller sends them: code, parameter length, parameters */
static const uint8_t disconn_complete_evt[] = {
    BT_HCI_EVT_DISCONN_COMPLETE, 4, 0x00, 0x01, 0x00, 0x13};
static const uint8_t adv_report_evt[] = {BT_HCI_EVT_LE_META_EVENT, 3,
                                         BT_HCI_EVT_LE_ADVERTISING_REPORT, 0x01, 0x00};
static const uint8_t acl_data[] = {0x01, 0x00, 0x02, 0x00, 0xaa, 0xbb};

static void before(void *fixture) {
    ARG_UNUSED(fixture);

    RESET_FAKE(cyw43_bluetooth_hci_init);
    RESET_FAKE(cyw43_bluetooth_hci_read);
    RESET_FAKE(cyw43_bluetooth_hci_write);
    RESET_FAKE(cyw43_thread_enter);
    RESET_FAKE(cyw43_thread_exit);
    RESET_FAKE(cyw43_hal_get_mac);
    RESET_FAKE(fake_bt_hci_cmd_send_sync);

    cyw43_bluetooth_hci_read_fake.custom_fake = read_fake;
    cyw43_bluetooth_hci_write_fake.custom_fake = write_fake;
    cyw43_hal_get_mac_fake.custom_fake = get_mac_fake;
    fake_bt_hci_cmd_send_sync_fake.custom_fake = send_sync_fake;

    rx_count = 0;
    rx_next = 0;
    written_len = 0;
    received_count = 0;
    cmd_result = 0;

    zassert_ok(bt_hci_open(dev, recv));
    FFF_RESET_HISTORY();
}

static void after(void *fixture) {
    ARG_UNUSED(fixture);

    bt_hci_close(dev);
    for (size_t i = 0; i < received_count; i++) {
        net_buf_unref(received[i]);
    }
}

ZTEST_SUITE(hci_cyw43, NULL, NULL, before, after, NULL);

/* open and close */

ZTEST(hci_cyw43, test_open_brings_up_controller) {
    zassert_equal(cyw43_bluetooth_hci_init_fake.call_count, 1);
}

ZTEST(hci_cyw43, test_failed_open_delivers_nothing) {
    bt_hci_close(dev);
    cyw43_bluetooth_hci_init_fake.return_val = -1;

    zassert_equal(bt_hci_open(dev, recv), -EIO);

    queue_rx(BT_HCI_H4_EVT, disconn_complete_evt, sizeof(disconn_complete_evt));
    cyw43_bluetooth_hci_process();
    zassert_equal(received_count, 0);
}

ZTEST(hci_cyw43, test_closed_driver_drains_but_delivers_nothing) {
    bt_hci_close(dev);

    queue_rx(BT_HCI_H4_EVT, disconn_complete_evt, sizeof(disconn_complete_evt));
    cyw43_bluetooth_hci_process();

    zassert_equal(received_count, 0);
    zassert_equal(rx_next, rx_count, "packet left in the controller");
}

/* Receiving */

ZTEST(hci_cyw43, test_event_delivered_without_header) {
    queue_rx(BT_HCI_H4_EVT, disconn_complete_evt, sizeof(disconn_complete_evt));
    cyw43_bluetooth_hci_process();

    zassert_equal(received_count, 1);
    zassert_equal(bt_buf_get_type(received[0]), BT_BUF_EVT);
    zassert_equal(received[0]->len, sizeof(disconn_complete_evt));
    zassert_mem_equal(received[0]->data, disconn_complete_evt, sizeof(disconn_complete_evt));
}

ZTEST(hci_cyw43, test_acl_delivered_without_header) {
    queue_rx(BT_HCI_H4_ACL, acl_data, sizeof(acl_data));
    cyw43_bluetooth_hci_process();

    zassert_equal(received_count, 1);
    zassert_equal(bt_buf_get_type(received[0]), BT_BUF_ACL_IN);
    zassert_equal(received[0]->len, sizeof(acl_data));
    zassert_mem_equal(received[0]->data, acl_data, sizeof(acl_data));
}

ZTEST(hci_cyw43, test_all_pending_packets_delivered_in_order) {
    queue_rx(BT_HCI_H4_ACL, acl_data, sizeof(acl_data));
    queue_rx(BT_HCI_H4_EVT, disconn_complete_evt, sizeof(disconn_complete_evt));
    cyw43_bluetooth_hci_process();

    zassert_equal(received_count, 2);
    zassert_equal(bt_buf_get_type(received[0]), BT_BUF_ACL_IN);
    zassert_equal(bt_buf_get_type(received[1]), BT_BUF_EVT);
}

ZTEST(hci_cyw43, test_truncated_packets_dropped) {
    queue_rx(BT_HCI_H4_EVT, disconn_complete_evt, 1);
    queue_rx(BT_HCI_H4_ACL, acl_data, 3);
    queue_rx(BT_HCI_H4_EVT, disconn_complete_evt, sizeof(disconn_complete_evt));
    cyw43_bluetooth_hci_process();

    zassert_equal(received_count, 1, "only the complete event should get through");
    zassert_equal(received[0]->len, sizeof(disconn_complete_evt));
}

ZTEST(hci_cyw43, test_unsupported_packet_type_dropped) {
    queue_rx(BT_HCI_H4_ISO, acl_data, sizeof(acl_data));
    queue_rx(BT_HCI_H4_EVT, disconn_complete_evt, sizeof(disconn_complete_evt));
    cyw43_bluetooth_hci_process();

    zassert_equal(received_count, 1);
    zassert_equal(bt_buf_get_type(received[0]), BT_BUF_EVT);
}

ZTEST(hci_cyw43, test_read_error_stops_processing) {
    cyw43_bluetooth_hci_read_fake.custom_fake = read_error_fake;
    cyw43_bluetooth_hci_process();

    zassert_equal(cyw43_bluetooth_hci_read_fake.call_count, 1);
    zassert_equal(received_count, 0);
}

ZTEST(hci_cyw43, test_advertising_report_dropped_when_out_of_buffers) {
    struct net_buf *held[CONFIG_BT_BUF_EVT_DISCARDABLE_COUNT + 1];
    size_t held_count = 0;

    while (held_count < ARRAY_SIZE(held) &&
           (held[held_count] = bt_buf_get_evt(BT_HCI_EVT_LE_META_EVENT, true, K_NO_WAIT))) {
        held_count++;
    }
    zassert_equal(held_count, CONFIG_BT_BUF_EVT_DISCARDABLE_COUNT);

    queue_rx(BT_HCI_H4_EVT, adv_report_evt, sizeof(adv_report_evt));
    queue_rx(BT_HCI_H4_EVT, disconn_complete_evt, sizeof(disconn_complete_evt));
    cyw43_bluetooth_hci_process();

    /* The report is dropped without waiting, and later packets still get through */
    zassert_equal(cyw43_thread_exit_fake.call_count, 0);
    zassert_equal(received_count, 1);
    zassert_mem_equal(received[0]->data, disconn_complete_evt, sizeof(disconn_complete_evt));

    while (held_count > 0) {
        net_buf_unref(held[--held_count]);
    }
}

static struct net_buf *held_rx[CONFIG_BT_BUF_EVT_RX_COUNT + 1];
static size_t held_rx_count;

static void release_rx_buf(struct k_work *work) { net_buf_unref(held_rx[--held_rx_count]); }

static K_WORK_DELAYABLE_DEFINE(release_rx_work, release_rx_buf);

ZTEST(hci_cyw43, test_waits_for_buffer_without_holding_lock) {
    while (
        held_rx_count < ARRAY_SIZE(held_rx) &&
        (held_rx[held_rx_count] = bt_buf_get_evt(BT_HCI_EVT_DISCONN_COMPLETE, false, K_NO_WAIT))) {
        held_rx_count++;
    }
    zassert_true(held_rx_count > 0 && held_rx_count < ARRAY_SIZE(held_rx),
                 "couldn't use up the event buffers");

    /* Free a buffer once the driver is waiting for one */
    k_work_schedule(&release_rx_work, K_MSEC(10));

    queue_rx(BT_HCI_H4_EVT, disconn_complete_evt, sizeof(disconn_complete_evt));
    cyw43_bluetooth_hci_process();

    zassert_equal(received_count, 1);

    /* read, then give up the cyw43 lock while waiting and take it back after */
    zassert_equal(fff.call_history[0], (void *)cyw43_bluetooth_hci_read);
    zassert_equal(fff.call_history[1], (void *)cyw43_thread_exit);
    zassert_equal(fff.call_history[2], (void *)cyw43_thread_enter);

    while (held_rx_count > 0) {
        net_buf_unref(held_rx[--held_rx_count]);
    }
}

/* Sending */

ZTEST(hci_cyw43, test_command_sent_with_header) {
    static const uint8_t reset_cmd[] = {0x03, 0x0c, 0x00};
    struct net_buf *buf = tx_buf(BT_BUF_CMD, reset_cmd, sizeof(reset_cmd));

    zassert_equal_ptr(net_buf_ref(buf), buf);
    zassert_ok(bt_hci_send(dev, buf));

    zassert_equal(written_len, HDR_SIZE + sizeof(reset_cmd));
    zassert_equal(written[3], BT_HCI_H4_CMD);
    zassert_mem_equal(&written[HDR_SIZE], reset_cmd, sizeof(reset_cmd));

    zassert_equal(buf->ref, 1, "driver should release the buffer once sent");
    net_buf_unref(buf);
}

ZTEST(hci_cyw43, test_acl_sent_with_header) {
    struct net_buf *buf = tx_buf(BT_BUF_ACL_OUT, acl_data, sizeof(acl_data));

    zassert_ok(bt_hci_send(dev, buf));

    zassert_equal(written_len, HDR_SIZE + sizeof(acl_data));
    zassert_equal(written[3], BT_HCI_H4_ACL);
    zassert_mem_equal(&written[HDR_SIZE], acl_data, sizeof(acl_data));
}

ZTEST(hci_cyw43, test_send_holds_lock) {
    zassert_ok(bt_hci_send(dev, tx_buf(BT_BUF_ACL_OUT, acl_data, sizeof(acl_data))));

    zassert_equal(fff.call_history[0], (void *)cyw43_thread_enter);
    zassert_equal(fff.call_history[1], (void *)cyw43_bluetooth_hci_write);
    zassert_equal(fff.call_history[2], (void *)cyw43_thread_exit);
}

ZTEST(hci_cyw43, test_unsupported_buffer_type_rejected) {
    struct net_buf *buf = tx_buf(BT_BUF_EVT, disconn_complete_evt, sizeof(disconn_complete_evt));

    zassert_equal(bt_hci_send(dev, buf), -EINVAL);
    zassert_equal(cyw43_bluetooth_hci_write_fake.call_count, 0);
    net_buf_unref(buf);
}

ZTEST(hci_cyw43, test_oversized_packet_rejected) {
    static const uint8_t big[400];
    struct net_buf *buf = tx_buf(BT_BUF_ACL_OUT, big, sizeof(big));

    zassert_equal(bt_hci_send(dev, buf), -EMSGSIZE);
    zassert_equal(cyw43_bluetooth_hci_write_fake.call_count, 0);
    net_buf_unref(buf);
}

ZTEST(hci_cyw43, test_failed_write_keeps_buffer_and_releases_lock) {
    struct net_buf *buf = tx_buf(BT_BUF_ACL_OUT, acl_data, sizeof(acl_data));

    cyw43_bluetooth_hci_write_fake.custom_fake = NULL;
    cyw43_bluetooth_hci_write_fake.return_val = -1;

    zassert_equal(bt_hci_send(dev, buf), -EIO);

    /* On error the caller still owns the buffer */
    zassert_equal(buf->ref, 1);
    zassert_equal(cyw43_thread_enter_fake.call_count, cyw43_thread_exit_fake.call_count);
    net_buf_unref(buf);
}

/* Setup: public address */

ZTEST(hci_cyw43, test_setup_uses_given_public_address) {
    struct bt_hci_setup_params params = {
        .public_addr = {{0x11, 0x22, 0x33, 0x44, 0x55, 0x66}},
    };

    zassert_ok(bt_hci_setup(dev, &params));

    zassert_equal(fake_bt_hci_cmd_send_sync_fake.arg0_val, BT_HCI_OP_BCM_WRITE_BD_ADDR);
    zassert_equal(cmd_params_len, sizeof(bt_addr_t));
    zassert_mem_equal(cmd_params, params.public_addr.val, sizeof(bt_addr_t));
    zassert_equal(cyw43_hal_get_mac_fake.call_count, 0);
}

ZTEST(hci_cyw43, test_setup_derives_address_from_wlan_mac) {
    /* WLAN MAC + 1, little endian, as pico-sdk does */
    static const uint8_t expected[] = {0x04, 0x02, 0x01, 0xc1, 0xcd, 0x28};
    struct bt_hci_setup_params params = {0};

    zassert_ok(bt_hci_setup(dev, &params));

    zassert_equal(fake_bt_hci_cmd_send_sync_fake.arg0_val, BT_HCI_OP_BCM_WRITE_BD_ADDR);
    zassert_equal(cmd_params_len, sizeof(expected));
    zassert_mem_equal(cmd_params, expected, sizeof(expected));
}

ZTEST(hci_cyw43, test_setup_reports_command_failure) {
    struct bt_hci_setup_params params = {0};

    cmd_result = -EIO;
    zassert_equal(bt_hci_setup(dev, &params), -EIO);
}
