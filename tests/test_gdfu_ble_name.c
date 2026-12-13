#include "gdfu_ble_name.h"

#include <stdio.h>
#include <string.h>

// Same vectors as the Companion Bootloader and the app: SHA-256 of the 6 address bytes.
static const struct {
  uint8_t addr[6];
  const char *name;
} vectors[] = {
  { { 0xF0, 0x0D, 0xCA, 0xFE, 0xBE, 0xEF }, "GDFU 0x6f90eba" },
  { { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 }, "GDFU 0xb0f66ad" },
  { { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF }, "GDFU 0xce8bee5" },
  { { 0x68, 0xEC, 0xC5, 0x8F, 0x97, 0x0A }, "GDFU 0x8a90e01" },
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
