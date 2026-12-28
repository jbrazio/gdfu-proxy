# Proxy specification

Implementation boundary of the ESP32 BLE↔RF bridge. Byte layouts: [BLE protocol](PROTOCOL_BLE.md) and [GDFU RF protocol](https://github.com/jbrazio/gdfu-bootloader/blob/master/docs/PROTOCOL_DFU_GFSK.md). Lifecycle overview: [Architecture](https://github.com/jbrazio/gdfu-bootloader/blob/master/docs/ARCHITECTURE.md).

## PlatformIO environment

`platformio.ini`:

- `heltec_v3_proxy`: board `heltec_wifi_lora_32_V3` (Heltec WiFi LoRa 32 V3: ESP32-S3 + SX1262), raw SX1262 backend.
- `heltec_wsl_v3_proxy`: same board definition and pins as `heltec_v3_proxy` (Heltec Wireless Stick Lite V3: ESP32-S3 + SX1262, no OLED). The proxy probes the SSD1306 at boot and runs headless when it does not answer.
- `lora32_v1_6_proxy`: board `ttgo-lora32-v1` (LILYGO TTGO LoRa32 V1.6: ESP32 + SX1276), raw SX1276 FSK backend. SX1276 RX bandwidth is the nearest supported 200 kHz on all profiles, not the SX1262 exact 187.2 kHz.
- `xiao_s3_wio_proxy`: board `seeed_xiao_esp32s3` with Wio-SX1262 radio.
- Matching debug environments are `heltec_v3_proxy_debug`, `heltec_wsl_v3_proxy_debug`, `lora32_v1_6_proxy_debug` and `xiao_s3_wio_proxy_debug`. CI builds the four release environments.
- All environments use platform `espressif32@6.5.0` and the Arduino framework. All support runtime selection of 433.175 MHz, 864.100 MHz and 915.000 MHz profiles. The radio hardware must support the selected band.
- Custom partition tables have a `spiffs`-labeled LittleFS data partition. `partitions.csv` is for Heltec and XIAO boards with 8 MB flash; `partitions_lora32.csv` is for TTGO boards with 4 MB flash.
- All builds use `-O2 -Wall -Wextra` and a 115200 baud serial monitor. On Heltec V3, USB CDC stays disabled so `Serial` reaches the CP210x bridge on UART0.

```sh
pio run            # build
pio run -t upload  # flash
```

## Responsibilities

- BLE GATT server advertising `GDFU 0xCDDEEFF`, also the OLED title (contract: [BLE protocol](PROTOCOL_BLE.md)).
- Raw SX1262 or SX1276 bridge, depending on the board (RF contract: [GDFU RF protocol](https://github.com/jbrazio/gdfu-bootloader/blob/master/docs/PROTOCOL_DFU_GFSK.md)).
- Target discovery, bounded queueing of BLE data, RF forwarding with one ACK per frame or per burst, retries and deadlines, LittleFS package cache, OLED diagnostics.

## Radio driver

`src/sx1262.cpp` is a raw SX1262 driver — no RadioLib — issuing the same command sequence as the target's HAL: pinned GFSK modulation (80 kbit/s, ±28 kHz, RX BW 187.2 kHz on all profiles), 32-bit preamble, sync word `0x13 0x37`, the mandatory TX modulation errata workaround (register `0x0889` bit 2), RX gain boost (`0x08AC = 0x96`), and a belt-and-braces re-assert of the configuration block. `CalibrateImage` covers the 430–440, 863–870 and 902–928 MHz bands; the profile byte selects 433.175, 864.100 or 915.000 MHz.

RF operation is nonblocking: `sx1262_send_start` arms a transmit, `sx1262_send_poll` reports completion, and `loop()` never sits inside a blocking RF wait.

## Target discovery

The proxy decodes beacons and caches them in a table of 16 entries with a 15 s TTL. Each entry keeps the beacon's board ID and capabilities, or 0 when an older bootloader sends none. For a target with a device key it also keeps the 16-byte challenge and the 4-byte key fingerprint. When the table is full, the oldest entry goes. `TARGET_DISCOVERY` is republished every second with each entry's remaining TTL, so a BLE read never exposes an expired snapshot. `TARGET_AUTH` gives the challenge and fingerprint of the selected target. The proxy builds its value when a client reads it. `loop()` writes the table and the BLE task reads it, so a spinlock (`beaconMux`) keeps one read from mixing two challenges.

The proxy has no key and does no cryptography. It relays the sealed `START` and `DATA` payloads of an authenticated update unchanged. It sends `SET_TX_POWER` only before the first `DATA`, because a target with a key refuses it later.

## Queue and RF window

The proxy queues at most 8 BLE chunks (`MAX_QUEUE_CHUNKS = 8`), 1,536 bytes at the 192-byte maximum chunk. When the queue is full, further `DATA_STREAM` writes are dropped and `STATUS` reports `BUSY`; an ACK pops every chunk its confirmed offset covers and frees space.

With a target on older firmware the RF side is stop-and-wait: one frame is in flight, and the next `DATA` frame goes out only after the previous one is acknowledged. When both ends support the fast link, the proxy sends up to 4 `DATA` frames back to back (`GDFU_WINDOW_FRAMES`) and the target ACKs the last one. Four is half the app's 8-chunk window, so the app refills one half of the queue while the other half is on air. Queue capacity and the RF in-flight window are separate limits.

### Fast link

SX1262 proxies only. The beacon tells the proxy whether a target supports the fast link. If it does, `SET_TX_POWER` carries a second byte that offers it, and the target's ACK says whether it agreed. For the rest of that session the proxy skips the 5 ms TCXO restart before each transmission, so it answers 3 ms after a frame instead of about 8 ms, and it sends `DATA` in bursts. Two frames of a burst are at least 1.3 ms apart on air (`GDFU_BURST_GAP_US`), because a target needs time to restart its receiver. The protocol minimum is 1 ms. Its TCXO now stays on outside sleep in every case, so it is ready to receive sooner even with older targets. With any other target, and on SX1276 boards, the link works as before. The bootloader's `docs/PROTOCOL_DFU_GFSK.md` has the full rules.

## Command chain and transfer control

`SELECT_TARGET` validates the requested target against the live beacon table. On `START_DFU` the proxy generates a random nonzero 64-bit session ID and runs the gated chain:

1. `START` — one transmission each second (`GDFU_START_ACK_TIMEOUT_MS`), up to 60 (`GDFU_START_MAX_TX`), then a last wait of 15 s (`GDFU_START_LAST_ACK_TIMEOUT_MS`). A weak link loses frames for many seconds in a row, so frequent tries are more likely to hit a good moment. The target ACKs only after it has erased its flash, about 9 s for 109 pages, and does not hear the tries sent during the erase. It ACKs a repeated `START` of the open session again without another erase. Each retry restarts the 30 s session timeout. A target that never answers gets all 60 and the chain ends with error 13 after about 75 s. The screen counts these tries as one error, and only if the last one fails. The estimated 16.7 s erase for a maximum `0xC4000` image is longer than the last wait, so it fits only if the target hears an earlier try.
2. `SET_TX_POWER` — forwards the configured TX power, plus the fast-link offer when the target announced it, one transmission each second (`GDFU_POWER_ACK_TIMEOUT_MS`), up to 25 (`GDFU_POWER_MAX_TX`). It shares the 30 s session timeout with the first `DATA`. If it fails after the `START` ACK, the proxy sends a best-effort `ABORT` so the target does not keep its session (and the raised power) until the idle timeout.
3. `STREAMING` is reported to BLE only after the `SET_TX_POWER` ACK; before that, init and data writes are dropped.
4. `DATA` — one frame, or a burst of up to 4 on the fast link, then 100 ms for the ACK (`GDFU_DATA_RETRY_TIMEOUT_MS`). A missing ACK resends the last frame. Forty transmissions without progress (`GDFU_DATA_MAX_TX`, about 5 s) report error 13, and the next round starts again from the oldest unconfirmed chunk. A DATA round trip takes under 15 ms, so a lost frame or ACK costs about 130 ms instead of 2 s. The target still uses `GDFU_DATA_ACK_TIMEOUT_MS` (2 s) for its own receive window.
5. `FINISH` — one transmission each second (`GDFU_FINISH_ACK_TIMEOUT_MS`), up to 10 (`GDFU_FINISH_MAX_TX`), then error 13. The session stays open until its timeout, so the app can send `FINISH_DFU` again. Success clears the transfer and returns to `IDLE`.

`ABORT` is accepted while a chain runs. It answers `BUSY` only until `loop()` picks up the previous command. Mid-chain it cancels the running chain and any in-flight RF op immediately, which is the recovery path for a stalled `START`. The RF `ABORT` uses a sequence number that no earlier frame of the session used, so a late ACK for a cancelled `DATA` or `START` frame cannot complete it. It waits 0.8 s per attempt, up to five total transmissions; a retry that reaches a target that has already closed the session gets a session `NACK`, which also ends it. `RESET_RADIO` reinitializes the radio. The session expires after 30 s without target traffic (error 4) and clears the transfer. Fifty consecutive RX restart failures trigger a full radio reinitialization to recover a wedged chip.

`TX_POWER` and `RADIO_CONFIG` writes answer `BUSY` (read value restored) while a command is pending or running or a session is active, because they reinitialize the radio and the target's session power is synced only once. A write that fails with error 2 or 13 also restores the read value. Radio settings (profile, TX power) persist in NVS namespace `radio`; invalid stored values are normalized to profile 1 / 10 dBm at boot.

## LittleFS package cache

File-management GATT operations run on a dedicated worker task (8 KiB stack) so deep LittleFS recursion cannot overflow the BLE stack; the GATT write blocks on a semaphore, so the documented "result ready when the write returns" holds. Package validation rules, error codes, and the cache-not-a-DFU-source rule: [BLE protocol](PROTOCOL_BLE.md). File commands answer `BUSY` while a DFU chain or stream is active.

## Display and diagnostics

A 128×64 SSD1306 panel over I2C shows the state machine and selected target, the RF line (frequency, bandwidth, bitrate), queue depth and error count, and a progress bar driven by confirmed bytes. Serial logging at 115200. The display is diagnostic only and is not part of any contract.

## Recovery

- `ABORT` over BLE cancels an active transfer or chain and returns the proxy to `IDLE`.
- If the proxy stops receiving target ACKs while beacons still arrive, power-cycle it (USB re-plug); the radio reinitializes on boot. This RX degradation after long uptime has been observed on hardware.
- A stale target session is cleared by the next fresh `START` chain; if the target stays deaf, re-enter GFSK DFU on the target before judging the link dead.
