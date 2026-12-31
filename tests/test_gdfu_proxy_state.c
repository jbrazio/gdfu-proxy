/* Host test for the proxy session/discovery engine. Assert-based, no framework. */
#include "gdfu_proxy_state.h"

#include <stdio.h>
#include <string.h>

static int failures = 0;

#define CHECK(cond)                                                        \
  do                                                                       \
  {                                                                        \
    if (!(cond))                                                           \
    {                                                                      \
      printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);               \
      ++failures;                                                          \
    }                                                                      \
  } while (0)

/* Beacon of a released bootloader: [board:1][caps:1]. */
static void beacon(gdfu_proxy_state_t *s, uint32_t target_id, uint8_t profile, uint8_t board, uint8_t caps,
                   int8_t rssi, uint32_t now_ms)
{
  const uint8_t payload[2] = {board, caps};
  gdfu_proxy_on_beacon(s, target_id, profile, payload, sizeof(payload), rssi, now_ms);
}

/* Beacon of a target with a key; challenge and fingerprint count up from `seed`. */
static void auth_payload(uint8_t out[GDFU_AUTH_BEACON_SIZE], uint8_t caps, uint8_t seed)
{
  out[0] = 5u;
  out[1] = caps;
  for (uint8_t i = 2u; i < GDFU_AUTH_BEACON_SIZE; ++i) out[i] = (uint8_t)(seed + i - 2u);
}

static bool all_zero(const uint8_t *data, size_t length)
{
  for (size_t i = 0; i < length; ++i)
    if (data[i] != 0u) return false;
  return true;
}

static void test_beacon_ttl_and_capacity(void)
{
  gdfu_proxy_state_t s;
  gdfu_proxy_init(&s);

  beacon(&s, 0x01020304u, 1, 0, 0, -60, 1000u);
  beacon(&s, 0x05060708u, 2, 7, 0, -70, 2000u);
  CHECK(s.beacons[0].board == 0 && s.beacons[1].board == 7);
  CHECK(gdfu_proxy_live_beacons(&s, 6000u) == 2);
  CHECK(gdfu_proxy_live_beacons(&s, 16500u) == 1); /* first beacon expired at 1000+15000 */

  for (uint32_t i = 1; i <= GDFU_PROXY_DISCOVERY_CAPACITY; ++i)
  {
    beacon(&s, 0x1000u + i, 1, 0, 0, -50, 7000u + i);
  }
  CHECK(s.beacon_count == GDFU_PROXY_DISCOVERY_CAPACITY);
  /* inserting one more when full evicts the oldest (target 0x1001) */
  beacon(&s, 0x2000u, 1, 0, 0, -50, 7100u);
  CHECK(s.beacon_count == GDFU_PROXY_DISCOVERY_CAPACITY);
  bool oldest_gone = true;
  for (size_t i = 0; i < s.beacon_count; ++i)
  {
    if (s.beacons[i].target_id == 0x1001u) oldest_gone = false;
  }
  CHECK(oldest_gone);
}

static void test_selected_target_caps(void)
{
  gdfu_proxy_state_t s;
  gdfu_proxy_init(&s);
  beacon(&s, 0x01020304u, 1, 1, GDFU_CAP_FAST_LINK, -60, 100u);
  beacon(&s, 0x05060708u, 1, 1, 0, -60, 100u);
  CHECK(gdfu_proxy_target_caps(&s) == 0u); /* nothing selected */
  CHECK(gdfu_proxy_select_target(&s, 0x01020304u, 200u));
  CHECK(gdfu_proxy_target_caps(&s) == GDFU_CAP_FAST_LINK);
  /* A later beacon from an older bootloader (after a downgrade) clears it. */
  beacon(&s, 0x01020304u, 1, 1, 0, -60, 300u);
  CHECK(gdfu_proxy_target_caps(&s) == 0u);
  /* Bit 2 (device keys supported) is kept, without a key and with one. */
  beacon(&s, 0x01020304u, 1, 1, 0x05u, -60, 400u);
  CHECK(gdfu_proxy_target_caps(&s) == 0x05u);
  beacon(&s, 0x01020304u, 1, 1, 0x07u, -60, 500u);
  CHECK(gdfu_proxy_target_caps(&s) == 0x07u);
}

