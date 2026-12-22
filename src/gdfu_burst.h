#ifndef GDFU_BURST_H
#define GDFU_BURST_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "gdfu_config.h"
#ifdef __cplusplus
extern "C" {
#endif
typedef struct { uint8_t data[GDFU_MAX_PAYLOAD]; size_t length; } gdfu_burst_chunk_t;
typedef struct { size_t next; uint32_t sequence, offset, frame_tx; } gdfu_burst_t;
typedef struct { uint8_t data[GDFU_MAX_PAYLOAD]; size_t length; uint32_t sequence, offset; bool more; } gdfu_burst_frame_t;
void gdfu_burst_begin(gdfu_burst_t *burst, uint32_t sequence, uint32_t offset);
bool gdfu_burst_next(gdfu_burst_t *burst, const gdfu_burst_chunk_t *queue, size_t count, bool fast, size_t window, gdfu_burst_frame_t *frame);
uint32_t gdfu_burst_note_tx(gdfu_burst_t *burst);
bool gdfu_burst_retry(uint32_t *budget, gdfu_burst_frame_t *frame, uint32_t max_tx);
bool gdfu_burst_ack(gdfu_burst_t *burst, gdfu_burst_chunk_t *queue, size_t *count, uint32_t confirmed, size_t *done);
#ifdef __cplusplus
}
#endif
#endif
