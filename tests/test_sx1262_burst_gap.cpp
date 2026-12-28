// Runs src/sx1262.cpp against a model of the chip and checks the time on air
// between two frames (issue #70).
#include "Arduino.h"
#include "SPI.h"
#include "gdfu_config.h"
#include "sx1262.h"
#include <algorithm>
#include <cassert>
#include <cstdio>

uint32_t clock_us = 0;

static constexpr uint32_t STARTUP_US = 130; // SetTx to the first preamble bit
static uint8_t last_command = 0;
static uint32_t frame_length = 0, tx_start = 0, tx_end = 0;
static bool transmitting = false, received = false;

void SPIClass::writeBytes(const uint8_t *data, uint32_t length) {
    clock_us += length; // 8 MHz
    last_command = data[0];
    if (data[0] == 0x8C) frame_length = data[7]; // SetPacketParams
    if (data[0] == 0x80) transmitting = false;   // SetStandby stops a transmission
    if (data[0] == 0x83) {                       // SetTx
        transmitting = true;
        tx_start = clock_us + STARTUP_US;
        // Preamble 4, sync word 2, length 1, payload, CRC 2 bytes at 80 kbit/s.
        tx_end = tx_start + (4 + 2 + 1 + frame_length + 2) * 100;
    }
}
void SPIClass::transferBytes(const uint8_t *, uint8_t *out, uint32_t length) {
    clock_us += length;
    std::fill(out, out + length, 0);
    if (last_command == 0x12) { // GetIrqStatus
        if (transmitting && static_cast<int32_t>(clock_us - tx_end) >= 0) out[2] = 0x01;
        if (received) out[2] = 0x02;
    }
    if (last_command == 0x13) out[1] = 40; // GetRxBufferStatus
}

static const uint8_t frame[226] = {};

// Sends a frame, sees its end `late_us` after it happened, and does `work_us` of other work.
static void send(size_t length, bool fast, uint32_t late_us, uint32_t work_us) {
    assert(sx1262_send_start_ex(frame, length, fast) == SX1262_OK);
    assert(sx1262_send_poll() == SX1262_ERR_BUSY);
    clock_us = tx_end + late_us;
    assert(sx1262_send_poll() == SX1262_OK);
    clock_us += work_us;
}
// Time on air between a frame and the next one.
static uint32_t gap(size_t length, bool fast, uint32_t late_us, uint32_t work_us) {
    send(length, fast, late_us, work_us);
    const uint32_t end = tx_end;
    send(sizeof(frame), fast, 0, 0);
    return tx_start - end;
}

int main() {
    // The proxy sees the end of a frame 0 to 1 ms late (delay(1) in loop()).
    // No gap may be below the minimum, and a short one must not get more than it needs.
    for (const uint32_t base : {0u, 0xFFFFFFFFu - 20000u}) { // also across the micros() wrap
        for (const size_t length : {size_t{35}, size_t{48}, sizeof(frame)}) {
            for (uint32_t late = 0; late <= 1000; late += 50) {
                clock_us = base + 100000u * (base == 0);
                const uint32_t g = gap(length, true, late, 200);
                assert(g >= GDFU_BURST_GAP_US);
                assert(g <= std::max<uint32_t>(GDFU_BURST_GAP_US + 20, late + 200 + 420));
            }
        }
    }
    // A gap that is long enough gets no extra wait.
    const uint32_t natural = gap(sizeof(frame), true, 3000, 0);
    assert(natural < 3000 + 420);
    // The link for older targets does not change.
    assert(gap(sizeof(frame), false, 0, 0) < 420);

    // An ABORT that stops a frame on air does not wait for that frame's end.
    assert(sx1262_send_start_ex(frame, sizeof(frame), true) == SX1262_OK);
    clock_us += 5000;
    const uint32_t stopped = clock_us;
    assert(sx1262_send_start_ex(frame, 34, true) == SX1262_OK);
    assert(clock_us - stopped < 420);

    // A reply still goes out 3 ms after the received frame.
    clock_us += 50000;
    uint8_t buffer[255];
    size_t length = 0;
    int8_t rssi = 0;
    received = true;
    assert(sx1262_read_received(buffer, sizeof(buffer), &length, &rssi) == SX1262_OK);
    received = false;
    const uint32_t read_at = clock_us;
    assert(sx1262_send_start_ex(frame, sizeof(frame), true) == SX1262_OK);
    assert(clock_us - read_at >= GDFU_FAST_TURNAROUND_US - 50 && clock_us - read_at <= GDFU_FAST_TURNAROUND_US + 50);
    puts("sx1262 burst gap tests passed");
}
