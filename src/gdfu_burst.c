#include "gdfu_burst.h"
#include <string.h>

void gdfu_burst_begin(gdfu_burst_t *b, uint32_t sequence, uint32_t offset) {
    b->next = 0; b->sequence = sequence; b->offset = offset; b->frame_tx = 0;
}
bool gdfu_burst_next(gdfu_burst_t *b, const gdfu_burst_chunk_t *q, size_t count, bool fast, size_t window, gdfu_burst_frame_t *f) {
    size_t i = b->next;
    if (i >= count || i >= window || q[i].length > GDFU_MAX_PAYLOAD) return false;
    uint32_t offset = b->offset;
    for (size_t k = 0; k < i; ++k) offset += q[k].length;
    f->offset = offset; f->sequence = b->sequence + (uint32_t)i;
    f->length = q[i].length;
    memcpy(f->data, q[i].data, f->length);
    f->more = fast && offset != 0 && i + 1 < count && i + 1 < window;
    ++b->next;
    return true;
}
uint32_t gdfu_burst_note_tx(gdfu_burst_t *b) { return ++b->frame_tx; }
bool gdfu_burst_retry(uint32_t *budget, gdfu_burst_frame_t *f, uint32_t max_tx) {
    if (*budget < max_tx) { ++*budget; f->more = false; return true; }
    *budget = 0; return false;
}
bool gdfu_burst_ack(gdfu_burst_t *b, gdfu_burst_chunk_t *q, size_t *count, uint32_t confirmed, size_t *done) {
    uint32_t end = b->offset;
    size_t n = 0;
    while (n < b->next && n < *count && q[n].length <= UINT32_MAX - end && end + q[n].length <= confirmed)
        end += q[n++].length;
    *done = 0;
    if (end != confirmed) return false;
    memmove(q, q + n, (*count - n) * sizeof(*q));
    *count -= n;
    b->offset = end;
    b->sequence += (uint32_t)n;
    b->next -= n;
    *done = n;
    return true;
}
