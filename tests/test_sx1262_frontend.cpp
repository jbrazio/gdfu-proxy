#include <cassert>
#include <cstdio>
#include <cstring>
#include "Arduino.h"
#include "SPI.h"
#include "sx1262.h"

#ifndef SX1262_PIN_RXEN
#define SX1262_PIN_RXEN SX1262_PIN_NC
#endif
#ifndef SX1262_PIN_TXEN
#define SX1262_PIN_TXEN SX1262_PIN_NC
#endif
#ifndef SX1262_DIO3_AS_TCXO
#define SX1262_DIO3_AS_TCXO 1
#endif
#ifndef SX1262_DIO2_AS_RF_SWITCH
#define SX1262_DIO2_AS_RF_SWITCH 1
#endif

static int pins[64];
static bool busy, fail_after_buffer, first_write;
static uint8_t command, rx_length = 4;
static uint16_t irq;
static int tcxo_count, dio2 = -1;

static void check_off() {
    if (SX1262_PIN_TXEN != SX1262_PIN_NC) assert(pins[SX1262_PIN_TXEN] == LOW);
    if (SX1262_PIN_RXEN != SX1262_PIN_NC) assert(pins[SX1262_PIN_RXEN] == LOW);
}
void pinMode(uint8_t pin, int) { assert(pin < 64); }
void digitalWrite(uint8_t pin, int value) {
    assert(pin < 64);
    pins[pin] = value;
    if (SX1262_PIN_RXEN != SX1262_PIN_NC && SX1262_PIN_TXEN != SX1262_PIN_NC)
        assert(!(pins[SX1262_PIN_RXEN] && pins[SX1262_PIN_TXEN]));
}
int digitalRead(uint8_t pin) { return pin == 15 ? (busy ? HIGH : LOW) : pins[pin]; }
uint32_t micros() { static uint32_t t; return ++t; }
void delay(uint32_t) {}
void SPIClass::begin(uint8_t sck, uint8_t miso, uint8_t mosi, uint8_t cs) {
    assert(sck == 5 && miso == 3 && mosi == 6 && cs == 7);
    check_off();
}
void SPIClass::beginTransaction(const SPISettings &) { first_write = true; }
void SPIClass::endTransaction() {}
void SPIClass::writeBytes(uint8_t *data, size_t length) {
    if (!first_write) return;
    first_write = false;
    assert(length > 0);
    command = data[0];
    if (command == 0x97) tcxo_count++;
    if (command == 0x9D) dio2 = data[1];
    if (command == 0x83) {
        if (SX1262_PIN_TXEN != SX1262_PIN_NC) assert(pins[SX1262_PIN_TXEN] == HIGH);
        if (SX1262_PIN_RXEN != SX1262_PIN_NC) assert(pins[SX1262_PIN_RXEN] == LOW);
    }
    if (command == 0x82) {
        if (SX1262_PIN_RXEN != SX1262_PIN_NC) assert(pins[SX1262_PIN_RXEN] == HIGH);
        if (SX1262_PIN_TXEN != SX1262_PIN_NC) assert(pins[SX1262_PIN_TXEN] == LOW);
    }
    if (command == 0x0E && fail_after_buffer) busy = true;
}
void SPIClass::transferBytes(const uint8_t *, uint8_t *data, size_t length) {
    std::memset(data, 0, length);
    if (command == 0x12) { data[1] = static_cast<uint8_t>(irq >> 8); data[2] = static_cast<uint8_t>(irq); }
    if (command == 0x13) data[1] = rx_length;
    if (command == 0x1E) std::memset(data + 1, 0xA5, length - 1);
    if (command == 0x14) data[2] = 120;
}
int main() {
    const SX1262Config config = {{7, 8, 15, 16, 5, 6, 3}, 864100000, 187200, 10};
    sx1262_set_config(config);
    assert(sx1262_init() == SX1262_OK);
    assert(tcxo_count == SX1262_DIO3_AS_TCXO);
    assert(dio2 == SX1262_DIO2_AS_RF_SWITCH);
    check_off();
    uint8_t bytes[8] = {};
    assert(sx1262_start_receive() == SX1262_OK);
    assert(sx1262_send_start(bytes, sizeof(bytes)) == SX1262_OK);
    irq = 0;
    assert(sx1262_send_poll() == SX1262_ERR_BUSY);
    if (SX1262_PIN_TXEN != SX1262_PIN_NC) assert(pins[SX1262_PIN_TXEN] == HIGH);
    irq = 1;
    assert(sx1262_send_poll() == SX1262_OK);
    check_off();
    assert(sx1262_send_start(bytes, sizeof(bytes)) == SX1262_OK);
    irq = 0x200;
    assert(sx1262_send_poll() == SX1262_ERR_TIMEOUT);
    check_off();
    fail_after_buffer = true;
    assert(sx1262_send_start(bytes, sizeof(bytes)) == SX1262_ERR_SPI);
    check_off();
    busy = fail_after_buffer = false;
    assert(sx1262_send_start(bytes, sizeof(bytes)) == SX1262_OK);
    busy = true;
    assert(sx1262_send_poll() == SX1262_ERR_SPI);
    check_off();
    assert(sx1262_start_receive() != SX1262_OK);
    check_off();
    busy = false;
    assert(sx1262_start_receive() == SX1262_OK);
    irq = 2;
    size_t received = 0;
    int8_t rssi = 0;
    assert(sx1262_read_received(bytes, sizeof(bytes), &received, &rssi) == SX1262_OK);
    assert(received == 4 && bytes[0] == 0xA5 && rssi == -60);
    check_off();
    assert(sx1262_start_receive() == SX1262_OK);
    irq = 0x40;
    assert(sx1262_read_received(bytes, sizeof(bytes), &received, &rssi) == SX1262_ERR_CRC);
    check_off();
    assert(sx1262_send_start(bytes, sizeof(bytes)) == SX1262_OK);
    assert(sx1262_start_receive() == SX1262_OK); // cancellation of an in-flight TX
    assert(sx1262_sleep() == SX1262_OK);
    check_off();
    std::puts("SX1262 front-end tests passed");
}
