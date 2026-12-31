// Host harness for the BLE callbacks in main.cpp (issues #56 and #63).
#include "gdfu_config.h"
#include "gdfu_proxy_state.h"
#include <cassert>
#include <cstring>
#include <initializer_list>
#include <string>

struct esp_ble_gatts_cb_param_t { struct { int remote_bda; } connect; };
struct BLEServer { void updateConnParams(int, int, int, int, int) {} };
struct BLECharacteristic {
    std::string value;
    std::string getValue() const { return value; }
    void notify() {}
    void setValue(const uint8_t *data, size_t length) { value.assign(reinterpret_cast<const char *>(data), length); }
};
struct BLEServerCallbacks {
    virtual void onConnect(BLEServer *) {}
    virtual void onConnect(BLEServer *, esp_ble_gatts_cb_param_t *) {}
    virtual void onDisconnect(BLEServer *) {}
};
struct BLECharacteristicCallbacks {
    virtual void onWrite(BLECharacteristic *) {}
    virtual void onRead(BLECharacteristic *) {}
};
struct BLEDevice { static void startAdvertising() {} };

#define RADIO_STATUS_OK 0
#define portENTER_CRITICAL(x) ((void)(++*(x)))
#define portEXIT_CRITICAL(x) ((void)(--*(x)))
static constexpr uint8_t ERROR_RADIO = 13, STATUS_BUSY = 2, STATUS_ERROR = 4;
enum CmdState { CMD_NONE };
static CmdState cmdState = CMD_NONE;
static gdfu_proxy_state_t proxy_state{};
static BLECharacteristic config, power, discovery;
static BLECharacteristic *pCharConfig = &config, *pCharTxPower = &power, *pCharDiscovery = &discovery;
static int beaconMux = 0; // lock depth
static void target_auth_locked(const gdfu_proxy_state_t *state, uint32_t now, uint8_t *out) {
    assert(beaconMux == 1); // loop() may write the entry at any time
    gdfu_proxy_target_auth(state, now, out);
}
static bool oledDirty = false;
static uint32_t now_ms = 1000;
static uint32_t millis() { return now_ms; }
static uint8_t active_profile = GDFU_PROFILE_ID_433, txPowerDbm = 10;
static int8_t lastAckRssi = 0;
static bool deviceConnected = true;
static volatile bool abortOnDisconnect = false, fileResetPending = false;
static volatile uint8_t pendingCmd = 0;
static void *fileReqSem = nullptr;
static int radio_result = 0, published = 0, cleared = 0;

static void xSemaphoreGive(void *) {}
static void writeU32(uint8_t *out, uint32_t v) { for (int i = 0; i < 4; ++i) out[i] = static_cast<uint8_t>(v >> (24 - 8 * i)); }
static void writeU16(uint8_t *out, uint16_t v) { out[0] = static_cast<uint8_t>(v >> 8); out[1] = static_cast<uint8_t>(v); }
static uint32_t profileFrequencyHz(uint8_t profile) { return profile; }
static uint32_t profileRxBandwidthHz(uint8_t profile) { return profile; }
static void publishStatus(int status) { published = status; }
static void saveRadioSettings() {}
static void clearTransfer() { ++cleared; gdfu_proxy_abort(&proxy_state); }
static int reinitRadio(uint8_t) { return radio_result; }

#define gdfu_proxy_target_auth target_auth_locked
// FIRMWARE_CODE
#undef gdfu_proxy_target_auth

static std::string bytes(std::initializer_list<int> values) {
    std::string out;
    for (int v : values) out.push_back(static_cast<char>(v));
    return out;
}

