// Host harness for the whole relay path (issue #63): BLE writes go into the
// firmware callbacks, loop() runs, and a scripted target answers on a fake radio.
#include "gdfu_burst.h"
#include "gdfu_frame.h"
#include "gdfu_proxy_state.h"
#include "gdfu_radio_settings.h"
#include <array>
#include <cassert>
#include <cstdio>
#include <cstring>
#include <functional>
#include <string>
#include <vector>

struct BLEServer {};
struct BLECharacteristic {
    std::string value;
    std::string getValue() const { return value; }
    void setValue(const uint8_t *data, size_t length) { value.assign(reinterpret_cast<const char *>(data), length); }
    void notify() {}
};
struct BLECharacteristicCallbacks { virtual void onWrite(BLECharacteristic *) {} };

#define DEBUG_SERIAL(...) ((void)0)
#define DEBUG_PRINTLN(...) ((void)0)
#define portMUX_TYPE int
#define portMUX_INITIALIZER_UNLOCKED 0
#define portENTER_CRITICAL(x) ((void)(++*(x)))
#define portEXIT_CRITICAL(x) ((void)(--*(x)))
#define RADIO_FAST_LINK 1
#define RADIO_STATUS_OK 0
#define RADIO_STATUS_CRC 2
#define RADIO_STATUS_BUSY 3

static uint32_t now_ms = 1000;
static uint32_t millis() { return now_ms; }
static void delay(uint32_t ms) { now_ms += ms; }

// Fake radio. The target sees each frame and may queue one reply.
static std::vector<gdfu_frame_t> sent;
static std::vector<std::string> sent_raw;
static std::vector<std::vector<uint8_t>> air;
static std::function<void(const gdfu_frame_t &)> target;
static int fake_send(const uint8_t *data, size_t length) {
    gdfu_frame_t frame;
    assert(gdfu_frame_decode(data, length, &frame));
    sent.push_back(frame);
    sent_raw.emplace_back(reinterpret_cast<const char *>(data), length);
    target(frame);
    return RADIO_STATUS_OK;
}
static int fake_read(uint8_t *out, size_t capacity, size_t *length, int8_t *rssi) {
    assert(!air.empty() && air.front().size() <= capacity);
    memcpy(out, air.front().data(), air.front().size());
    *length = air.front().size();
    *rssi = -60;
    air.erase(air.begin());
    return RADIO_STATUS_OK;
}
#define RADIO_SEND_START_EX(buf, len, fast) fake_send(buf, len)
#define RADIO_SEND_POLL() RADIO_STATUS_OK
#define RADIO_START_RECEIVE() RADIO_STATUS_OK
#define RADIO_POLL_IRQ(irq) (*(irq) = !air.empty(), RADIO_STATUS_OK)
#define RADIO_READ_RECEIVED(buf, cap, len, rssi) fake_read(buf, cap, len, rssi)

static bool oledDirty = false;
static uint32_t errorCount = 0;
static uint64_t generate_session_id() { return 0xA1A2A3A4A5A6A7A8ull; }
static void serviceStandbyButton() {}
static void publishDiscovery() {}
static void updateOled() {}
static int reinitRadio(uint8_t) { return RADIO_STATUS_OK; }

// FIRMWARE_CODE

static constexpr uint32_t TARGET = 0x01020304u;
static CommandCallbacks command_impl;
static DataCallbacks data_impl;
static BLECharacteristic status_char;

static std::string pattern(size_t length, uint8_t seed) {
    std::string out;
    for (size_t i = 0; i < length; ++i) out.push_back(static_cast<char>(seed + i * 7));
    return out;
}
static std::string payload_of(const gdfu_frame_t &f) { return {reinterpret_cast<const char *>(f.payload), f.length}; }
static void write(BLECharacteristicCallbacks &callbacks, const std::string &value) {
    BLECharacteristic c{value};
    callbacks.onWrite(&c);
}
static void run(uint32_t ms) { for (const uint32_t end = now_ms + ms; now_ms < end;) loop(); }
static uint8_t state() { return static_cast<uint8_t>(status_char.value[0]); }
static uint8_t last_error() { return static_cast<uint8_t>(status_char.value[9]); }
static uint32_t confirmed() { return readU32(reinterpret_cast<const uint8_t *>(&status_char.value[5])); }