static void test_beacon_payload_lengths(void)
{
  gdfu_proxy_state_t s;
  gdfu_proxy_init(&s);
  uint8_t sealed[GDFU_AUTH_BEACON_SIZE + 1u] = {0};
  auth_payload(sealed, GDFU_CAP_FAST_LINK | GDFU_CAP_AUTH, 0x10u);
  const gdfu_proxy_beacon_t *b = &s.beacons[0];

  gdfu_proxy_on_beacon(&s, 1u, 2, NULL, 0u, -60, 100u);
  CHECK(b->board == 0u && b->caps == 0u);
  CHECK(all_zero(b->challenge, 16u) && all_zero(b->fingerprint, 4u));

  gdfu_proxy_on_beacon(&s, 1u, 2, sealed, 1u, -60, 100u);
  CHECK(b->board == 5u && b->caps == 0u);

  /* Announced, but too short to hold the challenge and fingerprint. */
  const size_t short_lengths[] = {2u, GDFU_AUTH_BEACON_SIZE - 1u};
  for (size_t i = 0; i < 2u; ++i)
  {
    gdfu_proxy_on_beacon(&s, 1u, 2, sealed, short_lengths[i], -60, 100u);
    CHECK(b->board == 5u && b->caps == (GDFU_CAP_FAST_LINK | GDFU_CAP_AUTH));
    CHECK(all_zero(b->challenge, 16u) && all_zero(b->fingerprint, 4u));
  }

  /* 22 bytes, and a later bootloader that appends more. */
  for (size_t length = GDFU_AUTH_BEACON_SIZE; length <= sizeof(sealed); ++length)
  {
    gdfu_proxy_init(&s);
    gdfu_proxy_on_beacon(&s, 1u, 2, sealed, length, -60, 100u);
    CHECK(b->board == 5u && b->caps == (GDFU_CAP_FAST_LINK | GDFU_CAP_AUTH));
    CHECK(memcmp(b->challenge, &sealed[2], 16u) == 0);
    CHECK(memcmp(b->fingerprint, &sealed[18], 4u) == 0);
  }

  /* Key cleared: a 2-byte beacon zeroes the old values. */
  beacon(&s, 1u, 2, 5, 0, -60, 200u);
  CHECK(b->caps == 0u && all_zero(b->challenge, 16u) && all_zero(b->fingerprint, 4u));

  /* 22 bytes without the capability bit are not a challenge. */
  sealed[1] = GDFU_CAP_FAST_LINK;
  gdfu_proxy_on_beacon(&s, 1u, 2, sealed, GDFU_AUTH_BEACON_SIZE, -60, 300u);
  CHECK(b->caps == GDFU_CAP_FAST_LINK && all_zero(b->challenge, 16u) && all_zero(b->fingerprint, 4u));
}

