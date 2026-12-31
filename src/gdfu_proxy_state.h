#ifndef GDFU_PROXY_STATE_H
#define GDFU_PROXY_STATE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "gdfu_config.h"

#define GDFU_PROXY_DISCOVERY_CAPACITY 16u
#define GDFU_PROXY_DISCOVERY_TTL_MS 15000u
#define GDFU_PROXY_SESSION_TIMEOUT_MS 30000u
/* Beacon payload of a target with a key: [board:1][caps:1][challenge:16][fingerprint:4]. */
#define GDFU_AUTH_BEACON_SIZE 22u
/* TARGET_AUTH value: [target_id:4][caps:1][challenge:16][fingerprint:4]. */
#define GDFU_TARGET_AUTH_SIZE 25u

typedef enum {
    GDFU_PROXY_IDLE = 0,
    GDFU_PROXY_SELECTED,
    GDFU_PROXY_STREAMING,
} gdfu_proxy_phase_t;

typedef struct {
    uint32_t target_id;
    uint8_t profile;
    uint8_t board; /* beacon payload byte 0; 0 = unknown (old bootloader sends none) */
    uint8_t caps;  /* beacon payload byte 1, GDFU_CAP_*; 0 from older bootloaders */
    int8_t rssi;
    uint32_t last_seen_ms;
    uint8_t challenge[16];  /* zero without GDFU_CAP_AUTH */
    uint8_t fingerprint[4]; /* zero without GDFU_CAP_AUTH */
} gdfu_proxy_beacon_t;

typedef struct {
    gdfu_proxy_phase_t phase;
    uint32_t selected_target;
    uint64_t session_id;
    uint32_t next_sequence;
    /* One past the highest sequence transmitted in this session. A late reply
     * echoes the sequence of a frame already sent, so a sequence from here on
     * cannot be answered by one. */
    uint32_t sent_sequence_end;
    uint32_t confirmed_offset;
    uint8_t retries;
    uint32_t last_peer_ms;
    uint8_t last_error;
    gdfu_proxy_beacon_t beacons[GDFU_PROXY_DISCOVERY_CAPACITY];
    size_t beacon_count;
} gdfu_proxy_state_t;

#ifdef __cplusplus
extern "C" {
#endif

void gdfu_proxy_init(gdfu_proxy_state_t *state);
void gdfu_proxy_on_beacon(gdfu_proxy_state_t *state, uint32_t target_id, uint8_t profile,
                          const uint8_t *payload, size_t length, int8_t rssi, uint32_t now_ms);
/* Fills TARGET_AUTH from the selected target's last beacon. All zero with no
 * selection or once that beacon is older than GDFU_PROXY_DISCOVERY_TTL_MS. */
void gdfu_proxy_target_auth(const gdfu_proxy_state_t *state, uint32_t now_ms,
                            uint8_t out[GDFU_TARGET_AUTH_SIZE]);
/* Capabilities of the selected target's last beacon; 0 if none is known. */
uint8_t gdfu_proxy_target_caps(const gdfu_proxy_state_t *state);
size_t gdfu_proxy_live_beacons(const gdfu_proxy_state_t *state, uint32_t now_ms);
bool gdfu_proxy_select_target(gdfu_proxy_state_t *state, uint32_t target_id, uint32_t now_ms);
bool gdfu_proxy_start_session(gdfu_proxy_state_t *state, uint64_t session_id, uint32_t now_ms);
bool gdfu_proxy_on_ack(gdfu_proxy_state_t *state, uint64_t session_id, uint32_t sequence,
                       uint32_t confirmed_offset, uint32_t now_ms);
void gdfu_proxy_on_nack(gdfu_proxy_state_t *state, uint8_t error_code);
void gdfu_proxy_on_peer_traffic(gdfu_proxy_state_t *state, uint32_t now_ms);
bool gdfu_proxy_session_expired(const gdfu_proxy_state_t *state, uint32_t now_ms);
void gdfu_proxy_abort(gdfu_proxy_state_t *state);
bool gdfu_proxy_can_retry(const gdfu_proxy_state_t *state);
void gdfu_proxy_note_retx(gdfu_proxy_state_t *state);
/* Record a transmitted frame's sequence (wraparound-safe). */
void gdfu_proxy_note_sent(gdfu_proxy_state_t *state, uint32_t sequence);
/* Sequence for an ABORT. No frame of this session has used it, so a late
 * DATA, START or SET_TX_POWER reply cannot pass for the ABORT's ACK. */
uint32_t gdfu_proxy_abort_sequence(const gdfu_proxy_state_t *state);
bool gdfu_proxy_tx_power_valid(uint8_t dbm);

#ifdef __cplusplus
}
#endif

#endif