static void reply(const gdfu_frame_t &to, gdfu_packet_type_t type, uint32_t offset, const std::string &payload = "") {
    gdfu_frame_t frame{};
    frame.type = type;
    frame.profile = to.profile;
    frame.target_id = to.target_id;
    frame.session_id = to.session_id;
    frame.sequence = to.sequence;
    frame.offset = offset;
    frame.length = static_cast<uint16_t>(payload.size());
    memcpy(frame.payload, payload.data(), payload.size());
    std::vector<uint8_t> raw(GDFU_MAX_FRAME_SIZE);
    size_t length = 0;
    assert(gdfu_frame_encode(&frame, raw.data(), raw.size(), &length));
    raw.resize(length);
    air.push_back(raw);
}

static uint32_t received = 0; // target's confirmed offset
static bool target_fast = false;
static void good_target(const gdfu_frame_t &frame) {
    if (frame.type == GDFU_PKT_START) received = 0;
    if (frame.type == GDFU_PKT_DATA) {
        assert(frame.offset == received);
        received += frame.length;
        if (frame.flags & GDFU_FLAG_MORE) return;
    }
    const bool caps = target_fast && frame.type == GDFU_PKT_SET_TX_POWER;
    reply(frame, GDFU_PKT_ACK, received, caps ? std::string(1, GDFU_CAP_FAST_LINK) : "");
}

static void begin(const std::string &beacon) {
    clearTransfer();
    sent.clear();
    air.clear();
    target = good_target;
    gdfu_proxy_init(&proxy_state);
    gdfu_proxy_on_beacon(&proxy_state, TARGET, active_profile, reinterpret_cast<const uint8_t *>(beacon.data()),
                         beacon.size(), -60, now_ms);
    write(command_impl, std::string("\x01\x01\x02\x03\x04", 5));
    assert(state() == STATUS_IDLE && last_error() == 0);
}

// A complete update. Checks every frame on air against the BLE writes.
static void update(const std::string &beacon, const std::string &start, const std::vector<std::string> &chunks,
                   bool fast) {
    target_fast = fast;
    begin(beacon);
    write(command_impl, "\x02" + start);
    run(50);
    assert(state() == STATUS_STREAMING);
    uint32_t total = 0;
    for (const std::string &chunk : chunks) {
        write(data_impl, chunk);
        total += static_cast<uint32_t>(chunk.size());
    }
    run(200);
    assert(queueCount == 0 && confirmed() == total);
    write(command_impl, "\x05");
    run(50);
    assert(state() == STATUS_IDLE && last_error() == 0 && proxy_state.phase == GDFU_PROXY_IDLE);

    assert(sent.size() == chunks.size() + 3);
    for (size_t i = 0; i < sent.size(); ++i) {
        assert(sent[i].target_id == TARGET && sent[i].session_id == generate_session_id());
        assert(sent[i].sequence == i && sent[i].profile == active_profile);
        printf("  type=%u flags=%u seq=%u offset=%u length=%u\n", sent[i].type, sent[i].flags, sent[i].sequence,
               sent[i].offset, sent[i].length);
    }
    assert(sent[0].type == GDFU_PKT_START && sent[0].offset == 0 && payload_of(sent[0]) == start);
    const std::string power = fast ? std::string("\x0A\x01") : std::string("\x0A");
    assert(sent[1].type == GDFU_PKT_SET_TX_POWER && sent[1].offset == 0 && payload_of(sent[1]) == power);
    uint32_t offset = 0;
    for (size_t i = 0; i < chunks.size(); ++i) {
        const gdfu_frame_t &frame = sent[2 + i];
        // A protected target answers NACK 6 to SET_TX_POWER from here on.
        assert(frame.type == GDFU_PKT_DATA && frame.offset == offset && payload_of(frame) == chunks[i]);
        // Bursts of 4 with the fast link; the init packet goes alone.
        assert(frame.flags == (fast && i > 0 && i % 4 != 0 && i + 1 < chunks.size() ? GDFU_FLAG_MORE : 0));
        offset += static_cast<uint32_t>(chunks[i].size());
    }
    assert(sent.back().type == GDFU_PKT_FINISH && sent.back().offset == offset && sent.back().length == 0);
}

static std::string unhex(const std::string &hex) {
    std::string out;
    for (size_t i = 0; i < hex.size(); i += 2) out.push_back(static_cast<char>(std::stoi(hex.substr(i, 2), nullptr, 16)));
    return out;
}
static void print_hex(const std::string &data) {
    for (const char c : data) printf("%02X", static_cast<uint8_t>(c));
    puts("");
}

