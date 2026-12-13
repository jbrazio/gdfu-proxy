#include "gdfu_ble_name.h"

void gdfu_ble_name_format(char out[GDFU_BLE_NAME_SIZE], const uint8_t addr_msb_first[6])
{
  static const char prefix[] = "GDFU 0x";
  static const char hex[] = "0123456789ABCDEF";
  char *p = out;
  for (const char *s = prefix; *s; ++s) *p++ = *s;
  // Last 7 hex digits: the low nibble of the third byte, then the 3
  // device-specific bytes. The rest of the vendor (OUI) bytes is dropped.
  *p++ = hex[addr_msb_first[2] & 0xF];
  for (int i = 3; i < 6; ++i) {
    *p++ = hex[addr_msb_first[i] >> 4];
    *p++ = hex[addr_msb_first[i] & 0xF];
  }
  *p = '\0';
}
