#include "gdfu_proxy_state.h"

#include <string.h>

void gdfu_proxy_init(gdfu_proxy_state_t *state) {
    memset(state, 0, sizeof(*state));
    state->phase = GDFU_PROXY_IDLE;
}

void gdfu_proxy_on_beacon(gdfu_proxy_state_t *state, uint32_t target_id, uint8_t profile,
                          const uint8_t *payload, size_t length, int8_t rssi, uint32_t now_ms) {
    if (target_id == 0u)
        return;

    size_t slot = 0;
    while (slot < state->beacon_count && state->beacons[slot].target_id != target_id)
        ++slot;
    if (slot == GDFU_PROXY_DISCOVERY_CAPACITY) { /* full: evict oldest */
        slot = 0;
        for (size_t i = 1; i < state->beacon_count; ++i) {
            if (state->beacons[i].last_seen_ms < state->beacons[slot].last_seen_ms)
                slot = i;
        }
    } else if (slot == state->beacon_count) {
        state->beacon_count++;
    }

    gdfu_proxy_beacon_t *beacon = &state->beacons[slot];
    memset(beacon, 0, sizeof(*beacon)); /* an evicted or cleared challenge must not stay */
    beacon->target_id = target_id;
    beacon->profile = profile;
    beacon->board = length > 0u ? payload[0] : 0u;
    beacon->caps = length > 1u ? payload[1] : 0u;
    beacon->rssi = rssi;
    beacon->last_seen_ms = now_ms;
    if (length >= GDFU_AUTH_BEACON_SIZE && (beacon->caps & GDFU_CAP_AUTH) != 0u) {
        memcpy(beacon->challenge, &payload[2], sizeof(beacon->challenge));
        memcpy(beacon->fingerprint, &payload[18], sizeof(beacon->fingerprint));
    }
}

void gdfu_proxy_target_auth(const gdfu_proxy_state_t *state, uint32_t now_ms,
                            uint8_t out[GDFU_TARGET_AUTH_SIZE]) {
    memset(out, 0, GDFU_TARGET_AUTH_SIZE);
    const uint32_t target = state->selected_target;
    if (target == 0u)
        return;
    for (size_t i = 0; i < state->beacon_count; ++i) {
        const gdfu_proxy_beacon_t *beacon = &state->beacons[i];
        if (beacon->target_id != target)
            continue;
        if ((now_ms - beacon->last_seen_ms) > GDFU_PROXY_DISCOVERY_TTL_MS)
            return;
        out[0] = (uint8_t)(target >> 24);
        out[1] = (uint8_t)(target >> 16);
        out[2] = (uint8_t)(target >> 8);
        out[3] = (uint8_t)target;
        out[4] = beacon->caps;
        memcpy(&out[5], beacon->challenge, sizeof(beacon->challenge));
        memcpy(&out[21], beacon->fingerprint, sizeof(beacon->fingerprint));
        return;
    }
}

uint8_t gdfu_proxy_target_caps(const gdfu_proxy_state_t *state) {
    for (size_t i = 0; i < state->beacon_count; ++i) {
        if (state->beacons[i].target_id == state->selected_target)
            return state->beacons[i].caps;
    }
    return 0u;
}

size_t gdfu_proxy_live_beacons(const gdfu_proxy_state_t *state, uint32_t now_ms) {
    size_t count = 0;
    for (size_t i = 0; i < state->beacon_count; ++i) {
        if ((now_ms - state->beacons[i].last_seen_ms) <= GDFU_PROXY_DISCOVERY_TTL_MS) {
            ++count;
        }
    }
    return count;
}

bool gdfu_proxy_select_target(gdfu_proxy_state_t *state, uint32_t target_id, uint32_t now_ms) {
    if (target_id == 0u || state->phase == GDFU_PROXY_STREAMING)
        return false;
    for (size_t i = 0; i < state->beacon_count; ++i) {
        if (state->beacons[i].target_id == target_id &&
            (now_ms - state->beacons[i].last_seen_ms) <= GDFU_PROXY_DISCOVERY_TTL_MS) {
            state->selected_target = target_id;
            state->phase = GDFU_PROXY_SELECTED;
            return true;
        }
    }
    return false;
}

bool gdfu_proxy_start_session(gdfu_proxy_state_t *state, uint64_t session_id, uint32_t now_ms) {
    if (state->phase != GDFU_PROXY_SELECTED || session_id == 0u || state->selected_target == 0u) {
        return false;
    }
    state->session_id = session_id;
    state->next_sequence = 0u;
    state->sent_sequence_end = 0u;
    state->confirmed_offset = 0u;
    state->retries = 0u;
    state->last_peer_ms = now_ms;
    state->last_error = 0u;
    state->phase = GDFU_PROXY_STREAMING;
    return true;
}

bool gdfu_proxy_on_ack(gdfu_proxy_state_t *state, uint64_t session_id, uint32_t sequence,
                       uint32_t confirmed_offset, uint32_t now_ms) {
    if (state->phase != GDFU_PROXY_STREAMING || sequence != state->next_sequence ||
        session_id != state->session_id) {
        return false;
    }
    state->confirmed_offset = confirmed_offset;
    state->next_sequence++;
    state->retries = 0u;
    state->last_peer_ms = now_ms;
    return true;
}

void gdfu_proxy_on_nack(gdfu_proxy_state_t *state, uint8_t error_code) {
    state->last_error = error_code;
    state->retries = GDFU_MAX_RETRIES + 1u;
}

void gdfu_proxy_on_peer_traffic(gdfu_proxy_state_t *state, uint32_t now_ms) {
    state->last_peer_ms = now_ms;
}

bool gdfu_proxy_session_expired(const gdfu_proxy_state_t *state, uint32_t now_ms) {
    if (state->phase != GDFU_PROXY_STREAMING)
        return false;
    return (now_ms - state->last_peer_ms) > GDFU_PROXY_SESSION_TIMEOUT_MS;
}

void gdfu_proxy_abort(gdfu_proxy_state_t *state) {
    state->phase = GDFU_PROXY_IDLE;
    state->selected_target = 0u;
    state->session_id = 0u;
    state->next_sequence = 0u;
    state->sent_sequence_end = 0u;
    state->confirmed_offset = 0u;
    state->retries = 0u;
    state->last_error = 0u;
}

bool gdfu_proxy_can_retry(const gdfu_proxy_state_t *state) {
    return state->retries <= GDFU_MAX_RETRIES;
}

void gdfu_proxy_note_retx(gdfu_proxy_state_t *state) { state->retries++; }

/* Serial-number comparison: true when a is after b, across uint32 wraparound. */
static bool seq_after(uint32_t a, uint32_t b) { return (int32_t)(a - b) > 0; }

void gdfu_proxy_note_sent(gdfu_proxy_state_t *state, uint32_t sequence) {
    const uint32_t end = sequence + 1u;
    if (seq_after(end, state->sent_sequence_end))
        state->sent_sequence_end = end;
}

uint32_t gdfu_proxy_abort_sequence(const gdfu_proxy_state_t *state) {
    return seq_after(state->next_sequence, state->sent_sequence_end) ? state->next_sequence
                                                                     : state->sent_sequence_end;
}

bool gdfu_proxy_tx_power_valid(uint8_t dbm) { return dbm >= GDFU_MIN_TX_POWER_DBM && dbm <= GDFU_MAX_TX_POWER_DBM; }