static void test_evicted_entry_leaves_no_challenge_behind(void)
{
  gdfu_proxy_state_t s;
  gdfu_proxy_init(&s);
  uint8_t sealed[GDFU_AUTH_BEACON_SIZE];
  uint8_t value[GDFU_TARGET_AUTH_SIZE];
  auth_payload(sealed, GDFU_CAP_AUTH, 0x10u);
  gdfu_proxy_on_beacon(&s, 1u, 1, sealed, sizeof(sealed), -60, 100u);
  CHECK(gdfu_proxy_select_target(&s, 1u, 100u));
  for (uint32_t i = 2u; i <= GDFU_PROXY_DISCOVERY_CAPACITY; ++i) beacon(&s, i, 1, 0, 0, -60, 100u + i);

  beacon(&s, 0x2000u, 1, 7, 0, -60, 200u); /* replaces target 1 */
  CHECK(s.beacons[0].target_id == 0x2000u && s.beacons[0].board == 7u && s.beacons[0].caps == 0u);
  CHECK(all_zero(s.beacons[0].challenge, 16u) && all_zero(s.beacons[0].fingerprint, 4u));
  gdfu_proxy_target_auth(&s, 200u, value); /* the selected target has no entry now */
  CHECK(all_zero(value, sizeof(value)));

  auth_payload(sealed, GDFU_CAP_AUTH, 0x40u);
  gdfu_proxy_on_beacon(&s, 0x3000u, 1, sealed, sizeof(sealed), -60, 300u); /* replaces target 2 */
  CHECK(s.beacons[1].target_id == 0x3000u && memcmp(s.beacons[1].challenge, &sealed[2], 16u) == 0);
}

static void test_target_auth_value(void)
{
  gdfu_proxy_state_t s;
  gdfu_proxy_init(&s);
  uint8_t sealed[GDFU_AUTH_BEACON_SIZE];
  uint8_t value[GDFU_TARGET_AUTH_SIZE];
  const uint8_t caps = GDFU_CAP_FAST_LINK | GDFU_CAP_AUTH;
  const uint8_t head[5] = {0x01, 0x02, 0x03, 0x04, caps};
  auth_payload(sealed, caps, 0x10u);
  gdfu_proxy_on_beacon(&s, 0x01020304u, 1, sealed, sizeof(sealed), -60, 1000u);
  beacon(&s, 0x05060708u, 1, 1, GDFU_CAP_FAST_LINK, -60, 1000u);

  memset(value, 0xAA, sizeof(value));
  gdfu_proxy_target_auth(&s, 1000u, value); /* nothing selected */
  CHECK(all_zero(value, sizeof(value)));

  CHECK(gdfu_proxy_select_target(&s, 0x01020304u, 1000u));
  gdfu_proxy_target_auth(&s, 1000u, value);
  CHECK(memcmp(value, head, 5u) == 0 && memcmp(&value[5], &sealed[2], 20u) == 0);

  /* A new beacon brings a new challenge; another target's beacon does not matter. */
  auth_payload(sealed, caps, 0x80u);
  gdfu_proxy_on_beacon(&s, 0x01020304u, 1, sealed, sizeof(sealed), -60, 6000u);
  beacon(&s, 0x05060708u, 1, 1, GDFU_CAP_FAST_LINK, -60, 6001u);
  gdfu_proxy_target_auth(&s, 6001u, value);
  CHECK(memcmp(value, head, 5u) == 0 && memcmp(&value[5], &sealed[2], 20u) == 0);

  gdfu_proxy_target_auth(&s, 6000u + GDFU_PROXY_DISCOVERY_TTL_MS, value); /* last live moment */
  CHECK(!all_zero(value, sizeof(value)));
  gdfu_proxy_target_auth(&s, 6000u + GDFU_PROXY_DISCOVERY_TTL_MS + 1u, value);
  CHECK(all_zero(value, sizeof(value)));

  gdfu_proxy_abort(&s);
  gdfu_proxy_target_auth(&s, 6001u, value);
  CHECK(all_zero(value, sizeof(value)));

  /* Released target: ID and capabilities, zero challenge and fingerprint. */
  const uint8_t released[5] = {0x05, 0x06, 0x07, 0x08, GDFU_CAP_FAST_LINK};
  CHECK(gdfu_proxy_select_target(&s, 0x05060708u, 6001u));
  gdfu_proxy_target_auth(&s, 6001u, value);
  CHECK(memcmp(value, released, 5u) == 0 && all_zero(&value[5], 20u));
}

