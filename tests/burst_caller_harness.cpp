#include "gdfu_burst.h"
#include "gdfu_frame.h"
#include "gdfu_proxy_state.h"
#include <array>
#include <cassert>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

static std::vector<std::string> logs;
static void log_message(const char *fmt, ...) {
    char text[256]; va_list args; va_start(args, fmt);
    vsnprintf(text, sizeof(text), fmt, args); va_end(args); logs.emplace_back(text);
}
#define DEBUG_SERIAL(...) log_message(__VA_ARGS__)
#define DEBUG_PRINTLN(...) ((void)0)
#define portENTER_CRITICAL(x) ((void)(++*(x)))
#define portEXIT_CRITICAL(x) ((void)(--*(x)))
#define RADIO_STATUS_OK 0
#define RADIO_STATUS_CRC 2
#define RADIO_STATUS_BUSY 3
static unsigned radio_send_count = 0;
#define RADIO_SEND_START_EX(...) (++radio_send_count, 0)
#define RADIO_SEND_POLL() 0
// Like the SX1262, a good read leaves the receiver off and a CRC error does not.
struct AirFrame { int status; bool decodes; gdfu_frame_t frame; };
static std::vector<AirFrame> air;
static gdfu_frame_t last_read;
static bool receiver_on = false, last_read_decodes = false;
static int start_receive_status = 0;
static int fake_start_receive() { receiver_on = start_receive_status == 0; return start_receive_status; }
static int fake_poll_irq(uint16_t *irq) { *irq = receiver_on && !air.empty(); return 0; }
static int fake_read_received(size_t *len) {
    const AirFrame next = air.front(); air.erase(air.begin());
    last_read = next.frame; last_read_decodes = next.decodes; *len = 1;
    if (next.status == RADIO_STATUS_OK) receiver_on = false;
    return next.status;
}
#define RADIO_START_RECEIVE() fake_start_receive()
#define RADIO_POLL_IRQ(p) fake_poll_irq(p)
#define RADIO_READ_RECEIVED(buf, cap, len, rssi) ((void)(buf), fake_read_received(len))
static constexpr size_t MAX_QUEUE_CHUNKS = 8, MAX_RF_FRAME = GDFU_MAX_FRAME_SIZE;
static constexpr uint8_t ERROR_NONE = 0, ERROR_RADIO = 13, STATUS_ERROR = 4, STATUS_BUSY = 2, STATUS_STREAMING = 3;
enum RfOpKind { RF_OP_NONE, RF_OP_DATA, RF_OP_CONTROL };
enum RfOpStage { RF_STAGE_TX, RF_STAGE_ACK };
enum CmdState { CMD_NONE };
static RfOpKind rfOpKind = RF_OP_NONE;
static RfOpStage rfOpStage = RF_STAGE_TX;
static CmdState cmdState = CMD_NONE;
static uint8_t rfOpFrame[GDFU_MAX_FRAME_SIZE], rfOpPayload[GDFU_MAX_PAYLOAD];
static size_t rfOpFrameLen = 0;
static uint8_t rfOpType = 0, rfOpMaxRetries = 1, rfOpAttempt = 0, rfOpFlags = 0, rfAckCaps = 0;
static uint16_t rfOpPayloadLen = 0;
static uint32_t rfOpTimeoutMs = 0, rfOpStageDeadline = 0, rfOpSeq = 0, rfOpOffset = 0;
static bool rxActive = false, oledDirty = false, fastLink = true, radioReady = true;
static bool rfDataDonePending = false, rfDataDoneOk = false, rfDoneOk = false;
static uint8_t rfDoneCmd = 0, active_profile = GDFU_PROFILE_ID_433;
static uint32_t dataTx = 0, errorCount = 0, rxFailStreak = 0, confirmed_bytes = 0;
static gdfu_proxy_state_t proxy_state{};
static gdfu_burst_t burst{};
static gdfu_burst_frame_t burstFrame{};
static std::array<gdfu_burst_chunk_t, MAX_QUEUE_CHUNKS> queue{};
static volatile size_t queueCount = 0;
static int queueMux = 0, beaconMux = 0, abort_error = 0, published = 0;
static uint32_t now_ms = 100;
static uint32_t millis() { return now_ms; }
static void publishStatus(int status) { published = status; }
static void abortSessionOverRf(int error) { abort_error = error; }
static void clearTransfer() {}
void serviceRfOps();
static void reinitRadio(uint8_t) {}
static void publishDiscovery() {}
static int8_t lastAckRssi = 0;
static bool decodeAirFrame(const uint8_t *, size_t, gdfu_frame_t *out) { *out = last_read; return last_read_decodes; }