// Replays the shared `auth` vectors: the beacon arrives over the air, the sealed
// payloads over BLE. Prints TARGET_AUTH, then every frame sent.
static void replay(char **argv) {
    active_profile = GDFU_PROFILE_ID_868;
    target = good_target;
    target_fast = true;
    const std::string beacon = unhex(argv[0]);
    air.emplace_back(beacon.begin(), beacon.end());
    run(10);
    write(command_impl, std::string("\x01\x01\x02\x03\x04", 5));
    uint8_t value[GDFU_TARGET_AUTH_SIZE];
    gdfu_proxy_target_auth(&proxy_state, now_ms, value);
    print_hex({reinterpret_cast<const char *>(value), sizeof(value)});
    write(command_impl, "\x02" + unhex(argv[1]));
    run(50);
    assert(state() == STATUS_STREAMING);
    for (const char *chunk : {argv[2], argv[3], argv[3]}) write(data_impl, unhex(chunk)); // the third one sets MORE
    run(50);
    for (const std::string &frame : sent_raw) print_hex(frame);
}

int main(int argc, char **argv) {
    pCharStatus = &status_char;
    radioReady = true;
    if (argc == 5) {
        replay(argv + 1);
        return 0;
    }
    const std::string protected_beacon = std::string("\x05\x02") + pattern(20, 0x10);
    const std::string protected_fast = std::string("\x05\x03") + pattern(20, 0x10);
    const std::string sealed_start = pattern(36, 0x40), plain_start = pattern(16, 0x40);
    std::vector<std::string> sealed = {pattern(22, 1)}, plain = {pattern(14, 1)};
    for (uint8_t i = 0; i < 6; ++i) {
        sealed.push_back(pattern(192, 0x20 + i));
        plain.push_back(pattern(192, 0x20 + i));
    }
    sealed.push_back(pattern(28, 0x70));
    plain.push_back(pattern(20, 0x70));

    puts("sealed"), update(protected_beacon, sealed_start, sealed, false);
    puts("sealed, fast link"), update(protected_fast, sealed_start, sealed, true);
    // Released targets: no payload, board only, board and capabilities.
    puts("plain"), update("", plain_start, plain, false);
    update("\x05", plain_start, plain, false);
    update(std::string("\x05\x00", 2), plain_start, plain, false);
    puts("plain, fast link"), update("\x05\x01", plain_start, plain, true);

    // A released app sends a plain START to a protected target: NACK 16, sent once.
    begin(protected_beacon);
    target = [](const gdfu_frame_t &frame) { reply(frame, GDFU_PKT_NACK, 16); };
    write(command_impl, "\x02" + plain_start);
    run(50);
    assert(sent.size() == 1 && sent[0].type == GDFU_PKT_START);
    assert(state() == STATUS_ERROR && last_error() == 16);
    assert(proxy_state.phase == GDFU_PROXY_IDLE && proxy_state.selected_target == 0 && cmdState == CMD_NONE);
    // The proxy accepts the next attempt at once.
    target = good_target;
    write(command_impl, std::string("\x01\x01\x02\x03\x04", 5));
    assert(state() == STATUS_IDLE && last_error() == 0);
    write(command_impl, "\x02" + sealed_start);
    run(50);
    assert(state() == STATUS_STREAMING);

    // NACK 16 to ABORT ends it: one frame, no 0.8 s ACK window, no error.
    const auto refuse_abort = [](const gdfu_frame_t &frame) {
        if (frame.type == GDFU_PKT_ABORT) reply(frame, GDFU_PKT_NACK, 16);
    };
    for (const bool disconnect : {false, true}) {
        target = refuse_abort; // DATA stays unanswered
        write(data_impl, sealed[0]);
        run(5);
        sent.clear();
        if (disconnect) abortOnDisconnect = true;
        else write(command_impl, "\x03");
        run(20);
        size_t aborts = 0;
        for (const gdfu_frame_t &frame : sent) aborts += frame.type == GDFU_PKT_ABORT;
        assert(aborts == 1 && sent.back().type == GDFU_PKT_ABORT);
        assert(state() == STATUS_IDLE && last_error() == 0 && proxy_state.phase == GDFU_PROXY_IDLE);
        begin(protected_beacon); // session for the disconnect round
        write(command_impl, "\x02" + sealed_start);
        run(50);
        assert(state() == STATUS_STREAMING);
    }
    assert(queueMux == 0 && beaconMux == 0);
}
