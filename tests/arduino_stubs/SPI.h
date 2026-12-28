#pragma once
#include "Arduino.h"

#define FSPI 0
#define MSBFIRST 1
#define SPI_MODE0 0

struct SPISettings { SPISettings(uint32_t, int, int) {} };
struct SPIClass {
    explicit SPIClass(int) {}
    void begin(int, int, int, int) {}
    void beginTransaction(const SPISettings &) {}
    void endTransaction() {}
    void writeBytes(const uint8_t *data, uint32_t length); // the test's SX1262 model
    void transferBytes(const uint8_t *data, uint8_t *out, uint32_t length);
};
