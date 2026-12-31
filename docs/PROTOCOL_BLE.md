# BLE protocol (app ↔ proxy)

GATT contract shared by the ESP32 proxy and the Companion Bootloader (`src/proxy/` in [gdfu-bootloader](https://github.com/jbrazio/gdfu-bootloader)). "Proxy" means both unless the text names one. The BLE link transports GDFU commands and data; it never rewrites RF frame fields ([GDFU RF protocol](https://github.com/jbrazio/gdfu-bootloader/blob/master/docs/PROTOCOL_DFU_GFSK.md)). ESP32 proxy behavior: [Proxy](PROXY_SPECS.md).

## Service

- Service UUID: `7e4c2a10-8b31-4f9d-a600-000000000000`
- Advertised name: `GDFU 0xCDDEEFF`, the last 7 hex digits of BLE address `AA:BB:CC:DD:EE:FF` in uppercase. Address `F0:0D:CA:FE:BE:EF` gives `GDFU 0xAFEBEEF`. The Companion Bootloader uses the same scheme on its advertised address. Release 2026.12.2 advertises `GDFU 0x<tag>`, 7 hex digits of SHA-256 over the address, and earlier releases advertise `GFSK DFU PROXY`. Clients should accept any `GDFU 0x` name and `GFSK DFU PROXY`.
- Requested MTU: 247. Clients must negotiate an MTU that fits each write in one packet. The Companion Bootloader rejects prepared (long) writes.
- All multibyte values are big-endian unless stated otherwise.

UUIDs share the `7e4c2a10-8b31-4f9d-a600-00000000xxxx` base, reserved by domain:

| Domain | Range |
|---|---|
| Core | `0001`–`000f` |
| Radio | `0010`–`001f` |
| Discovery | `0020`–`002f` |
| DFU transport | `0030`–`003f` |
| File management (optional, ESP32 proxy only) | `0040`–`004f` |

## Implementation differences

| Part | ESP32 proxy | Companion Bootloader |
|---|---|---|
| `VERSION_CAPS` firmware bytes | Always 1.0.0 | Release version, year modulo 256 |
| `RADIO_CONFIG`, `TX_POWER` | Saved, and restored at boot | Not saved. Each start uses profile 1 and 10 dBm |
| `START_DFU` payload above 192 bytes | `ERROR` with `last_error` 5 | The attribute holds 193 bytes including the opcode, so the BLE stack can refuse the write before the proxy sees it |
| `FINISH_DFU` flags | Forwarded since `2026.12.1` | Forwarded since `2026.12.4-rc4`. Earlier releases ignore them |
| `REBOOT_TO_APP` | Ignored | Since `2026.12.4-rc3` |
| File management | Yes | The characteristics do not exist |
| Fast link to the target | SX1262 boards only | Yes |

To find the proxy version, read `RELEASE_VERSION`. Do not use `VERSION_CAPS` for this.

## Characteristics

| UUID | Name | Properties | Format / semantics |
|---|---|---|---|
| `...0001` | `VERSION_CAPS` | Read | `[proto_ver:1][proxy_fw_ver:3][profiles_mask:2][max_ble_chunk:2]`. Both proxies report protocol 1, mask `0x0007` (profiles 1 to 3) and max chunk 192. `proxy_fw_ver` does not identify the release: the ESP32 proxy always sends 1.0.0, and the Companion Bootloader sends its release version with the year modulo 256, so 2026.12.4 reads as 234.12.4. Use `RELEASE_VERSION`. |
| `...0002` | `RELEASE_VERSION` | Read | UTF-8 release string: `YYYY.M.K` for releases, `YYYY.M.K-rcN-<short-git-hash>` for release candidates, suffixed `-dirty` when built from a dirty tree. |
| `...0010` | `RADIO_CONFIG` | Read, Write | `[profile:1][freq_hz:4][tx_power_dbm:1][bitrate_bps:4][dev_hz:4][rx_bw_hz:4]` (18 bytes). Writes honor the profile byte only; it must be `1`, `2` or `3`, and the radio reinitializes on the new profile. Other bytes are ignored. The ESP32 proxy saves the profile. The Companion Bootloader does not, and starts on profile 1. An invalid profile gives error 2 and a failed radio start gives error 13. After either error, the proxy restores the read value to the active setting. While a command is pending or running or a session is active, the proxy rejects the write with status `BUSY` and restores the read value. |
| `...0011` | `TX_POWER` | Read, Write | One signed dBm byte, 10–22 inclusive. An out-of-range write, or one that is not 1 byte long, is rejected (status error 2) and the read value is restored. A valid write reinitializes the radio. The ESP32 proxy saves the value. The Companion Bootloader does not, and starts at 10 dBm. If the radio does not start, the proxy returns to the old power, restores the read value and reports error 13. While a command is pending or running or a session is active the write is rejected with status `BUSY` and the read value is restored. |
| `...0020` | `TARGET_DISCOVERY` | Read, Notify | `[count:1] + count × [target_id:4][profile:1][rssi:1 signed][ttl_s:2] + count × [board_id:1] + count × [caps:1]`, up to 16 entries. An entry lives for 15 s after its last beacon. The trailing board IDs come from the beacon payload. 0 means unknown, and the bootloader's `docs/PROTOCOL_DFU_GFSK.md` lists the rest. The capabilities also come from the beacon payload: bit 0 (`0x01`) is the fast link, bit 1 (`0x02`) means the target has a device key and accepts only authenticated updates, and bit 2 (`0x04`) means the bootloader supports device keys, with or without a key set. A target that supports keys but has none sends `0x04` without `0x02`. Older bootloaders do not set bit 2. It is information only: bit 1 alone tells whether an update must be authenticated. The proxy copies the byte unchanged, including bits it does not know. Older proxies omit the capabilities, or both trailers, so readers check the length: `1 + count × 9` bytes hold the board IDs and `1 + count × 10` hold both. A full table is 161 bytes. With an MTU of 148 to 163, a notification of a full table loses only the capabilities, and a read still returns the whole value. Republished every second so per-entry TTLs stay current without a new beacon. |
| `...0021` | `TARGET_AUTH` | Read | `[target_id:4][caps:1][challenge:16][fingerprint:4]` (25 bytes), from the last beacon of the selected target. Challenge and fingerprint are zero for a target without capability bit `0x02`. All 25 bytes are zero with no target selected, or when the target's last beacon is older than 15 s. The value is current at each read. Check that `target_id` is the target you selected. Older proxies do not have this characteristic, and `VERSION_CAPS` does not announce it, so look for the UUID. |
| `...0030` | `COMMAND` | Write | `[cmd:1][payload…]` — DFU transport commands below. |
| `...0031` | `DATA_STREAM` | Write, Write Without Response | Raw firmware chunks up to 192 bytes: the init packet first, then the image bytes. The proxy forwards each chunk unchanged, including the 8-byte tag at the end of a sealed chunk. Backpressure is signaled through `STATUS`. |
| `...0032` | `STATUS` | Read, Notify | `[state:1][accepted_bytes:4][confirmed_bytes:4][last_error:1][ack_rssi:1 signed]` (11 bytes). `ack_rssi` is the RSSI in dBm of the last `ACK` or `NACK` from the target. 0 means none, and real readings are -1 or lower. It resets on a successful `SELECT_TARGET`, on `START_DFU` and on disconnect. ESP32 proxies before `2026.11.1` send 10 bytes, without `ack_rssi`. |
| `...0040` | `FILE_COMMAND` (optional) | Write | `[cmd:1][payload…]` — file-management commands below. |
| `...0041` | `FILE_DATA` (optional) | Read, Write | Write: upload chunk `[offset:4][1..160 bytes]`. Read: result of the last `LIST_ENTRY` or `DOWNLOAD_READ`. |
| `...0042` | `FILE_STATUS` (optional) | Read | `[op:1][last_error:1][transferred:4][total:4]`; `op` 0 = idle, 1 = upload, 2 = download. |
| `...0043` | `FILE_STORAGE` (optional) | Read | `[total_bytes:4][used_bytes:4][file_count:2]`. |

## DFU transport commands

| Cmd | Name | Payload | Behavior |
|---:|---|---|---|
| `01` | `SELECT_TARGET` | `[target_id:4]` | Selects a discovered target that is still live (TTL check). Proxy returns to `IDLE` ready state. An unknown or expired target, or an active session, answers error 3. |
| `02` | `START_DFU` | `[dfu_start_packet:16]` optional, or 36 bytes for an authenticated update | Sends GDFU `START` over RF. The payload is the packed little-endian Nordic `dfu_start_packet_t` (`[update_mode:1][padding:3][sd_size:4][bl_size:4][app_size:4]`); `update_mode` is `0x04` with the application size, or `0x01` (SoftDevice) or `0x03` (SoftDevice and bootloader) with application size zero. Current targets refuse `0x02` (bootloader only) with error 8. The sum of the three sizes drives the proxy's progress bar. For a target with a device key, the app adds flags, a nonce and a tag after the 16 bytes (the [authenticated transfer specification](https://github.com/jbrazio/gdfu-bootloader/issues/78) has the layout). The proxy forwards the payload unchanged. If omitted, the proxy substitutes its own application-only probe payload. A payload above 192 bytes answers error 5 on the ESP32 proxy; the Companion Bootloader's BLE stack can refuse the write first. Without a selected target, or with a session already active, the answer is error 3. |
| `03` | `ABORT` | none | Cancels the active session or command chain and returns the proxy to `IDLE`. Accepted even while another chain is running. With no target selected, the proxy reports `IDLE` without an RF frame. |
| `04` | `RESET_RADIO` | none | Reinitializes the radio and clears the transfer, without an RF `ABORT` to the target. Reports `IDLE`, or `ERROR` if the radio does not start. |
| `05` | `FINISH_DFU` | optional 1 byte flags | Sends GDFU `FINISH` over RF: postvalidation and activation on the target. Flags bit 0 lets the target activate a bootloader without the GFSK marker (a deliberate downgrade, for example to OTAFIX); the proxy forwards nonzero flags as the 1-byte `FINISH` payload. The ESP32 proxy forwards them since `2026.12.1` and the Companion Bootloader since `2026.12.4-rc4`. Earlier releases ignore the flags and send an empty `FINISH`, so clients must check `RELEASE_VERSION` before they rely on bit 0. |
| `06` | `REBOOT_TO_APP` | none | Companion Bootloader only, since `2026.12.4-rc3`: leaves the bootloader and starts the companion's installed application. It does not touch the selected RF target. Accepted only when no command is pending or running and no session is active; otherwise `BUSY`, and further `COMMAND`, `RADIO_CONFIG` and `TX_POWER` writes answer `BUSY` until the reset. The bootloader waits about 100 ms for the write response, disconnects, sleeps the radio and resets, at most 1 s after the write. With no valid application the board comes back in the Companion Bootloader. The ESP32 proxy ignores this opcode. |

One command chain runs at a time. A `COMMAND` write while a chain is active answers `BUSY` (the single command slot is occupied). `ABORT` is the exception and interrupts a running chain. Any command, `ABORT` included, answers `BUSY` in the short time before the proxy picks up the previous one, so clients should retry an `ABORT` that does not lead to `IDLE`. `START_DFU` and `ABORT` report `BUSY` when accepted. `RESET_RADIO` and `FINISH_DFU` report nothing until they end.

| RF frame | ACK window per attempt | Maximum transmissions |
|---|---|---|
| `START` | 1 s, and 15 s after the last one, because the target erases flash before it acknowledges | 60, about 75 s in total, then error 13 |
| `SET_TX_POWER` | 1 s | 25, about 25 s in total, then error 13 |
| `DATA` | 100 ms | 40 without progress, about 5 s, then error 13. The proxy keeps the chunks and starts again |
| `FINISH` | 1 s | 10, about 10 s in total, then error 13. The session stays open, so the client can send `FINISH_DFU` again |
| `ABORT` from the client | 0.8 s | 5, so the proxy reports `IDLE` within about 4 s |

A `NACK` ends a control command at once, with no more attempts, and its code goes in `last_error`. A session with no `ACK` from the target for 30 s ends with error 4. Each `START` retry restarts this timeout.

The proxy forgets the selected target after an `ABORT`, a successful `FINISH_DFU`, a `RESET_RADIO`, a failed `START` or `SET_TX_POWER`, a session timeout or a disconnect. Send `SELECT_TARGET` again before the next `START_DFU`.

## Status

| State | Meaning |
|---:|---|
| `0x01` | `IDLE` |
| `0x02` | `BUSY` (command chain running, or flow-control active) |
| `0x03` | `STREAMING` (normal data delivery) |
| `0x04` | `ERROR` (`last_error` carries the GDFU error code from [GDFU RF protocol](https://github.com/jbrazio/gdfu-bootloader/blob/master/docs/PROTOCOL_DFU_GFSK.md)) |

`last_error` is the target's `NACK` code or one of the proxy's own codes: 2 invalid profile or TX power, 3 no valid target for the command, 4 session timeout, 5 oversized `START_DFU`, 13 radio failure, no ACK, or a dropped `DATA_STREAM` write. An `ERROR` after `RESET_RADIO` carries 0. Code 16 comes from a target with a device key. It means that authentication is necessary or failed. After `START_DFU`, it also means that this `START` erased nothing.

`STREAMING` is reported only after the target acknowledges the RF `SET_TX_POWER` frame; before that, the proxy drops init and data writes without a status change.

### Accepted versus confirmed bytes

`STATUS` carries two separate counts. `accepted_bytes` counts bytes the proxy buffered from `DATA_STREAM`. `confirmed_bytes` counts bytes the target has acknowledged over RF. Only `confirmed_bytes` describes data the target holds; the app must drive its flow window on `confirmed_bytes` and must never treat accepted bytes as delivered. In an authenticated update both counts include the 8-byte tag of each chunk, so an app that shows image progress subtracts them. The bar on the proxy's own screen does not, and runs about 4 % ahead.

### Backpressure

The proxy queues at most 8 firmware chunks — 1,536 bytes at the 192-byte maximum chunk. While the queue is full, `STATUS` reports `BUSY`, additional `DATA_STREAM` writes are dropped with `last_error` 13, and the state returns to `STREAMING` once an RF ACK frees space. The RF side has one frame in flight, or a burst of up to 4 when both ends support the fast link; queue capacity and the RF window are separate limits. Apps keep at most 8 chunks unconfirmed, as they do today, so the proxy can send one burst while the next one arrives.

## File management

This group is optional. The ESP32 proxy has it. The Companion Bootloader does not register characteristics `...0040` to `...0043`, so clients must treat their absence as a proxy without storage.

The proxy exposes a LittleFS partition (label `spiffs`, 4.75 MiB, or 2.06 MiB on boards with 4 MB flash) as a managed cache of firmware ZIP packages. Stored packages are **not an internal DFU source**: the DFU transport never reads them, and the app still streams the selected package over `DATA_STREAM`.

Every operation completes inside its GATT write: after a `FILE_COMMAND` or `FILE_DATA` write returns, read `FILE_STATUS` for the result (and `FILE_DATA` for list/download payloads). `last_error` is sticky until the next command — except `UPLOAD_FINISH`, which keeps chunk errors visible — so a failure in any chunk of a write-without-response sequence is reported. File commands answer `BUSY` while a DFU chain or stream is active (file I/O never overlaps a DFU session). One upload or download runs at a time. Everything in progress is aborted on BLE disconnect.

Names are 1–63 characters of `[A-Za-z0-9._-]`, must not start with `.`, and must end in `.zip` (extension match is case-insensitive).

| Cmd | Name | Payload | Result |
|---:|---|---|---|
| 1 | `LIST_ENTRY` | `[index:2]` | `FILE_DATA` = `[present:1][size:4][name]`; `present=0` ends the list |
| 2 | `UPLOAD_BEGIN` | `[size:4][crc32:4][replace:1][name_len:1][name]` | Opens a temporary file. Fails `NO_SPACE` unless the file fits (4 KiB block rounding plus 3 reserve blocks), `EXISTS` when the name exists and `replace=0` |
| 3 | `UPLOAD_FINISH` | none | Verifies length and IEEE CRC-32, validates the package, then attempts to rename the temporary file over the destination |
| 4 | `UPLOAD_ABORT` | none | Deletes the temporary file |
| 5 | `DELETE` | `[name_len:1][name]` | Removes a stored package |
| 6 | `DOWNLOAD_BEGIN` | `[name_len:1][name]` | `FILE_STATUS.total` becomes the file size |
| 7 | `DOWNLOAD_READ` | `[offset:4][len:1]` (1–160) | `FILE_DATA` = bytes (shorter at end of file) |
| 8 | `DOWNLOAD_END` | none | Closes the download |

Upload chunks must arrive in order (`offset` equals bytes received so far, 1–160 bytes each). An empty or over-160-byte chunk sets `COMMAND` (1); a wrong offset or bytes extending beyond the declared upload size set `OFFSET` (8). Either failure requires the upload to restart.

File error codes (`FILE_STATUS.last_error`): 1 `COMMAND`, 2 `BUSY`, 3 `NAME`, 4 `NO_SPACE`, 5 `EXISTS`, 6 `NOT_FOUND`, 7 `IO`, 8 `OFFSET`, 9 `CRC`, 10 `INCOMPLETE`, 11 `NO_UPLOAD`, 12 `PACKAGE` (uploaded file is not a supported GFSK firmware package; this domain is separate from the DFU/RF status codes).

Replacing a file needs room for the new copy while the old one still exists; if it does not fit, delete the old file first.

## Firmware package rules

`UPLOAD_FINISH` stores an upload only when the completed archive is a supported GFSK package; otherwise it deletes the temporary file and returns `PACKAGE` (12). A package must:

- be a structurally valid ZIP with exactly three entries: `manifest.json` plus the two files named by `dat_file` and `bin_file` in one image section: `manifest.application`, `manifest.softdevice_bootloader`, `manifest.softdevice` or `manifest.bootloader`. No duplicates, no extra entries;
- use distinct `dat_file` and `bin_file` names, neither equal to `manifest.json`, each a plain JSON string (no escapes) of at most 63 bytes, matched byte for byte against the entry names;
- carry all three entries stored (ZIP method 0);
- declare `device_type: 82` in that section's `init_packet_data`, with `device_revision: 65535` for an application or `52840` (the nRF52840 unlock value) for a SoftDevice/bootloader section;
- have non-empty `.dat` and `.bin` entries;
- have a manifest `firmware_crc16` equal to the Nordic CRC-16/CCITT-FALSE over the exact `.bin` bytes.

Validation runs in the file worker with fixed-size buffers: no extraction, no inflation, no whole-file allocation, no dependencies. After validation, the proxy first calls `LittleFS.rename` on the temporary and destination paths. If that fails while the destination exists, it deletes the destination and retries the rename. This fallback is not atomic: if the retry fails, the old destination has already been lost and the temporary file is deleted.

## Disconnect behavior

A BLE disconnect restarts advertising. On the ESP32 proxy it also aborts any file upload or download.

The proxy drops a command that is still pending. With no session active, it clears the transfer state (queue, byte counters, selected target) at once. With a session active, it first sends an RF `ABORT` so the target does not wait for its own timeout. This `ABORT` waits 10 s per attempt, and the 30 s session timeout limits the total. Until it ends, a client that reconnects gets `BUSY` for every command except `ABORT`, which replaces it with the shorter client `ABORT`. If the target misses every `ABORT`, its session ends on its own 30 s timeout.

After `REBOOT_TO_APP` the Companion Bootloader closes the link itself. A client should wait for that disconnect rather than disconnecting first: a write response only confirms delivery, so a bootloader that does not know the opcode, or that answered `BUSY`, keeps the link up and stays in the bootloader.

## Security

The BLE link is unauthenticated: any client in range can connect and drive the proxy. A target with a device key accepts an update only from an app that has the same key. The proxy has no key and checks no tags.

The device key does not protect the packages stored on an ESP32 proxy. Anyone in Bluetooth range can replace a stored package with another valid one, and an owner who copies it to the phone and installs it sends that firmware with a valid key.

CRCs and random IDs give integrity and isolation only — see the trust boundary in [GDFU RF protocol](https://github.com/jbrazio/gdfu-bootloader/blob/master/docs/PROTOCOL_DFU_GFSK.md).
