/*
 * Copyright (c) 2025 Beechwoods Software, Inc.
 * Copyright (c) 2026 The ZMK Contributors
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * Bluetooth HCI driver for the CYW43439's Bluetooth controller. HCI packets are
 * exchanged through ring buffers in the WLAN chip's memory over the gSPI bus,
 * by the cybt shared bus code from pico-sdk.
 */

#define DT_DRV_COMPAT infineon_cyw43_bt_hci

#include <string.h>

#include <zephyr/bluetooth/buf.h>
#include <zephyr/bluetooth/hci.h>
#include <zephyr/bluetooth/l2cap.h>
#include <zephyr/device.h>
#include <zephyr/drivers/bluetooth.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/byteorder.h>

#include "cyw43.h"

LOG_MODULE_REGISTER(bt_hci_cyw43, CONFIG_BT_HCI_DRIVER_LOG_LEVEL);

/*
 * Packets to and from the shared bus are prefixed with a 4 byte header: a 24 bit
 * little endian payload length followed by the H:4 packet type.
 */
#define CYW43_HDR_SIZE 4
#define CYW43_HDR_TYPE 3

/* Broadcom vendor command to set the public device address */
#define BT_HCI_OP_BCM_WRITE_BD_ADDR BT_OP(BT_OGF_VS, 0x0001)

/* Events can be up to 255 bytes regardless of what the host buffers are sized for */
#define RX_BUF_SIZE                                                                                \
    ROUND_UP(CYW43_HDR_SIZE + MAX(BT_BUF_RX_SIZE, sizeof(struct bt_hci_evt_hdr) + 255), 4)

/*
 * The host only fragments ACL data down to the controller's buffer size, which
 * for this controller is larger than an L2CAP PDU, so a whole PDU (header plus
 * TX MTU) arrives here in one packet, not CONFIG_BT_BUF_ACL_TX_SIZE fragments.
 */
#if defined(CONFIG_BT_L2CAP_TX_MTU)
#define ACL_TX_MAX MAX(CONFIG_BT_BUF_ACL_TX_SIZE, BT_L2CAP_HDR_SIZE + CONFIG_BT_L2CAP_TX_MTU)
#else
#define ACL_TX_MAX CONFIG_BT_BUF_ACL_TX_SIZE
#endif

#define TX_BUF_SIZE                                                                                \
    ROUND_UP(CYW43_HDR_SIZE +                                                                      \
                 MAX(BT_BUF_CMD_SIZE(CONFIG_BT_BUF_CMD_TX_SIZE), BT_BUF_ACL_SIZE(ACL_TX_MAX)),     \
             4)

/* The shared bus code requires 4 byte aligned buffers */
static uint8_t rx_buf[RX_BUF_SIZE] __aligned(4);
static uint8_t tx_buf[TX_BUF_SIZE] __aligned(4);

struct hci_cyw43_data {
    bt_hci_recv_t recv;
};

static struct net_buf *alloc_rx_buf(uint8_t type, uint8_t evt, bool discardable) {
    struct net_buf *buf = type == BT_HCI_H4_EVT ? bt_buf_get_evt(evt, discardable, K_NO_WAIT)
                                                : bt_buf_get_rx(BT_BUF_ACL_IN, K_NO_WAIT);

    if (buf != NULL || discardable) {
        return buf;
    }

    /*
     * This runs on the poll thread holding the cyw43 lock. Buffers are freed by
     * the host's RX processing, which may itself be blocked sending a command
     * that needs the lock, so let go of it while waiting.
     */
    cyw43_thread_exit();
    buf = type == BT_HCI_H4_EVT ? bt_buf_get_evt(evt, false, K_FOREVER)
                                : bt_buf_get_rx(BT_BUF_ACL_IN, K_FOREVER);
    cyw43_thread_enter();

    return buf;
}

static void hci_cyw43_recv_packet(const struct device *dev, uint8_t type, const uint8_t *data,
                                  size_t len) {
    struct hci_cyw43_data *hci_data = dev->data;
    struct net_buf *buf;
    uint8_t evt = 0;
    bool discardable = false;

    switch (type) {
    case BT_HCI_H4_EVT:
        if (len < sizeof(struct bt_hci_evt_hdr)) {
            LOG_ERR("Truncated event (%u bytes)", len);
            return;
        }
        evt = data[0];
        discardable = evt == BT_HCI_EVT_LE_META_EVENT && len > sizeof(struct bt_hci_evt_hdr) &&
                      (data[2] == BT_HCI_EVT_LE_ADVERTISING_REPORT ||
                       data[2] == BT_HCI_EVT_LE_EXT_ADVERTISING_REPORT);
        break;
    case BT_HCI_H4_ACL:
        if (len < sizeof(struct bt_hci_acl_hdr)) {
            LOG_ERR("Truncated ACL packet (%u bytes)", len);
            return;
        }
        break;
    default:
        LOG_WRN("Dropping packet of unsupported type 0x%02x", type);
        return;
    }

    buf = alloc_rx_buf(type, evt, discardable);
    if (buf == NULL) {
        LOG_DBG("Discarding event 0x%02x", evt);
        return;
    }

    if (len > net_buf_tailroom(buf)) {
        LOG_ERR("Packet too large for buffer (%u > %u)", len, net_buf_tailroom(buf));
        net_buf_unref(buf);
        return;
    }

    net_buf_add_mem(buf, data, len);
    hci_data->recv(dev, buf);
}

