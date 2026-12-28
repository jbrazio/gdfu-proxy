// Host harness for tests/test_weak_link.py: the firmware's loop() on a fake clock, with a radio that
// needs time on air. Python plays the target and the app. Each event goes out as one line and the
// answer is a list of events to schedule, closed by ".":
//   out: T <end ms> <hex> frame sent | S <ms> <hex> STATUS | W <ms> wake-up
//   in:  R <start ms> <end ms> <hex> frame on air | C|D <ms> <hex> BLE write | W <ms> | Q quit
#include "gdfu_burst.h"
#include "gdfu_frame.h"
#include "gdfu_proxy_state.h"
#include "gdfu_radio_settings.h"
#include <array>
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

struct Event { char kind; uint32_t start; std::string data; };
static std::multimap<uint32_t, Event> events;
static uint32_t now_ms = 1000;
static uint32_t millis() { return now_ms; }
static void delay(uint32_t ms) { now_ms += ms; }

static std::string hex(const std::string &data) {
    std::string out;
    char digits[3];
    for (const char c : data) out += (snprintf(digits, sizeof(digits), "%02x", static_cast<uint8_t>(c)), digits);
    return out;
}
static void tell(char kind, uint32_t at, const std::string &data) {
    std::cout << kind << ' ' << at << ' ' << hex(data) << std::endl;
    std::string line;
    while (std::getline(std::cin, line) && line != ".") {
        std::istringstream in(line);
        Event event{};
        uint32_t when = 0;
        std::string digits;
        in >> event.kind;
        if (event.kind == 'Q') exit(0);
        if (event.kind == 'R') in >> event.start;
        in >> when >> digits;
        for (size_t i = 0; i < digits.size(); i += 2)
            event.data.push_back(static_cast<char>(std::stoi(digits.substr(i, 2), nullptr, 16)));
        events.emplace(when, event);
    }
    if (!std::cin) exit(1);
}

struct BLEServer {};
struct BLECharacteristic {
    std::string value;
    std::string getValue() const { return value; }
    void setValue(const uint8_t *data, size_t length) { value.assign(reinterpret_cast<const char *>(data), length); }
    void notify() { tell('S', now_ms, value); }
};
struct BLECharacteristicCallbacks { virtual void onWrite(BLECharacteristic *) {} };

#define DEBUG_SERIAL(...) ((void)0)
#define DEBUG_PRINTLN(...) ((void)0)
#define portMUX_TYPE int
#define portMUX_INITIALIZER_UNLOCKED 0
#define portENTER_CRITICAL(x) ((void)(x))
#define portEXIT_CRITICAL(x) ((void)(x))
#define RADIO_FAST_LINK 1
#define RADIO_STATUS_OK 0
#define RADIO_STATUS_CRC 2
#define RADIO_STATUS_BUSY 3

static uint32_t tx_end = 0;
static uint32_t rx_since = UINT32_MAX; // UINT32_MAX: not receiving
static std::string received;
static int fake_send(const uint8_t *data, size_t length, bool fast) {
    rx_since = UINT32_MAX;
    // 9 bytes of PHY framing at 80 kbit/s, after the 5 ms TCXO start of the old timing.
    tx_end = now_ms + (fast ? 1 : 6) + static_cast<uint32_t>((length + 9 + 9) / 10);
    tell('T', tx_end, std::string(reinterpret_cast<const char *>(data), length));
    return RADIO_STATUS_OK;
}
static int fake_listen() {
    received.clear();
    rx_since = now_ms;
    return RADIO_STATUS_OK;
}
static int fake_read(uint8_t *out, size_t capacity, size_t *length, int8_t *rssi) {
    assert(!received.empty() && received.size() <= capacity);
    memcpy(out, received.data(), *length = received.size());
    *rssi = -90;
    received.clear();
    rx_since = UINT32_MAX;
    return RADIO_STATUS_OK;
}
#define RADIO_SEND_START_EX(buf, len, fast) fake_send(buf, len, fast)
#define RADIO_SEND_POLL() (now_ms < tx_end ? RADIO_STATUS_BUSY : RADIO_STATUS_OK)
#define RADIO_START_RECEIVE() fake_listen()
#define RADIO_POLL_IRQ(irq) (*(irq) = !received.empty(), RADIO_STATUS_OK)
#define RADIO_READ_RECEIVED(buf, cap, len, rssi) fake_read(buf, cap, len, rssi)

static bool oledDirty = false;
static uint32_t errorCount = 0;
static uint64_t generate_session_id() { return 0xA1A2A3A4A5A6A7A8ull; }
static void serviceStandbyButton() {}
static void publishDiscovery() {}
static void updateOled() {}
static int reinitRadio(uint8_t) { return RADIO_STATUS_OK; }

// FIRMWARE_CODE

int main() {
    static CommandCallbacks command_impl;
    static DataCallbacks data_impl;
    BLECharacteristicCallbacks &command = command_impl, &data = data_impl;
    static BLECharacteristic status;
    pCharStatus = &status;
    deviceConnected = radioReady = true;
    gdfu_proxy_init(&proxy_state);
    tell('W', now_ms, "");
    for (;;) {
        while (!events.empty() && events.begin()->first <= now_ms) {
            const Event event = events.begin()->second;
            events.erase(events.begin());
            BLECharacteristic write{event.data};
            if (event.kind == 'C') command.onWrite(&write);
            else if (event.kind == 'D') data.onWrite(&write);
            else if (event.kind == 'W') tell('W', now_ms, "");
            else if (rx_since <= event.start) received = event.data; // else the receiver was off
        }
        loop();
    }
}
