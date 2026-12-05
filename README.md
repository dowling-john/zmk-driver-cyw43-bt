# zmk-cyw43-bt

Bluetooth support for the **Raspberry Pi Pico W** in [ZMK](https://zmk.dev).

The Pico W's CYW43439 radio doesn't expose Bluetooth HCI on a UART. Its HCI
traffic goes through ring buffers inside the WLAN chip, reached over the same
PIO-driven half-duplex SPI ("gSPI") bus that Wi-Fi uses. Upstream Zephyr has no
driver for this, so this module provides one, together with a
`rpi_pico/rp2040/w/zmk` board target.

## What's in here

| Path | Purpose |
| --- | --- |
| `drivers/cyw43/cyw43_zephyr.c` | Zephyr port of the georgerobotics `cyw43-driver`: locking, timing, pins, host-wake IRQ and poll thread |
| `drivers/cyw43/cyw43_bus_pio_spi.c` | gSPI register and bulk access over Zephyr's `raspberrypi,pico-spi-pio` driver |
| `drivers/cyw43/hci_cyw43.c` | Zephyr Bluetooth HCI driver (`infineon,cyw43-bt-hci`) |
| `drivers/entropy/entropy_rp2040_rosc.c` | RP2040 ring-oscillator entropy source. Zephyr 4.1 doesn't provide one, and without it pairing keys would come from Zephyr's insecure timer-based test RNG. It seeds a CTR-DRBG. |
| `boards/raspberrypi/rpi_pico_w` | ZMK board variant `rpi_pico/rp2040/w/zmk` with USB and BLE enabled |

It builds on:

* [`georgerobotics/cyw43-driver`](https://github.com/georgerobotics/cyw43-driver) v1.0.4, fetched by this module's `west.yml`. This supplies the chip driver, the WLAN firmware and the Bluetooth patch firmware.
* `cybt_shared_bus` from `hal_rpi_pico`, which Zephyr already pulls in. This is pico-sdk's Bluetooth shared-bus transport.

No Wi-Fi or networking stack is built. The WLAN firmware is still loaded,
because the Bluetooth core can only be reached through it.

## Using it from a zmk-config

`config/west.yml`:

```yaml
manifest:
  remotes:
    - name: zmkfirmware
      url-base: https://github.com/zmkfirmware
    - name: <you>
      url-base: https://github.com/<you>
  projects:
    - name: zmk
      remote: zmkfirmware
      revision: main
      import: app/west.yml
    - name: zmk-cyw43-bt
      remote: <you>
      revision: main
      import: west.yml # pulls in cyw43-driver
  self:
    path: config
```

`build.yaml`:

```yaml
include:
  - board: rpi_pico/rp2040/w/zmk
    shield: <your shield>
```

## Licensing

`cyw43-driver` and its firmware blobs are licensed by Raspberry Pi for use with
RP2040 and other Raspberry Pi silicon only (see its `LICENSE.RP`). That's why
they are fetched with west rather than copied into this module. Each source
file states its own license: the port code is Apache-2.0 or BSD-3-Clause, and
the board files are MIT.

## Status and known limitations

* Bring-up on real hardware is still in progress. Please report pairing and reconnection results.
* The Bluetooth public address is set to the WLAN MAC + 1 (read from the chip's OTP), the same as pico-sdk does.
* Power: the CYW43439 stays powered whenever BLE is enabled. The gSPI bus sleeps after about 2.5 s of inactivity, but expect noticeably higher idle current than an nRF52840. ZMK's deep sleep (`CONFIG_ZMK_SLEEP`) isn't supported on RP2040.
* The gSPI clock is 10 MHz. If you see bus errors, try lowering `spi-max-frequency` on the `cyw43` node.