static void test_select_requires_live_beacon(void)
{
  gdfu_proxy_state_t s;
  gdfu_proxy_init(&s);
  beacon(&s, 0xAABBCCDDu, 1, 0, 0, -55, 100u);
  CHECK(gdfu_proxy_select_target(&s, 0xAABBCCDDu, 300u));
  CHECK(s.phase == GDFU_PROXY_SELECTED);
  CHECK(!gdfu_proxy_select_target(&s, 0xDEADBEEFu, 400u));
  /* beacon older than TTL cannot be selected */
  gdfu_proxy_state_t t;
  gdfu_proxy_init(&t);
  beacon(&t, 0x11223344u, 1, 0, 0, -55, 100u);
  CHECK(!gdfu_proxy_select_target(&t, 0x11223344u, 100u + GDFU_PROXY_DISCOVERY_TTL_MS + 1u));
}

static void test_start_session_rules(void)
{
  gdfu_proxy_state_t s;
  gdfu_proxy_init(&s);
  CHECK(!gdfu_proxy_start_session(&s, 42u, 10u)); /* no selection */
  beacon(&s, 0xAABBCCDDu, 1, 0, 0, -55, 10u);
  CHECK(gdfu_proxy_select_target(&s, 0xAABBCCDDu, 20u));
  CHECK(!gdfu_proxy_start_session(&s, 0u, 30u)); /* zero session invalid */
  CHECK(gdfu_proxy_start_session(&s, 42u, 30u));
  CHECK(s.phase == GDFU_PROXY_STREAMING);
  CHECK(s.next_sequence == 0u);
  CHECK(!gdfu_proxy_start_session(&s, 43u, 40u)); /* already streaming */
}

static void test_ack_advances_and_retries(void)
{
  gdfu_proxy_state_t s;
  gdfu_proxy_init(&s);
  beacon(&s, 1u, 1, 0, 0, -50, 0u);
  gdfu_proxy_select_target(&s, 1u, 0u);
  gdfu_proxy_start_session(&s, 7u, 0u);
  s.next_sequence = 3u;
  s.confirmed_offset = 96u;

  /* stale sequence is ignored */
  CHECK(!gdfu_proxy_on_ack(&s, 7u, 2u, 96u, 10u));
  /* wrong session id is ignored */
  CHECK(!gdfu_proxy_on_ack(&s, 99u, 3u, 192u, 10u));
  CHECK(gdfu_proxy_on_ack(&s, 7u, 3u, 192u, 10u));
  CHECK(s.confirmed_offset == 192u);
  CHECK(s.next_sequence == 4u);
  CHECK(s.retries == 0u);

  gdfu_proxy_note_retx(&s);
  CHECK(s.retries == 1u);
  CHECK(gdfu_proxy_can_retry(&s));
  for (int i = 0; i < 10; ++i) gdfu_proxy_note_retx(&s);
  CHECK(!gdfu_proxy_can_retry(&s));
}

static void test_tx_power_range(void)
{
  CHECK(!gdfu_proxy_tx_power_valid(9u));
  CHECK(gdfu_proxy_tx_power_valid(10u));
  CHECK(gdfu_proxy_tx_power_valid(22u));
  CHECK(!gdfu_proxy_tx_power_valid(23u));
}

static void test_nack_is_terminal_protocol_result(void)
{
  gdfu_proxy_state_t s;
  gdfu_proxy_init(&s);
  beacon(&s, 1u, 1, 0, 0, -50, 0u);
  gdfu_proxy_select_target(&s, 1u, 0u);
  gdfu_proxy_start_session(&s, 7u, 0u);

  gdfu_proxy_on_nack(&s, 9u);
  CHECK(s.last_error == 9u);
  CHECK(s.retries == GDFU_MAX_RETRIES + 1u);
  CHECK(!gdfu_proxy_can_retry(&s));
}

