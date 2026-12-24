// Host harness for the BLE callbacks in main.cpp (issue #56).
#include "gdfu_config.h"
#include "gdfu_proxy_state.h"
#include <cassert>
#include <cstring>
#include <string>

struct esp_ble_gatts_cb_param_t { struct { int remote_bda; } connect; };
struct BLEServer { void updateConnParams(int, int, int, int, int) {} };
struct BLECharacteristic {
    std::string value;
    std::string getValue() const { return value; }
    void setValue(const uint8_t *data, size_t length) { value.assign(reinterpret_cast<const char *>(data), length); }
};
struct BLEServerCallbacks {
    virtual void onConnect(BLEServer *) {}
    virtual void onConnect(BLEServer *, esp_ble_gatts_cb_param_t *) {}
    virtual void onDisconnect(BLEServer *) {}
};
struct BLECharacteristicCallbacks { virtual void onWrite(BLECharacteristic *) {} };
struct BLEDevice { static void startAdvertising() {} };

#define RADIO_STATUS_OK 0
static constexpr uint8_t ERROR_RADIO = 13, STATUS_BUSY = 2, STATUS_ERROR = 4;
enum CmdState { CMD_NONE };
static CmdState cmdState = CMD_NONE;
static gdfu_proxy_state_t proxy_state{};
static BLECharacteristic config, power;
static BLECharacteristic *pCharConfig = &config, *pCharTxPower = &power;
static uint8_t active_profile = GDFU_PROFILE_ID_433, txPowerDbm = 10;
static int8_t lastAckRssi = 0;
static bool deviceConnected = true;
static volatile bool abortOnDisconnect = false, fileResetPending = false;
static volatile uint8_t pendingCmd = 0;
static void *fileReqSem = nullptr;
static int radio_result = 0, published = 0, cleared = 0;

static void xSemaphoreGive(void *) {}
static void writeU32(uint8_t *out, uint32_t v) { for (int i = 0; i < 4; ++i) out[i] = static_cast<uint8_t>(v >> (24 - 8 * i)); }
static uint32_t profileFrequencyHz(uint8_t profile) { return profile; }
static uint32_t profileRxBandwidthHz(uint8_t profile) { return profile; }
static void publishStatus(int status) { published = status; }
static void saveRadioSettings() {}
static void clearTransfer() { ++cleared; }
static int reinitRadio(uint8_t) { return radio_result; }

// FIRMWARE_CODE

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
}
