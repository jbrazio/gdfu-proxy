#include "gdfu_burst.h"
#include "gdfu_radio_settings.h"
#include <assert.h>
#include <string.h>

int main(void) {
    assert(gdfu_profile_bandwidth(1, 11, 22, 33) == 11);
    assert(gdfu_profile_bandwidth(2, 11, 22, 33) == 22);
    assert(gdfu_profile_bandwidth(3, 11, 22, 33) == 33);
    assert(gdfu_profile_bandwidth(99, 11, 22, 33) == 11);
    gdfu_burst_chunk_t q[4] = {0};
    q[0].length = 3; q[1].length = 2; q[2].length = 1; q[3].length = 2;
    memcpy(q[0].data, "abc", 3); memcpy(q[1].data, "de", 2);
    memcpy(q[2].data, "f", 1); memcpy(q[3].data, "gh", 2);
    gdfu_burst_t b;
    gdfu_burst_begin(&b, 10, 100);
    gdfu_burst_frame_t f;
    assert(gdfu_burst_next(&b, q, 4, true, 4, &f));
    assert(f.offset == 100 && f.sequence == 10 && f.more && f.length == 3 && memcmp(f.data, "abc", 3) == 0);
    assert(gdfu_burst_note_tx(&b) == 1);
    assert(gdfu_burst_next(&b, q, 4, true, 4, &f));
    assert(f.offset == 103 && f.sequence == 11 && f.more && memcmp(f.data, "de", 2) == 0);
    assert(gdfu_burst_note_tx(&b) == 2);
    uint32_t budget = 1;
    assert(gdfu_burst_retry(&budget, &f, 4));
    assert(f.offset == 103 && f.sequence == 11 && !f.more && memcmp(f.data, "de", 2) == 0);
    assert(gdfu_burst_note_tx(&b) == 3);
    size_t count = 4, done = 0;
    assert(!gdfu_burst_ack(&b, q, &count, 106, &done)); /* unsent third chunk */
    assert(count == 4 && !memcmp(q[0].data, "abc", 3));
    assert(!gdfu_burst_ack(&b, q, &count, 104, &done));
    assert(!gdfu_burst_ack(&b, q, &count, 99, &done));
    assert(gdfu_burst_ack(&b, q, &count, 103, &done));
    assert(done == 1 && count == 3 && !memcmp(q[0].data, "de", 2));
    assert(b.offset == 103 && b.sequence == 11 && b.next == 1);
    assert(gdfu_burst_ack(&b, q, &count, 103, &done) && done == 0 && count == 3);
    gdfu_burst_begin(&b, 12, 103);
    assert(gdfu_burst_note_tx(&b) == 1);
    assert(gdfu_burst_next(&b, q, count, true, 4, &f));
    assert(gdfu_burst_next(&b, q, count, true, 4, &f));
    assert(gdfu_burst_next(&b, q, count, true, 4, &f));
    assert(!f.more && f.offset == 106 && f.sequence == 14 && !memcmp(f.data, "gh", 2));
    assert(!gdfu_burst_next(&b, q, count, true, 4, &f));
    assert(gdfu_burst_ack(&b, q, &count, 103, &done) && done == 0 && count == 3);
    assert(gdfu_burst_ack(&b, q, &count, 108, &done) && done == 3 && count == 0);
    assert(b.offset == 108 && b.sequence == 15 && b.next == 0);
    gdfu_burst_begin(&b, 0, 0);
    assert(gdfu_burst_next(&b, q, 1, true, 4, &f) && !f.more);
    budget = 1;
    assert(gdfu_burst_retry(&budget, &f, 4) && budget == 2);
    assert(gdfu_burst_retry(&budget, &f, 4) && budget == 3);
    assert(gdfu_burst_retry(&budget, &f, 4) && budget == 4);
    assert(!gdfu_burst_retry(&budget, &f, 4) && budget == 0);
    return 0;
}
