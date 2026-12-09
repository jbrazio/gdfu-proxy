# ESP32-S3 N16R8 + DX-LR30 proxy

Custom board port using the wiring of the working MeshCore DX-LR30 companion.
A prototype completed an application update over BLE and GFSK; the serial trace
includes the final FINISH acknowledgement. A second update was reported successful.
Range, power-loss recovery and filesystem retention have not been qualified.

| Signal | ESP32-S3 GPIO |
| --- | ---: |
| SCK | 5 |
| MOSI | 6 |
| MISO | 3 |
| NSS | 7 |
| RESET | 8 |
| BUSY | 15 |
| DIO1 | 16 |
| RXEN | 10 |
| TXEN | 11 |
| Optional SSD1306 SDA | 18 |
| Optional SSD1306 SCL | 17 |
| BOOT / standby button | 0 |

The DX-LR30 stays on its existing external supply; no radio power-enable GPIO
is assigned. TXEN and RXEN are active high and never enabled together. The
driver disables both on standby, sleep and failed operations; TXEN remains
asserted while an asynchronous transmission is in progress. DIO2 RF switching
and DIO3 TCXO control are disabled. The keyboard is not used by this firmware.

The board has 16 MB flash and 8 MB PSRAM. The proxy uses the upstream 8 MB
partition layout within that flash: application at `0x10000`, LittleFS at
`0x340000` (4.75 MiB). Remaining flash is unused. USB CDC is enabled.

## Build

```powershell
pio run -e esp32s3_dxlr30_proxy
pio run -e esp32s3_dxlr30_proxy_debug
```

Select this board explicitly with `-e esp32s3_dxlr30_proxy`. The debug environment
enables serial diagnostics at 115200 baud. No COM port is hard-coded.

Outputs under `.pio/build/<environment>/`:

- `firmware.bin`: application image, offset `0x10000` with matching partitions.
- `firmware-merged.bin`: ESP32 bootloader, partitions and application, offset `0x0`.
- `firmware.elf`: symbols for inspection.

Installing this firmware replaces the MeshCore companion role on this ESP32.
Keep its original firmware/configuration if you intend to restore that role.

## Connect and verify

1. Use the existing wiring and supply. Check the correct USB port before upload.
2. Flash the debug environment using PlatformIO's upload task when ready.
3. Check radio initialization in the serial monitor; the optional OLED also
   shows state. Hold GPIO0 for three seconds for standby; reset to restart.
4. Connect GDFU Application to **GFSK DFU PROXY**. The upstream BLE UUIDs and
   protocol are unchanged; the app need not know which module the proxy uses.
5. Confirm **profile 2, 864.100 MHz GFSK**, matching the adapted nRF bootloader.
   This is the default for fresh proxy settings. A previously saved valid
   profile takes precedence. TX power defaults to 10 dBm at the SX1262;
   this is not a calibrated DX-LR30 module output-power measurement.
6. Put the nRF repeater into GDFU and check its beacon before any transfer.
   Select its own application-only DFU ZIP, not the ESP32 binary or a generic
   ProMicro bootloader. The new nRF board ID 8 may appear without a known name
   until the app's board catalogue is updated.

The successful trace included three isolated DATA retries. It did not trigger
the reset after two consecutive failures, so that recovery path has host-test
coverage but is not yet demonstrated on hardware. Test ExtraFS retention and
power-loss recovery separately before unattended deployment.
