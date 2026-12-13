#ifndef GDFU_BLE_NAME_H
#define GDFU_BLE_NAME_H

#include <stdint.h>

// "GDFU 0x" + 7 hex digits + NUL.
#define GDFU_BLE_NAME_SIZE 15

#ifdef __cplusplus
extern "C" {
#endif

// Writes "GDFU 0x<tag>", where <tag> is the first 7 lowercase hex digits of
// SHA-256 over the 6 address bytes, MSB first (AA:BB:CC:DD:EE:FF order). The
// Companion Bootloader and the app derive the same tag.
void gdfu_ble_name_format(char out[GDFU_BLE_NAME_SIZE], const uint8_t addr_msb_first[6]);

#ifdef __cplusplus
}
#endif

#endif
