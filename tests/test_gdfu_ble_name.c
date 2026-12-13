#include "gdfu_ble_name.h"

#include <stdio.h>
#include <string.h>

// Same vectors as the Companion Bootloader: the last 7 hex digits of the address.
static const struct {
  uint8_t addr[6];
  const char *name;
} vectors[] = {
  { { 0xF0, 0x0D, 0xCA, 0xFE, 0xBE, 0xEF }, "GDFU 0xAFEBEEF" },
  { { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 }, "GDFU 0x0000000" },
  { { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF }, "GDFU 0xFFFFFFF" },
  { { 0x68, 0xEC, 0xC5, 0x8F, 0x97, 0x0A }, "GDFU 0x58F970A" },
};

int main(void)
{
  int failures = 0;
  for (size_t i = 0; i < sizeof(vectors) / sizeof(vectors[0]); ++i) {
    char name[GDFU_BLE_NAME_SIZE];
    memset(name, 'x', sizeof(name));
    gdfu_ble_name_format(name, vectors[i].addr);
    if (strcmp(name, vectors[i].name) != 0) {
      printf("FAIL: vector %zu: got \"%s\", want \"%s\"\n", i, name, vectors[i].name);
      ++failures;
    }
  }
  return failures != 0;
}