static void test_session_expiry_and_abort(void)
{
  gdfu_proxy_state_t s;
  gdfu_proxy_init(&s);
  beacon(&s, 1u, 1, 0, 0, -50, 0u);
  gdfu_proxy_select_target(&s, 1u, 0u);
  gdfu_proxy_start_session(&s, 9u, 100u);
  gdfu_proxy_on_peer_traffic(&s, 20000u);
  CHECK(!gdfu_proxy_session_expired(&s, 40000u));
  CHECK(gdfu_proxy_session_expired(&s, 20000u + GDFU_PROXY_SESSION_TIMEOUT_MS + 1u));

  gdfu_proxy_abort(&s);
  CHECK(s.phase == GDFU_PROXY_IDLE);
  CHECK(s.session_id == 0u);
  CHECK(s.selected_target == 0u);
  CHECK(s.next_sequence == 0u);
  CHECK(s.confirmed_offset == 0u);
}

static void test_two_proxies_independent_selection(void)
{
  /* Proxies A and B in the same vicinity are two independent state machines
   * over the same beacon stream: each must select its own target and reject
   * the other proxy's traffic (session isolation without any shared state). */
  gdfu_proxy_state_t a;
  gdfu_proxy_state_t b;
  gdfu_proxy_init(&a);
  gdfu_proxy_init(&b);

  /* Same two beacons reach both proxies. */
  beacon(&a, 0xAAAA0001u, 1, 0, 0, -60, 100u);
  beacon(&a, 0xAAAA0002u, 1, 0, 0, -70, 110u);
  beacon(&b, 0xAAAA0001u, 1, 0, 0, -65, 100u);
  beacon(&b, 0xAAAA0002u, 1, 0, 0, -75, 110u);

  /* A selects target 1, B selects target 2 — independent. */
  CHECK(gdfu_proxy_select_target(&a, 0xAAAA0001u, 200u));
  CHECK(gdfu_proxy_select_target(&b, 0xAAAA0002u, 210u));
  CHECK(a.selected_target == 0xAAAA0001u);
  CHECK(b.selected_target == 0xAAAA0002u);
  CHECK(a.phase == GDFU_PROXY_SELECTED);
  CHECK(b.phase == GDFU_PROXY_SELECTED);

  /* Sessions start; ACKs addressed to the other session must be rejected. */
  CHECK(gdfu_proxy_start_session(&a, 0x1111u, 250u));
  CHECK(gdfu_proxy_start_session(&b, 0x2222u, 260u));
  a.next_sequence = 0u;
  b.next_sequence = 0u;

  /* A receives B's ACK (wrong session): ignored, state unchanged. */
  CHECK(!gdfu_proxy_on_ack(&a, 0x2222u, 0u, 192u, 300u)); /* B's session */
  CHECK(a.confirmed_offset == 0u);
  CHECK(a.next_sequence == 0u);
  /* B receives A's ACK (wrong session): ignored, state unchanged. */
  CHECK(!gdfu_proxy_on_ack(&b, 0x1111u, 0u, 192u, 310u)); /* A's session */
  CHECK(b.confirmed_offset == 0u);

  /* Correct ACKs advance only their own machine. */
  CHECK(gdfu_proxy_on_ack(&a, 0x1111u, 0u, 192u, 320u));
  CHECK(a.confirmed_offset == 192u);
  CHECK(a.next_sequence == 1u);
  CHECK(b.confirmed_offset == 0u);

  /* A aborts; B's active session is untouched. */
  gdfu_proxy_abort(&a);
  CHECK(a.phase == GDFU_PROXY_IDLE);
  CHECK(b.phase == GDFU_PROXY_STREAMING);
  CHECK(b.session_id == 0x2222u);
}

/* Issue #38: ABORT after cancelling DATA reused the DATA frame's sequence, so
 * the late DATA ACK (which echoes it) was taken as the ABORT's ACK. */