/* Called by cyw43_poll() with the cyw43 lock held when the controller has data for us */
void cyw43_bluetooth_hci_process(void) {
    const struct device *dev = DEVICE_DT_INST_GET(0);
    struct hci_cyw43_data *hci_data = dev->data;
    uint32_t len;

    while (cyw43_bluetooth_hci_read(rx_buf, sizeof(rx_buf), &len) == 0 && len > CYW43_HDR_SIZE) {
        LOG_HEXDUMP_DBG(rx_buf, len, "RX");

        if (hci_data->recv == NULL) {
            continue;
        }

        hci_cyw43_recv_packet(dev, rx_buf[CYW43_HDR_TYPE], &rx_buf[CYW43_HDR_SIZE],
                              len - CYW43_HDR_SIZE);
    }
}

static int hci_cyw43_send(const struct device *dev, struct net_buf *buf) {
    uint8_t type;
    int err;

    switch (bt_buf_get_type(buf)) {
    case BT_BUF_CMD:
        type = BT_HCI_H4_CMD;
        break;
    case BT_BUF_ACL_OUT:
        type = BT_HCI_H4_ACL;
        break;
    default:
        LOG_ERR("Unsupported buffer type %u", bt_buf_get_type(buf));
        return -EINVAL;
    }

    if (buf->len > sizeof(tx_buf) - CYW43_HDR_SIZE) {
        LOG_ERR("Packet too large (%u bytes)", buf->len);
        return -EMSGSIZE;
    }

    /* tx_buf is shared, so hold the (recursive) cyw43 lock while it is in use */
    cyw43_thread_enter();

    tx_buf[CYW43_HDR_TYPE] = type;
    memcpy(&tx_buf[CYW43_HDR_SIZE], buf->data, buf->len);
    LOG_HEXDUMP_DBG(tx_buf, buf->len + CYW43_HDR_SIZE, "TX");

    /* The length header is filled in by the shared bus code */
    err = cyw43_bluetooth_hci_write(tx_buf, buf->len + CYW43_HDR_SIZE);

    cyw43_thread_exit();

    if (err) {
        LOG_ERR("Shared bus write failed (%d)", err);
        return -EIO;
    }

    net_buf_unref(buf);
    return 0;
}

/* DEBUG: start any devices marked zephyr,deferred-init one at a time, logging around each */
static void debug_init_deferred(const struct device *const *devs, size_t count) {
    for (size_t i = 0; i < count; i++) {
        LOG_INF("device_init(%s) ...", devs[i]->name);
        k_msleep(500);
        int ret = device_init(devs[i]);
        LOG_INF("device_init(%s) = %d", devs[i]->name, ret);
        k_msleep(500);
    }
}

static int hci_cyw43_open(const struct device *dev, bt_hci_recv_t recv) {
    struct hci_cyw43_data *hci_data = dev->data;
    int err;

    hci_data->recv = recv;

    if (CONFIG_CYW43_GSPI_BT_OPEN_DELAY_MS > 0) {
        static const struct device *const deferred[] = {
            DEVICE_DT_GET(DT_NODELABEL(spi0)),
            DEVICE_DT_GET(DT_NODELABEL(pio0_spi0)),
            DEVICE_DT_GET(DT_INST_PARENT(0)),
        };

        LOG_INF("Waiting %d ms before bringing up the controller",
                CONFIG_CYW43_GSPI_BT_OPEN_DELAY_MS);
        k_msleep(CONFIG_CYW43_GSPI_BT_OPEN_DELAY_MS);
        debug_init_deferred(deferred, ARRAY_SIZE(deferred));
    }
    LOG_INF("Bringing up the CYW43 Bluetooth controller");

    /* Powers up the chip if needed, then loads the WLAN and Bluetooth firmware */
    err = cyw43_bluetooth_hci_init();
    if (err) {
        LOG_ERR("Failed to bring up the CYW43 Bluetooth controller (%d)", err);
        hci_data->recv = NULL;
        return -EIO;
    }

    return 0;
}

static int hci_cyw43_close(const struct device *dev) {
    struct hci_cyw43_data *hci_data = dev->data;

    hci_data->recv = NULL;
    return 0;
}

static int hci_cyw43_setup(const struct device *dev, const struct bt_hci_setup_params *params) {
    struct net_buf *buf;
    bt_addr_t addr;

    if (!bt_addr_eq(&params->public_addr, BT_ADDR_ANY)) {
        bt_addr_copy(&addr, &params->public_addr);
    } else {
        uint8_t mac[6];

        /*
         * The controller's own address is only valid if it was programmed into
         * OTP, so like pico-sdk derive it from the WLAN MAC (which always is):
         * WLAN MAC + 1, stored little endian.
         */
        cyw43_hal_get_mac(0, mac);
        sys_memcpy_swap(addr.val, mac, sizeof(addr.val));
        addr.val[0]++;
    }

    buf = bt_hci_cmd_create(BT_HCI_OP_BCM_WRITE_BD_ADDR, sizeof(addr));
    if (buf == NULL) {
        return -ENOBUFS;
    }
    net_buf_add_mem(buf, &addr, sizeof(addr));

    return bt_hci_cmd_send_sync(BT_HCI_OP_BCM_WRITE_BD_ADDR, buf, NULL);
}

static DEVICE_API(bt_hci, hci_cyw43_api) = {
    .open = hci_cyw43_open,
    .close = hci_cyw43_close,
    .send = hci_cyw43_send,
    .setup = hci_cyw43_setup,
};

static struct hci_cyw43_data hci_cyw43_data;

DEVICE_DT_INST_DEFINE(0, NULL, NULL, &hci_cyw43_data, NULL, POST_KERNEL,
                      CONFIG_CYW43_GSPI_INIT_PRIORITY, &hci_cyw43_api);
