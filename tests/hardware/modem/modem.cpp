// Scripted GDFU radio for tests/weak_link.py: a Heltec V3 that sends and receives raw frames.
//   in:  T <hex> | F <hex>      send with old or fast timing
//   out: R <us> <rssi> <hex>    frame received        E <text>  error
#include <Arduino.h>
#include "gdfu_config.h"
#include "sx1262.h"

static int digit(char c) { return c <= '9' ? c - '0' : (c | 32) - 'a' + 10; }

static void sendLine(const String &line) {
    uint8_t frame[255];
    size_t length = 0;
    for (size_t i = 2; i + 1 < line.length() && length < sizeof(frame); i += 2)
        frame[length++] = static_cast<uint8_t>(digit(line[i]) << 4 | digit(line[i + 1]));
    int state = sx1262_send_start_ex(frame, length, line[0] == 'F');
    const uint32_t start = millis();
    while (state == SX1262_OK && (state = sx1262_send_poll()) == SX1262_ERR_BUSY && millis() - start < 200)
        state = SX1262_OK;
    if (state != SX1262_OK) Serial.printf("E send %d\n", state);
    sx1262_start_receive();
}

void setup() {
    Serial.setRxBufferSize(2048);
    Serial.setTxBufferSize(8192);
    Serial.begin(921600);
    sx1262_set_config({{8, SX1262_PIN_NC, 13, 14, 9, 10, 11}, GDFU_FREQUENCY_HZ, GDFU_RX_BANDWIDTH_HZ, GDFU_MIN_TX_POWER_DBM});
    if (const int state = sx1262_init()) Serial.printf("E init %d\n", state);
    sx1262_start_receive();
}

void loop() {
    static String line;
    while (Serial.available()) {
        const char c = static_cast<char>(Serial.read());
        if (c != '\n') line += c;
        else sendLine(line), line = "";
    }
    uint16_t irq = 0;
    if (sx1262_poll_irq(&irq) != SX1262_OK || irq == 0) return;
    uint8_t frame[256];
    size_t length = 0;
    int8_t rssi = 0;
    const uint32_t at = micros();
    const int state = sx1262_read_received(frame, sizeof(frame), &length, &rssi);
    sx1262_start_receive();
    if (state != SX1262_OK) return;
    Serial.printf("R %u %d ", static_cast<unsigned>(at), rssi);
    for (size_t i = 0; i < length; ++i) Serial.printf("%02x", frame[i]);
    Serial.println();
}
