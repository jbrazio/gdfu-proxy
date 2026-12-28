# GDFU Proxy

GDFU Proxy lets the GDFU app send firmware to a supported radio over a radio link. It runs on a separate ESP32 board. The app connects to this board through Bluetooth Low Energy, also called BLE.

The radio that receives the update is the **target**. It needs a GDFU target bootloader, a small program that starts before the radio firmware and installs updates. DFU means Device Firmware Update.

```text
GDFU app → Bluetooth → ESP32 proxy → Radio link → Target
```

## Choose A or B

- **A. Use a standalone proxy.** Follow this guide to install GDFU Proxy on a separate ESP32 radio board. This option can store firmware packages on the board.
- **B. Use your personal radio.** Install the special [GDFU Companion Bootloader](https://github.com/jbrazio/gdfu-bootloader/blob/dev/README.md#companion-bootloader) on a compatible personal radio. Start it in companion DFU mode to use it as the proxy. A normal reset starts its installed firmware. It does not store packages, so the app sends each package from the phone or computer.

The Heltec T114 is hardware-tested for option B. See the [Companion Bootloader board list](https://github.com/jbrazio/gdfu-bootloader/blob/dev/README.md#companion-bootloader) for build-tested boards and installation instructions. One companion image supports the 433, 868 and 915 MHz profiles, but the radio hardware and antenna must support the selected band.

With either option, the target still needs its own GDFU target bootloader. Installing software only on the proxy does not prepare the target.

## Supported and tested firmware

GDFU supports firmware updates for [MeshCore LusoFW](https://github.com/Meshcore-Portugal/lusofw), [official MeshCore from meshcore.io](https://meshcore.io/), [ZephCore](https://github.com/liquidraver/ZephCore) and [Meshtastic](https://meshtastic.org/).

Choose a compatible package for the target's exact board and role. Testing these firmware families does not mean that every board or release has been tested. A successful software build does not confirm that radio updates work on a board.

## Before you start

For a standalone proxy, you need an ESP32 board from the [hardware list](#supported-hardware), an antenna for its frequency band, a USB data cable and a computer. You also need the GDFU app for Android or iOS and a supported target radio.

Back up existing firmware and configuration before you flash a board. Installing proxy firmware replaces the ESP32's existing application. Keep both radios powered during updates and follow local radio regulations.

<a id="installation"></a>

## Step 1. Install the standalone proxy

1. Check the exact board model in the [hardware list](#supported-hardware).
2. Open the [meshcore.pt firmware installer](https://www.meshcore.pt/en/tools/flasher) and select your board.
3. If the installer offers **GDFU Proxy**, select it and follow the prompts to install the firmware. Connect the correct antenna before you use the radio, then reset the board to start GDFU Proxy.

The installer currently offers GDFU Proxy for Heltec V3 and the board listed there as LilyGo LoRa32 V2.1 1.6. Hardware validation and availability in the installer are separate. If your board has no GDFU Proxy option, use the manual method below.

### Manual installation

1. Check the exact board model in the [hardware list](#supported-hardware).
2. Download its firmware from [GDFU Proxy releases](https://github.com/jbrazio/gdfu-proxy/releases). Do not use an image for a different board.
3. For an initial installation, choose `<board>-<version>-merged.bin`. It contains the ESP32 bootloader, partition table and proxy application.
4. Connect the board to the computer with a USB data cable. Use the board's USB download mode if the flashing tool cannot connect.
5. Install the image at address `0x0` with `esptool.py`. Use the chip type and command for your board in [Build and flash](#build-and-flash). Replace `<version>` with the downloaded version and select the correct serial port if needed.
6. Connect the correct antenna before you use the radio. Reset the board to start GDFU Proxy.

The smaller `<board>-<version>.bin` file contains only the proxy application. Use it at `0x10000` only if the matching bootloader and partition table are already installed. Do not write it at `0x0`.

To build from source instead, follow [Build and flash](#build-and-flash).

## Step 2. Prepare the target

1. Check the [target hardware list](https://github.com/jbrazio/gdfu-bootloader/blob/dev/README.md#supported-hardware) and back up the target's configuration.
2. Connect the target to the computer by USB and open the [meshcore.pt bootloader flasher](https://www.meshcore.pt/en/tools/bootloader).
3. Select the exact board and its GDFU target bootloader. Target packages use the `repeater` name. Do not choose the Companion Bootloader for the target.
4. Choose the frequency band for the hardware and local regulations. Note it for the app's radio profile setting.
5. Follow the flasher prompts. If a matching image or installation method is not available, use the [bootloader installation instructions](https://github.com/jbrazio/gdfu-bootloader/blob/dev/README.md#installation). A blank nRF52840 target needs SWD installation.
6. If installation erased the target's firmware, install compatible firmware before normal use. The [meshcore.pt firmware flasher](https://www.meshcore.pt/en/tools/flasher) is separate from the bootloader flasher.

You normally do this once. Read the [bootloader update warnings](https://github.com/jbrazio/gdfu-bootloader/blob/dev/README.md#updating-an-installed-bootloader) before changing an installed bootloader.

<a id="setup"></a>

## Step 3. Connect the app

1. Power the proxy and enable Bluetooth on the phone or computer that runs GDFU.
2. Open GDFU and allow the requested Bluetooth permissions.
3. Scan for proxies in the app and select yours. The name starts with `GDFU 0x`. Boards with an OLED show the same name on the screen.
4. Connect from within GDFU, then select the radio profile that matches the target bootloader.

> **Android with an ESP32 proxy:** If Android shows a Bluetooth pairing request while connecting in GDFU, cancel the pairing request. Then continue in GDFU. Accepting the request can leave GDFU connected without radio-profile controls or discovered targets.

Keep the app within Bluetooth range of the proxy. The proxy communicates with the target over the radio link. The normal MeshCore or Meshtastic channel does not set the GDFU profile.

## Step 4. Discover and update a target

1. Put the target into radio DFU mode using its board's bootloader instructions. USB DFU mode is different.
2. In GDFU, select **Discover targets**, then select the correct target. Check its board model.
3. Choose a compatible firmware package from the app's library or import a Nordic DFU ZIP package. Keep its `manifest.json`, `.dat` and `.bin` files together in the ZIP.
4. Check the board and role, read any warnings, and start the update.
5. Keep the app connected and both radios powered. Wait for the result, then check that the target starts the expected firmware.

If discovery fails, check power, antennas, DFU mode and the matching radio profiles. Start with the proxy close to the target. GDFU uses its own GFSK link, not mesh routing. Other mesh nodes do not forward the update.

## Proxy functions

- BLE advertising as `GDFU 0x` and the last 7 hex digits of the BLE address, e.g. `GDFU 0xAFEBEEF` for `F0:0D:CA:FE:BE:EF`. The OLED title shows the same name. The service has target discovery and DFU control, data, and status characteristics.
- Configurable radio profile and TX power, persisted across restarts.
- Local firmware-package storage in LittleFS with BLE file management.
- OLED display showing link state, transfer progress, and the last error.
- Deep-sleep standby by holding the user button (GPIO0) for 3 seconds.

<a id="supported-hardware"></a>

## Supported hardware

| Board | Radio | PlatformIO environment | Validation |
| --- | --- | --- | --- |
| Heltec WiFi LoRa 32 V3 | SX1262 | `heltec_v3_proxy`, default | Hardware-validated |
| Heltec Wireless Stick Lite V3 | SX1262 | `heltec_wsl_v3_proxy` | Hardware-validated |
| TTGO LoRa32 V1.6 | SX1276 | `lora32_v1_6_proxy` | Hardware-validated |
| Seeed XIAO ESP32S3 & Wio-SX1262 Kit with 3D case | SX1262 | `xiao_s3_wio_proxy` | Hardware-validated |

The XIAO kit has no display. Hold the Wio-SX1262 user button for three seconds to enter standby. If you wire an SSD1306 OLED to D4 and D5, for example through the XIAO Expansion Board, the firmware drives it.

### Radio profiles

| Profile ID | Frequency | Default |
| --- | --- | --- |
| `1` | 433.175 MHz | Yes |
| `2` | 864.1 MHz | No |
| `3` | 915 MHz | No |

All profiles use GFSK at 80 kbps, 28 kHz deviation, 187.2 kHz RX bandwidth, and a 32-bit preamble. Select the proxy profile from GDFU Application; the target bootloader must be built for the same profile. Use a board and antenna suitable for the selected frequency and observe local radio regulations.

## Technical reference

- [BLE protocol](docs/PROTOCOL_BLE.md).
- [GDFU RF protocol](https://github.com/jbrazio/gdfu-bootloader/blob/dev/docs/PROTOCOL_DFU_GFSK.md).

<a id="ble-interface"></a>

### BLE interface

The proxy advertises the service UUID `7e4c2a10-8b31-4f9d-a600-000000000000`. Characteristics share the prefix `7e4c2a10-8b31-4f9d-a600-`; their final 12 hexadecimal digits identify these groups:

| Group | UUID suffixes | Purpose |
| --- | --- | --- |
| Core | `000000000001`, `000000000002` | Protocol capabilities and release version |
| Radio | `000000000010`, `000000000011` | Radio configuration and TX power |
| Discovery | `000000000020`, `000000000021` | Discovered targets, and the challenge of a protected target |
| DFU transport | `000000000030` to `000000000032` | Commands, firmware data, and session status |
| File management | `000000000040` to `000000000043` | File commands, upload data, status, and storage capacity |

See [GATT callbacks and payload handling](src/main.cpp), [file-management rules](src/gdfu_file.h), [session state](src/gdfu_proxy_state.h), and [radio settings](src/gdfu_radio_settings.h). See the application's [BLE client and parsers](https://github.com/jbrazio/gdfu/blob/master/lib/bluetooth.ts) for the corresponding client code.

For the radio side, see the [frame definitions](src/gdfu_frame.h), [radio configuration](src/gdfu_config.h), and the target bootloader's [protocol implementation](https://github.com/jbrazio/gdfu-bootloader/tree/dev/src/radio).

## Development

### Build and flash

Requires [PlatformIO](https://platformio.org/):

```bash
pio run                                        # Heltec V3
pio run -e heltec_wsl_v3_proxy                  # Heltec Wireless Stick Lite V3
pio run -e lora32_v1_6_proxy                    # TTGO LoRa32 V1.6
pio run -e xiao_s3_wio_proxy                    # XIAO ESP32S3 & Wio-SX1262
pio run -e heltec_v3_proxy -t upload -t monitor
```

Debug builds append `_debug` to the environment name, for example `heltec_v3_proxy_debug`. Build configuration is in [platformio.ini](platformio.ini).

Release assets per board:

- `<board>-<version>.bin` contains the application. Flash it at `0x10000` if the matching bootloader and partition table are already installed.
- `<board>-<version>-merged.bin` contains the bootloader, partition table, and application. Flash it at `0x0` on a blank chip.

```bash
esptool.py --chip esp32s3 write_flash 0x0 heltec_v3_proxy-<version>-merged.bin # Heltec V3
esptool.py --chip esp32s3 write_flash 0x0 heltec_wsl_v3_proxy-<version>-merged.bin # Heltec WSL V3
esptool.py --chip esp32 write_flash 0x0 lora32_v1_6_proxy-<version>-merged.bin # TTGO LoRa32
esptool.py --chip esp32s3 write_flash 0x0 xiao_s3_wio_proxy-<version>-merged.bin # XIAO ESP32S3 & Wio-SX1262
```

Replace `<version>` with the downloaded release version.

### Testing

Hardware acceptance tests are in `tests/hardware/`. Run them manually with a proxy and target connected, for example `python3 tests/hardware/test_end_to_end_ota.py`.

To test a weak link, flash a second Heltec V3 as a scripted radio with `pio run -e bench_modem -t upload` and install `pyserial`.
`python3 tests/weak_link.py <serial port> <proxy MAC> --outage DATA@50:21` then acts as a target that loses every frame for 21 s, halfway through the image.

Run host-side unit tests without hardware:

```bash
cc -Isrc tests/test_gdfu_file.c src/gdfu_file.c src/gdfu_frame.c -o /tmp/gdfu-file-test && /tmp/gdfu-file-test
cc -Isrc tests/test_gdfu_proxy_state.c src/gdfu_proxy_state.c src/gdfu_frame.c -o /tmp/gdfu-proxy-state-test && /tmp/gdfu-proxy-state-test
cc -Isrc tests/test_gdfu_radio_settings.c src/gdfu_radio_settings.c -o /tmp/gdfu-radio-settings-test && /tmp/gdfu-radio-settings-test
c++ tests/test_oled_schedule.cpp -o /tmp/gdfu-oled-test && /tmp/gdfu-oled-test
c++ tests/test_standby_button.cpp -o /tmp/gdfu-standby-test && /tmp/gdfu-standby-test
python3 -m unittest discover -s tests -p 'test_*.py'
```

`tests/test-vectors.json` is a copy of the canonical GDFU codec vectors in [gdfu-bootloader](https://github.com/jbrazio/gdfu-bootloader/blob/dev/tests/test-vectors.json). Keep it identical. If it changes in this repository, open an issue in gdfu-bootloader and in [gdfu](https://github.com/jbrazio/gdfu) so they can update their copies.

To test the complete update path, connect GDFU Application over BLE, confirm radio settings and target discovery, then transfer a compatible package to a target running GDFU Bootloader. Host tests do not validate BLE or radio behaviour on hardware.

## Licensing

Copyright (c) 2026 João Brázio. Licensed under the GNU General Public License v3.0 (GPL-3.0-only). See [LICENSE](LICENSE). This repository does not include third-party library source code. Firmware images link the PlatformIO `espressif32` framework. The Arduino-ESP32 core uses LGPL-2.1-or-later, while ESP-IDF and the bundled ESP32 BLE library use Apache-2.0.