// FIRMWARE_FUNCTIONS

int main() {
    proxy_state.phase = GDFU_PROXY_STREAMING;
    proxy_state.confirmed_offset = 100;
    proxy_state.next_sequence = 7;
    queueCount = 2; queue[0].length = 3; queue[1].length = 2;
    memcpy(queue[0].data, "abc", 3); memcpy(queue[1].data, "de", 2);
    rfOpKind = RF_OP_CONTROL; rfOpType = GDFU_PKT_START; rfOpAttempt = 3;
    assert(rfOpArm());
    assert(logs.back().find("control_attempt=3") != std::string::npos);
    rfOpKind = RF_OP_NONE;
    assert(startDataBurst());
    assert(logs.back().find("data_burst_tx=1") != std::string::npos);
    assert((rfOpFlags & GDFU_FLAG_MORE) != 0);
    loadBurstFrame(); assert(rfOpArm());
    assert(logs.back().find("data_burst_tx=2") != std::string::npos);
    assert(rfOpSeq == 8 && rfOpOffset == 103 && !memcmp(rfOpPayload, "de", 2));
    rfOpFailAttempt();
    assert(logs.back().find("data_burst_tx=3") != std::string::npos);
    assert(rfOpSeq == 8 && rfOpOffset == 103 && !memcmp(rfOpPayload, "de", 2));
    assert(rfOpFlags == 0 && dataTx == 2);
    rfOpKind = RF_OP_NONE;
    assert(startDataBurst());
    assert(logs.back().find("data_burst_tx=1") != std::string::npos);
    proxy_state.confirmed_offset = 102;
    rfOpKind = RF_OP_NONE; rfDataDonePending = true; rfDataDoneOk = true;
    serviceRadioQueue();
    assert(abort_error == ERROR_RADIO && queueCount == 2);
    abort_error = 0; proxy_state.confirmed_offset = 100;
    rfOpKind = RF_OP_DATA; dataTx = GDFU_DATA_MAX_TX;
    rfOpFailAttempt();
    assert(rfOpKind == RF_OP_NONE && rfDataDonePending && !rfDataDoneOk && dataTx == 0);
    serviceRadioQueue();
    assert(!rfDataDonePending && proxy_state.last_error == ERROR_RADIO && published == STATUS_ERROR && queueCount == 2);

    proxy_state.last_error = ERROR_NONE; published = 0;
    confirmed_bytes = 0;
    assert(startDataBurst());
    loadBurstFrame(); assert(rfOpArm());
    proxy_state.confirmed_offset = 105;
    rfOpKind = RF_OP_NONE; rfDataDonePending = rfDataDoneOk = true;
    serviceRadioQueue();
    assert(!rfDataDonePending && queueCount == 0 && confirmed_bytes == 5);
    assert(published == STATUS_STREAMING && proxy_state.last_error == ERROR_NONE);
    assert(dataTx == 0 && abort_error == 0 && rfOpKind == RF_OP_NONE);

    queueCount = 2; queue[0].length = 3; queue[1].length = 2;
    memcpy(queue[0].data, "abc", 3); memcpy(queue[1].data, "de", 2);
    proxy_state.confirmed_offset = 100; published = 0;
    assert(startDataBurst());
    loadBurstFrame(); assert(rfOpArm());
    dataTx = GDFU_DATA_MAX_TX;
    rfOpKind = RF_OP_NONE; rfDataDonePending = rfDataDoneOk = true;
    serviceRadioQueue();
    assert(!rfDataDonePending && queueCount == 2 && confirmed_bytes == 5);
    assert(queue[0].length == 3 && !memcmp(queue[0].data, "abc", 3));
    assert(queue[1].length == 2 && !memcmp(queue[1].data, "de", 2));
    assert(published == STATUS_ERROR && proxy_state.last_error == ERROR_RADIO);
    assert(dataTx == 0 && abort_error == 0 && rfOpKind == RF_OP_NONE);

    queueCount = 0;
    rfOpFlags = GDFU_FLAG_MORE;
    const unsigned sends_before_empty = radio_send_count;
    assert(!startDataBurst());
    assert(rfOpKind == RF_OP_NONE && dataTx == 0);
    assert(radio_send_count == sends_before_empty);

    // Issues #56 and #66: a target that never answers START gets all 60 transmissions,
    // the session does not expire meanwhile, and the screen counts one error.
    gdfu_proxy_init(&proxy_state);
    gdfu_proxy_on_beacon(&proxy_state, 1, GDFU_PROFILE_ID_433, nullptr, 0, -50, now_ms);
    assert(gdfu_proxy_select_target(&proxy_state, 1, now_ms));
    assert(gdfu_proxy_start_session(&proxy_state, 7, now_ms));
    rfOpKind = RF_OP_CONTROL; rfOpType = GDFU_PKT_START; rfOpFlags = 0;
    rfOpAttempt = 1; rfOpMaxRetries = GDFU_START_MAX_TX; rfDoneCmd = 0;
    rfOpTimeoutMs = GDFU_START_ACK_TIMEOUT_MS; errorCount = 0;
    unsigned transmissions = 0;
    assert(rfOpArm());
    while (rfOpKind != RF_OP_NONE) {
        ++transmissions;
        assert(errorCount == 0);
        assert(rfOpTimeoutMs == (transmissions == 60 ? 15000u : 1000u));
        now_ms += rfOpTimeoutMs + 50; // time on air plus the ACK window
        assert(!gdfu_proxy_session_expired(&proxy_state, now_ms));
        rfOpFailAttempt();
    }
    assert(transmissions == 60 && errorCount == 1);
    assert(rfDoneCmd == GDFU_PKT_START && !rfDoneOk);
    assert(proxy_state.session_id == 7 && proxy_state.last_error == ERROR_NONE);

    // Issue #60: stray, undecoded and CRC-error frames must not cost the ACK that
    // follows them in the same window, nor move its deadline.
    gdfu_frame_t ack{};
    ack.type = GDFU_PKT_ACK; ack.target_id = 1; ack.session_id = 7;
    gdfu_frame_t beacon{};
    beacon.type = GDFU_PKT_BEACON; beacon.target_id = 2;
    const AirFrame strays[] = {{RADIO_STATUS_OK, true, beacon}, {RADIO_STATUS_OK, false, {}}, {RADIO_STATUS_CRC, false, {}}};
    for (const AirFrame &stray : strays) {
        rfOpKind = RF_OP_CONTROL; rfOpType = GDFU_PKT_START; rfOpSeq = ack.sequence = 0;
        rfOpAttempt = 1; rfOpTimeoutMs = 15000; rfDoneOk = false; // the last window
        assert(rfOpArm());
        serviceRfOps(); // TX done, ACK window opens
        assert(rfOpStage == RF_STAGE_ACK);
        const uint32_t deadline = rfOpStageDeadline;
        now_ms += 4900;
        air = {stray};
        serviceRfOps();
        assert(rfOpStage == RF_STAGE_ACK && rfOpStageDeadline == deadline);
        now_ms += 3200;
        air = {{RADIO_STATUS_OK, true, ack}};
        serviceRfOps();
        assert(rfOpKind == RF_OP_NONE && rfDoneOk && rfOpAttempt == 1);

        // A receiver that won't restart ends the attempt instead of waiting deaf.
        rfOpKind = RF_OP_CONTROL;
        assert(rfOpArm());
        serviceRfOps();
        air = {stray};
        start_receive_status = 1;
        serviceRfOps();
        start_receive_status = 0;
        assert(rfOpStage == RF_STAGE_TX && rfOpAttempt > 1);
    }
}
