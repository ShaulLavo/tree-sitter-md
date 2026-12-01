#ifndef TSMD_TEXT_H
#define TSMD_TEXT_H
#include "tree_sitter/api.h"
#include <stdbool.h>
#include <stdint.h>

#define TEXT_CHUNK_MAX 4096u
#define TEXT_CHUNK_TARGET 2048u

typedef struct {
  uint16_t *units;
  uint32_t len;
  uint32_t cap;
  uint32_t lf_count;
  uint32_t nul_count;
} TextChunk;

typedef struct {
  TextChunk *chunks;
  uint32_t chunk_count;
  uint32_t chunk_cap;
  uint32_t len;
  uint32_t lf_count;
  uint32_t *prefix_units;
  uint32_t *prefix_lfs;
  uint32_t prefix_cap;
  bool prefix_dirty;
  uint32_t cache_idx;
  uint32_t cache_start;
  uint32_t cache_end;
  uint64_t units_moved;
  uint64_t lines_shifted;
} TextSeq;

void text_free(TextSeq *t);
void text_set(TextSeq *t, const uint16_t *units, uint32_t len);
void text_splice(TextSeq *t, uint32_t a, uint32_t b, const uint16_t *ins, uint32_t ins_len);
uint32_t text_locate(TextSeq *t, uint32_t pos, uint32_t *chunk_start);
uint16_t text_raw_at_slow(TextSeq *t, uint32_t pos);
void text_copy_raw(TextSeq *t, uint32_t a, uint32_t b, uint16_t *dst);
TSPoint text_point(TextSeq *t, uint32_t pos);
uint32_t text_row_start(TextSeq *t, uint32_t row);
uint16_t text_at_cb(const void *ctx, uint32_t pos);

static inline uint16_t text_seq_raw_at(const TextSeq *t, uint32_t pos) {
  if (pos >= t->cache_start && pos < t->cache_end)
    return t->chunks[t->cache_idx].units[pos - t->cache_start];
  return text_raw_at_slow((TextSeq *)t, pos);
}

static inline uint16_t text_seq_at(const TextSeq *t, uint32_t pos) {
  uint16_t c = text_seq_raw_at(t, pos);
  return c ? c : 0xfffd;
}

static inline uint32_t text_line_count(const TextSeq *t) {
  return t->lf_count + 1;
}
#endif