static void test_abort_sequence_never_aliases_sent_frames(void)
{
  gdfu_proxy_state_t s;
  gdfu_proxy_init(&s);
  beacon(&s, 1u, 1, 0, 0, -50, 0u);
  gdfu_proxy_select_target(&s, 1u, 0u);
  gdfu_proxy_start_session(&s, 7u, 0u);

  /* START in flight (sequence 0): an ABORT now must not take its ACK. */
  gdfu_proxy_note_sent(&s, 0u);
  CHECK(gdfu_proxy_abort_sequence(&s) == 1u);
  CHECK(gdfu_proxy_on_ack(&s, 7u, 0u, 0u, 1u));
  gdfu_proxy_note_sent(&s, 1u); /* SET_TX_POWER */
  CHECK(gdfu_proxy_on_ack(&s, 7u, 1u, 0u, 2u));

  /* Single DATA frame outstanding at the next sequence, no ACK yet. */
  const uint32_t data_seq = s.next_sequence;
  gdfu_proxy_note_sent(&s, data_seq);
  CHECK(s.next_sequence == data_seq); /* unchanged until the ACK */
  CHECK(gdfu_proxy_abort_sequence(&s) != data_seq);
  CHECK(gdfu_proxy_abort_sequence(&s) == data_seq + 1u);

  /* Windowed burst of four, then a resend of its last frame. */
  for (uint32_t i = 0; i < 4u; ++i)
    gdfu_proxy_note_sent(&s, data_seq + i);
  gdfu_proxy_note_sent(&s, data_seq + 3u);
  for (uint32_t i = 0; i < 4u; ++i)
    CHECK(gdfu_proxy_abort_sequence(&s) != data_seq + i);
  CHECK(gdfu_proxy_abort_sequence(&s) == data_seq + 4u);

  /* A failed burst restarts from next_sequence: resending lower sequences
   * must not pull the ABORT sequence back into the used range. */
  gdfu_proxy_note_sent(&s, data_seq);
  CHECK(gdfu_proxy_abort_sequence(&s) == data_seq + 4u);

  /* Session reset starts the range again. */
  gdfu_proxy_abort(&s);
  CHECK(s.sent_sequence_end == 0u);
}

static void test_abort_sequence_wraps(void)
{
  gdfu_proxy_state_t s;
  gdfu_proxy_init(&s);
  s.phase = GDFU_PROXY_STREAMING;
  s.next_sequence = 0xFFFFFFFEu;
  s.sent_sequence_end = 0xFFFFFFFEu;
  /* Burst across the wrap: 0xFFFFFFFE, 0xFFFFFFFF, 0, 1. */
  gdfu_proxy_note_sent(&s, 0xFFFFFFFEu);
  gdfu_proxy_note_sent(&s, 0xFFFFFFFFu);
  CHECK(gdfu_proxy_abort_sequence(&s) == 0u);
  gdfu_proxy_note_sent(&s, 0u);
  gdfu_proxy_note_sent(&s, 1u);
  CHECK(gdfu_proxy_abort_sequence(&s) == 2u);
  /* An older frame resent after the wrap does not move the end back. */
  gdfu_proxy_note_sent(&s, 0xFFFFFFFEu);
  CHECK(gdfu_proxy_abort_sequence(&s) == 2u);
}

int main(void)
{
  test_beacon_ttl_and_capacity();
  test_selected_target_caps();
  test_beacon_payload_lengths();
  test_evicted_entry_leaves_no_challenge_behind();
  test_target_auth_value();
  test_select_requires_live_beacon();
  test_start_session_rules();
  test_ack_advances_and_retries();
  test_nack_is_terminal_protocol_result();
  test_tx_power_range();
  test_session_expiry_and_abort();
  test_two_proxies_independent_selection();
  test_abort_sequence_never_aliases_sent_frames();
  test_abort_sequence_wraps();

  if (failures != 0)
  {
    printf("%d failure(s)\n", failures);
    return 1;
  }
  printf("all proxy state tests passed\n");
  return 0;
}
