# Changelog

All notable changes to this project are documented in this file. Format inspired by [Keep a Changelog](https://keepachangelog.com/en/1.1.0/); versions follow CalVer `YYYY.M.K`, with `-rcN` for release candidates.

## [2026.12.4] - 2026-12-31

### Added

- Support for targets protected with a device key. The app can now see which targets need authenticated updates and seal the firmware for them. The key stays in the app and the target; the proxy only relays. Targets without a key, and released apps, work as before.

- Fast link with bootloaders that announce it in their beacon. The proxy keeps the radio's TCXO running, replies 3 ms after a frame instead of about 8 ms, and sends data in bursts of 4 frames with one ACK. A 424 KB application streams in about 61 s instead of 100 s. SX1262 boards only. Older bootloaders get the old link.

### Changed

- Updates start more reliably on a weak link. The proxy now sends `START` every second, up to 60 times, instead of 5 times 15 s apart. The total stays at about 75 s, and the target still erases its flash only once per session. Works with every released bootloader. Use app 2026.12.79 or later: older apps stop waiting after 25 s and give up sooner during the transfer. The error counter on the screen counts an unanswered `START` once, not once per try.

- Lost frames right after `START` and at the end of an update are repaired sooner. The proxy now sends `SET_TX_POWER` every second, up to 25 times, instead of every 10 s, and `FINISH` every second, up to 10 times, instead of every 2 s. Works with every released bootloader.

- Firmware updates are faster on a lossy link. When a data frame or its ACK is lost, the proxy resends after 100 ms instead of 2 s, and tries up to 40 times (about 5 s) before reporting an error. Works with every released bootloader.

### Fixed

- A second target waiting in range no longer delays an update. On SX1262 boards, a frame from another target stopped the receiver until the proxy sent the command again. `START` then took 15 to 30 s instead of about 8 s.

- The proxy no longer stops with a session error after 30 s when a target doesn't answer `START`. It keeps trying for the full time.

- After a failed `RADIO_CONFIG` or `TX_POWER` write, reading the setting returns the value in use instead of the rejected one.

- A command still waiting when the BLE client disconnects no longer runs afterwards.

- The proxy no longer sends a stale DATA frame if a BLE disconnect clears the queue before a burst starts.

- The 915 MHz profile now uses its own RX bandwidth for radio setup, BLE configuration and the OLED. DATA debug logs now count each frame transmission separately from control retries.

- An `ABORT` from the app during streaming now reaches the target. The proxy used to drop it, so the target stayed in the old session and didn't show up in discovery for 30 s. A late ACK for a cancelled data frame can no longer pass for the target's answer to the `ABORT`, and a lost `ABORT` is resent up to five times within about 4 s. A second `ABORT`, such as "Try again" right after a cancel, no longer stops those resends.

- SX1262 boards now calibrate image rejection for the right band on the 433 MHz and 868 MHz profiles. A bench test at 433 MHz showed no significant change in reception.

## [2026.12.3] - 2026-12-13

### Changed

- The proxy now advertises over BLE as `GDFU 0x` followed by the last 7 hex digits of its BLE address, instead of a SHA-256 tag. For example, address `F0:0D:CA:FE:BE:EF` gives `GDFU 0xAFEBEEF`. The OLED title shows the same name instead of `GFSK DFU PROXY`. The Companion Bootloader uses the same scheme.

## [2026.12.2] - 2026-12-13

### Changed

- The proxy now advertises over BLE as `GDFU 0x<tag>` instead of `GFSK DFU PROXY`, so you can tell several proxies apart in a scan. `<tag>` is the first 7 hex digits of the SHA-256 of its BLE address, e.g. `GDFU 0x6f90eba`. The Companion Bootloader uses the same scheme. The OLED title stays `GFSK DFU PROXY`.

## [2026.12.1] - 2026-12-09

### Added

- `FINISH_DFU` takes an optional flags byte. Bit 0 lets the target activate a bootloader that is not a GFSK build, for example a downgrade to OTAFIX. Older apps send no flags and keep the current behaviour.

## [2026.11.3] - 2026-11-29

### Added

- The proxy now stores and flashes SoftDevice and bootloader packages over GFSK, and the progress bar counts the whole image. The target needs a bootloader that supports these updates.
- Target discovery now reports the board ID that newer bootloaders send. Older apps ignore it. Targets on older bootloaders report board 0, unknown.
- New 915 MHz radio profile (profile 3). It uses the same GFSK settings as the 433 and 868 profiles. Only the frequency differs. `VERSION_CAPS` now reports profile mask `0x0007`.

## [2026.11.2] - 2026-11-28

### Added

- Proxy storage accepts packages whatever `.dat` and `.bin` file names their `manifest.json` gives, so ZephCore and other renamed packages work.
- Five-second boot splash with the proxy name, firmware version and `by kasvoton * meshcore.pt` credit.
- TTGO LoRa32 V1.6 (SX1276) proxy target.
- Heltec Wireless Stick Lite V3 (SX1262) proxy target, `heltec_wsl_v3_proxy`. The board has no display. The proxy runs without one, and an SSD1306 wired to GPIO17 (SDA) and GPIO18 (SCL) still works.
- Seeed XIAO ESP32S3 & Wio-SX1262 Kit with 3D case proxy target, `xiao_s3_wio_proxy`.
- DFU status notifications carry an 11th byte: gFSK RSSI (dBm, signed) of the last ACK/NACK from the selected target, 0 until one arrives (real readings clamp to <= -1). Reset on target select, START_DFU and BLE disconnect. Apps that accept >= 10 bytes ignore it.
- Release assets include `<board>-<version>-merged.bin` (bootloader + partitions + app, flash at `0x0`).

### Removed

- `.zip` release assets; download the `.bin` (OTA app) or `-merged.bin` (blank chip) instead.

### Fixed

- SX1262 gFSK RX bandwidth is now 187.2 kHz as documented. It was 117.3 kHz, narrower than the 80 kbps / 28 kHz signal.
- Heltec V3 target signal strength now reports RSSI instead of a constant -1 dBm.
- OLED `ERR` counter resets when a new upload starts (START_DFU) instead of accumulating across sessions.
- BLE task and `loop()` queue handoff is now lock-protected (`portMUX_TYPE`); an unlocked push during `shift()` could duplicate one chunk and drop the next, surfacing as a CRC16 NACK at FINISH.
- OLED shows the last error even after the app's cleanup ABORT clears `last_error`; the latch clears on the next START_DFU.

### Changed

- Versions are `YYYY.M.K` for releases and `YYYY.M.K-rcN-<hash>` for pre-releases, for example `2026.11.1-rc1-a1b2c3d`. Pre-releases come from `dev`, releases from `master`.
- gFSK link is now 80 kbps / 28 kHz deviation / 187.2 kHz RX bandwidth on both profiles (was 100 kbps / 50 kHz, 234.3 kHz RX on 433 MHz); bootloader and proxy must match.
