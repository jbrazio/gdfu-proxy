#pragma once
#include "Arduino.h"
#define FSPI 0
#define MSBFIRST 1
#define SPI_MODE0 0
struct SPISettings { SPISettings(uint32_t, int, int) {} };
struct SPIClass {
    explicit SPIClass(int) {}
    void begin(uint8_t, uint8_t, uint8_t, uint8_t);
    void beginTransaction(const SPISettings &);
    void endTransaction();
    void writeBytes(uint8_t *, size_t);
    void transferBytes(const uint8_t *, uint8_t *, size_t);
};