// Issue #63: the discovery trailer and TARGET_AUTH.
static void test_target_auth(BLEServerCallbacks &server_callbacks) {
    TargetAuthCallbacks auth_impl;
    BLECharacteristicCallbacks &auth_callbacks = auth_impl;
    BLECharacteristic auth;
    const auto read = [&] { auth_callbacks.onRead(&auth); return auth.value; };
    const std::string zero(25, '\0');
    gdfu_proxy_init(&proxy_state);

    publishDiscovery();
    assert(discovery.value == bytes({0}));
    assert(read() == zero);

    // One protected target between two released ones (2-byte and empty payload).
    std::string sealed = bytes({5, GDFU_CAP_FAST_LINK | GDFU_CAP_AUTH});
    for (int i = 0; i < 20; ++i) sealed.push_back(static_cast<char>(0xA0 + i));
    const auto beacon = [](uint32_t id, const std::string &p) {
        gdfu_proxy_on_beacon(&proxy_state, id, 1, reinterpret_cast<const uint8_t *>(p.data()), p.size(), -60, now_ms);
    };
    beacon(0x11, bytes({7, GDFU_CAP_FAST_LINK}));
    beacon(0x22, sealed);
    beacon(0x33, "");
    publishDiscovery();
    const std::string as_released = bytes({3,
        0, 0, 0, 0x11, 1, -60, 0, 15, 0, 0, 0, 0x22, 1, -60, 0, 15, 0, 0, 0, 0x33, 1, -60, 0, 15,
        7, 5, 0});
    assert(as_released.size() == 1 + 3 * 9);
    assert(discovery.value.substr(0, as_released.size()) == as_released); // what a released app reads
    assert(discovery.value.substr(as_released.size()) == bytes({GDFU_CAP_FAST_LINK, GDFU_CAP_FAST_LINK | GDFU_CAP_AUTH, 0}));

    assert(read() == zero); // nothing selected
    assert(gdfu_proxy_select_target(&proxy_state, 0x22, now_ms));
    assert(read() == bytes({0, 0, 0, 0x22}) + sealed.substr(1));
    now_ms += 5000;
    sealed[2] = 0x55; // new challenge
    beacon(0x22, sealed);
    assert(read() == bytes({0, 0, 0, 0x22}) + sealed.substr(1));

    now_ms += GDFU_PROXY_DISCOVERY_TTL_MS + 1; // expiry needs no event
    assert(read() == zero);
    beacon(0x22, sealed);
    assert(read() != zero);
    server_callbacks.onDisconnect(nullptr); // clears the selection
    assert(read() == zero);

    // Released target: capabilities without 0x02, zero challenge and fingerprint.
    beacon(0x11, bytes({7, GDFU_CAP_FAST_LINK}));
    assert(gdfu_proxy_select_target(&proxy_state, 0x11, now_ms));
    assert(read() == bytes({0, 0, 0, 0x11, GDFU_CAP_FAST_LINK}) + std::string(20, '\0'));

    // Issue #76: bit 2 (0x04) reaches the app without a key (0x05) and with one (0x07).
    for (int caps : {0x05, 0x07}) {
        gdfu_proxy_init(&proxy_state);
        sealed[1] = static_cast<char>(caps);
        const std::string payload = caps == 0x05 ? sealed.substr(0, 2) : sealed;
        beacon(0x22, payload);
        publishDiscovery();
        assert(discovery.value.size() == 1 + 10 && discovery.value.substr(9) == bytes({5, caps}));
        assert(gdfu_proxy_select_target(&proxy_state, 0x22, now_ms));
        std::string expected = bytes({0, 0, 0, 0x22}) + payload.substr(1);
        expected.resize(25, '\0');
        assert(read() == expected);
    }
    sealed[1] = GDFU_CAP_FAST_LINK | GDFU_CAP_AUTH;

    // Full table: 1 + 16 * 10 bytes, capabilities in record order.
    gdfu_proxy_init(&proxy_state);
    for (int i = 1; i <= 16; ++i) beacon(i, bytes({i, 0x80 + i}));
    publishDiscovery();
    assert(discovery.value.size() == 161);
    for (int i = 1; i <= 16; ++i) {
        assert(static_cast<uint8_t>(discovery.value[1 + (i - 1) * 8 + 3]) == i);
        assert(static_cast<uint8_t>(discovery.value[1 + 128 + i - 1]) == i);
        assert(static_cast<uint8_t>(discovery.value[1 + 144 + i - 1]) == 0x80 + i);
    }

    // Expired records leave the trailer too.
    now_ms += GDFU_PROXY_DISCOVERY_TTL_MS + 1;
    beacon(0x22, sealed);
    publishDiscovery();
    assert(beaconMux == 0);
    assert(discovery.value.size() == 1 + 10 && discovery.value.substr(9) == bytes({5, 3}));
}

int main() {
    ConfigCallbacks config_impl;
    TxPowerCallbacks power_impl;
    ServerCallbacks server_impl;
    // The overrides are private: call them through the base class, as the BLE library does.
    BLECharacteristicCallbacks &config_callbacks = config_impl, &power_callbacks = power_impl;
    BLEServerCallbacks &server_callbacks = server_impl;
    BLEServer server;
    publishConfig();
    publishTxPower();
    const std::string active_config = config.value, active_power = power.value;

    config.value = "\x09"; // unknown profile
    config_callbacks.onWrite(&config);
    assert(published == STATUS_ERROR && proxy_state.last_error == 2);
    assert(config.value == active_config);

    radio_result = -1; published = 0;
    config.value = "\x02"; // valid profile, but the radio does not start
    config_callbacks.onWrite(&config);
    assert(published == STATUS_ERROR && proxy_state.last_error == ERROR_RADIO);
    assert(config.value == active_config);

    proxy_state.last_error = 0; published = 0;
    power.value = "\x14"; // valid power, but the radio does not start
    power_callbacks.onWrite(&power);
    assert(published == STATUS_ERROR && proxy_state.last_error == ERROR_RADIO);
    assert(txPowerDbm == 10 && power.value == active_power);

    // No session: the queued command goes and the transfer is cleared at once.
    pendingCmd = 2;
    server_callbacks.onDisconnect(&server);
    assert(pendingCmd == 0 && !abortOnDisconnect && cleared == 1);

    // Active session: the queued command goes, the RF ABORT request stays.
    proxy_state.phase = GDFU_PROXY_STREAMING;
    pendingCmd = 5;
    server_callbacks.onDisconnect(&server);
    assert(pendingCmd == 0 && abortOnDisconnect && cleared == 1);

    // A TX power write in a session is refused: a protected target answers NACK 6
    // to SET_TX_POWER after its first DATA.
    published = 0; radio_result = 0;
    power.value = "\x14";
    power_callbacks.onWrite(&power);
    assert(published == STATUS_BUSY && txPowerDbm == 10 && power.value == active_power);

    test_target_auth(server_callbacks);
}
