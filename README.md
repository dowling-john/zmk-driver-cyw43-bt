# zmk-driver-cyw43-bt

[![Build](https://github.com/dowling-john/zmk-driver-cyw43-bt/actions/workflows/build.yml/badge.svg)](https://github.com/dowling-john/zmk-driver-cyw43-bt/actions/workflows/build.yml)
[![Lint](https://github.com/dowling-john/zmk-driver-cyw43-bt/actions/workflows/lint.yml/badge.svg)](https://github.com/dowling-john/zmk-driver-cyw43-bt/actions/workflows/lint.yml)
[![Unit tests](https://github.com/dowling-john/zmk-driver-cyw43-bt/actions/workflows/test.yml/badge.svg)](https://github.com/dowling-john/zmk-driver-cyw43-bt/actions/workflows/test.yml)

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
| `src/settings_recover.c` | Erases the settings storage at boot if it holds data from other firmware |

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
    - name: dowling-john
      url-base: https://github.com/dowling-john
  projects:
    - name: zmk
      remote: zmkfirmware
      revision: main
      import: app/west.yml
    - name: zmk-driver-cyw43-bt
      remote: dowling-john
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
they are fetched with west rather than copied into this module.

This module is licensed under Apache-2.0 (see `LICENSE`), except where a file
states otherwise: the board files are MIT, and code derived from pico-sdk is
BSD-3-Clause.

## Status and known limitations

* Tested on a Pico W with macOS: advertises, pairs (LE Secure Connections), types over Bluetooth and reconnects after a power cycle. Split keyboards and other hosts haven't been tried yet; please report results.
* A Pico W that previously ran other firmware (e.g. MicroPython) can have leftover data where ZMK keeps its settings, which stops settings storage from mounting. The board erases that area automatically on the first boot when this happens (`CONFIG_RPI_PICO_W_SETTINGS_RECOVER`, on by default), and logs a warning.
* The Bluetooth public address is set to the WLAN MAC + 1 (read from the chip's OTP), the same as pico-sdk does.
* Power: the CYW43439 stays powered whenever BLE is enabled. The gSPI bus sleeps after about 2.5 s of inactivity, but expect noticeably higher idle current than an nRF52840. ZMK's deep sleep (`CONFIG_ZMK_SLEEP`) isn't supported on RP2040.
* The gSPI clock is 10 MHz. If you see bus errors, try lowering `spi-max-frequency` on the `cyw43` node.

## Development

CI builds every configuration in `test-config/build.yaml` (default, debug
logging, split central and peripheral, settings recovery off, settings reset)
against ZMK `main`, on every push and pull request and nightly to catch
upstream changes. The `.uf2` files are attached to each run. `test-config/` is
a minimal zmk-config with a two-key test shield; add a line to its
`build.yaml` to cover a new Kconfig option.

Unit tests live in `tests/` and run on `native_sim`, with the radio and the
cyw43-driver faked:

| Test | Covers |
| --- | --- |
| `tests/drivers/cyw43/bus` | gSPI command encoding, the half duplex transfer layout, response padding on the backplane function, waiting for the WLAN FIFO, sharing the data pin with the host wake interrupt, and the power up sequence |
| `tests/drivers/cyw43/hci` | HCI packet framing in both directions, dropped and malformed packets, buffer ownership, the cyw43 lock (including giving it up while waiting for a buffer), and the Bluetooth address set up in `setup()` |
| `tests/drivers/entropy/von_neumann` | Debiasing of the ring oscillator bits, and giving up instead of hanging if the oscillator is stuck |
| `tests/settings_recover/logic` | Every failure path of the settings recovery |
| `tests/settings_recover/nvs` | Recovery from a settings partition full of other data, against the real NVS and settings code |

To run them, from the top of a west workspace (for example one made with
`west init -l test-config` and `west update`; this needs Linux, so use ZMK's
`zmkfirmware/zmk-build-arm` container on a Mac):

```sh
path/to/zmk-driver-cyw43-bt/scripts/run-unit-tests.sh
```

They also work with twister, given its Python dependencies.

Formatting, SPDX headers and the `cyw43-driver` pin (which `test-config/west.yml`
repeats) are checked with [pre-commit](https://pre-commit.com):

```sh
pip install pre-commit
pre-commit install          # run the checks on every commit
pre-commit run --all-files  # or run them once
```
