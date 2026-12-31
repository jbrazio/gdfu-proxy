#ifndef GDFU_CONFIG_H
#define GDFU_CONFIG_H

#include <stdint.h>

#define GDFU_PROTOCOL_VERSION 1u
#define GDFU_MAX_PAYLOAD 192u
#define GDFU_BEACON_INTERVAL_MS 5000u
#define GDFU_SESSION_TIMEOUT_MS 30000u
#define GDFU_DATA_ACK_TIMEOUT_MS 2000u // target: receive window per idle tick
// Proxy, per DATA attempt (transmit and ACK window). A DATA round trip takes
// under 15 ms, so a lost frame is resent after 100 ms instead of 2 s; 40 total
// transmissions keep the per-frame retry budget near 5 s.
#define GDFU_DATA_RETRY_TIMEOUT_MS 100u
#define GDFU_DATA_MAX_TX 40u

// Fast link (BEACON capability bit 0, agreed in SET_TX_POWER). Both radios keep
// the TCXO running, a reply goes out GDFU_FAST_TURNAROUND_US after the frame it
// answers instead of about 8 ms, and the proxy sends up to GDFU_WINDOW_FRAMES
// DATA frames per ACK. The app keeps 8 chunks unconfirmed, so bursts of 4 let
// it refill one half of the queue over BLE while the other half is on air.
// SX1262 boards only.
#define GDFU_CAP_FAST_LINK 0x01u
// BEACON capability bit 1: the target holds a device key and accepts only
// authenticated updates. The app seals them; the proxy only relays.
#define GDFU_CAP_AUTH 0x02u
#define GDFU_FAST_TURNAROUND_US 3000u
// Shortest time on air between two frames of a burst. The protocol asks for 1 ms;
// a target that restarts its receiver misses the next frame below 0.6 ms.
#define GDFU_BURST_GAP_US 1300u
#define GDFU_WINDOW_FRAMES 4u
#define GDFU_CONTROL_TIMEOUT_MS 10000u
#define GDFU_MAX_RETRIES 5u
// Proxy, per ABORT attempt. The target ACKs an ABORT at once, and
// GDFU_MAX_RETRIES attempts take about 4 s, inside the app's 5 s wait for IDLE.
#define GDFU_ABORT_ACK_TIMEOUT_MS 800u
// Proxy, START: one each second, since a weak link loses frames for many seconds
// in a row. The target ACKs only after its flash erase (about 9 s for 109 pages)
// and ACKs a repeated START of the same session again without another erase, so
// the last try waits longer. About 75 s in total; the app waits for that time.
#define GDFU_START_ACK_TIMEOUT_MS 1000u
#define GDFU_START_MAX_TX 60u
#define GDFU_START_LAST_ACK_TIMEOUT_MS 15000u
// Proxy, SET_TX_POWER: the target ACKs at once. It shares the 30 s session timeout
// with the first DATA, so the tries stop after about 25 s.
#define GDFU_POWER_ACK_TIMEOUT_MS 1000u
#define GDFU_POWER_MAX_TX 25u
// Proxy, FINISH: about 10 s in total. App 2026.12.79 sends FINISH_DFU again 10.5 s
// after the last one, so a round must end before that.
#define GDFU_FINISH_ACK_TIMEOUT_MS 1000u
#define GDFU_FINISH_MAX_TX 10u
#define GDFU_MIN_TX_POWER_DBM 10u
#define GDFU_MAX_TX_POWER_DBM 22u

#define GDFU_PROFILE_ID_433 1u
#define GDFU_PROFILE_ID_868 2u
#define GDFU_PROFILE_ID_915 3u

typedef enum {
    GDFU_PROFILE_433 = GDFU_PROFILE_ID_433,
    GDFU_PROFILE_868 = GDFU_PROFILE_ID_868,
    GDFU_PROFILE_915 = GDFU_PROFILE_ID_915,
} gdfu_profile_id_t;

#ifndef GDFU_PROFILE
#define GDFU_PROFILE GDFU_PROFILE_ID_433
#endif

#define GDFU_RX_BANDWIDTH_433_HZ 187200u
#define GDFU_RX_BANDWIDTH_868_HZ 187200u
#define GDFU_RX_BANDWIDTH_915_HZ 187200u

#if GDFU_PROFILE == GDFU_PROFILE_ID_433
#define GDFU_FREQUENCY_HZ 433175000u
#define GDFU_RX_BANDWIDTH_HZ GDFU_RX_BANDWIDTH_433_HZ
#elif GDFU_PROFILE == GDFU_PROFILE_ID_868
#define GDFU_FREQUENCY_HZ 864100000u
#define GDFU_RX_BANDWIDTH_HZ GDFU_RX_BANDWIDTH_868_HZ
#elif GDFU_PROFILE == GDFU_PROFILE_ID_915
#define GDFU_FREQUENCY_HZ 915000000u
#define GDFU_RX_BANDWIDTH_HZ GDFU_RX_BANDWIDTH_915_HZ
#else
#error "GDFU_PROFILE must be GDFU_PROFILE_ID_433, GDFU_PROFILE_ID_868 or GDFU_PROFILE_ID_915"
#endif

#define GDFU_BITRATE_BPS 80000u
#define GDFU_DEVIATION_HZ 28000u
#define GDFU_PREAMBLE_BITS 32u

#endif
