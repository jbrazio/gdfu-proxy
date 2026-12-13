#ifndef GDFU_BLE_NAME_H
#define GDFU_BLE_NAME_H

#include <stdint.h>

// "GDFU 0x" + 7 hex digits + NUL.
#define GDFU_BLE_NAME_SIZE 15

#ifdef __cplusplus
extern "C" {
#endif

// Writes "GDFU 0xCDDEEFF" from address AA:BB:CC:DD:EE:FF (given MSB first): the
// last 7 hex digits in uppercase. Used as the
// advertised name and the OLED title. The Companion Bootloader names itself the same way.
void gdfu_ble_name_format(char out[GDFU_BLE_NAME_SIZE], const uint8_t addr_msb_first[6]);

#ifdef __cplusplus
}
#endif

#endif
