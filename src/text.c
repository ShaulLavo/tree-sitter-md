#include "text.h"
#include "resolver.h"

static void text_invalidate_cache(TextSeq *t) {
  t->cache_idx = 0;
  t->cache_start = 0;
  t->cache_end = 0;
  t->prefix_dirty = true;
}

static void count_specials(const uint16_t *units, uint32_t len, uint32_t *lf, uint32_t *nul) {
  uint32_t lfs = 0, nuls = 0;
  for (uint32_t i = 0; i < len; i++) {
    if (units[i] == '\n')
      lfs++;
    else if (units[i] == 0)
      nuls++;
  }
  *lf = lfs;
  *nul = nuls;
}

static TextChunk make_chunk(const uint16_t *units, uint32_t len) {
  TextChunk c = {0};
  if (!len)
    return c;
  uint32_t cap = len < TEXT_CHUNK_TARGET ? TEXT_CHUNK_TARGET : len;
  c.units = malloc(cap * sizeof(uint16_t));
  if (!c.units)
    abort();
  memcpy(c.units, units, len * sizeof(uint16_t));
  c.len = len;
  c.cap = cap;
  count_specials(units, len, &c.lf_count, &c.nul_count);
  return c;
}

static void clear_chunks(TextSeq *t) {
  for (uint32_t i = 0; i < t->chunk_count; i++)
    free(t->chunks[i].units);
  t->chunk_count = 0;
  t->len = 0;
  t->lf_count = 0;
  text_invalidate_cache(t);
}

void text_free(TextSeq *t) {
  clear_chunks(t);
  free(t->chunks);
  free(t->prefix_units);
  free(t->prefix_lfs);
  *t = (TextSeq){0};
}

static void ensure_prefix(TextSeq *t) {
  if (!t->prefix_dirty)
    return;
  uint32_t needed = t->chunk_count + 1;
  if (needed > t->prefix_cap) {
    uint32_t cap = t->prefix_cap ? t->prefix_cap * 2 : 16;
    if (cap < needed)
      cap = needed;
    t->prefix_units = realloc(t->prefix_units, cap * sizeof(uint32_t));
    t->prefix_lfs = realloc(t->prefix_lfs, cap * sizeof(uint32_t));
    if (!t->prefix_units || !t->prefix_lfs)
      abort();
    t->prefix_cap = cap;
  }
  uint32_t u = 0, lf = 0;
  for (uint32_t i = 0; i < t->chunk_count; i++) {
    t->prefix_units[i] = u;
    t->prefix_lfs[i] = lf;
    u += t->chunks[i].len;
    lf += t->chunks[i].lf_count;
  }
  t->prefix_units[t->chunk_count] = u;
  t->prefix_lfs[t->chunk_count] = lf;
  t->prefix_dirty = false;
}

uint32_t text_locate(TextSeq *t, uint32_t pos, uint32_t *chunk_start) {
  if (pos >= t->cache_start && pos < t->cache_end) {
    *chunk_start = t->cache_start;
    return t->cache_idx;
  }
  ensure_prefix(t);
  uint32_t lo = 0, hi = t->chunk_count;
  while (lo + 1 < hi) {
    uint32_t mid = lo + (hi - lo) / 2;
    if (t->prefix_units[mid] <= pos)
      lo = mid;
    else
      hi = mid;
  }
  t->cache_idx = lo;
  t->cache_start = t->prefix_units[lo];
  t->cache_end = t->prefix_units[lo + 1];
  *chunk_start = t->cache_start;
  return lo;
}

uint16_t text_raw_at_slow(TextSeq *t, uint32_t pos) {
  uint32_t chunk_start = 0;
  uint32_t idx = text_locate(t, pos, &chunk_start);
  return t->chunks[idx].units[pos - chunk_start];
}

uint16_t text_at_cb(const void *ctx, uint32_t pos) {
  return text_seq_at((const TextSeq *)ctx, pos);
}

void text_set(TextSeq *t, const uint16_t *units, uint32_t len) {
  clear_chunks(t);
  if (!len)
    return;
  uint32_t count = (len + TEXT_CHUNK_TARGET - 1) / TEXT_CHUNK_TARGET;
  reserve((void **)&t->chunks, &t->chunk_cap, count, sizeof(TextChunk));
  uint32_t pos = 0, total_lf = 0;
  while (pos < len) {
    uint32_t take = len - pos;
    if (take > TEXT_CHUNK_TARGET)
      take = TEXT_CHUNK_TARGET;
    TextChunk c = make_chunk(units + pos, take);
    total_lf += c.lf_count;
    t->chunks[t->chunk_count++] = c;
    pos += take;
  }
  t->len = len;
  t->lf_count = total_lf;
  text_invalidate_cache(t);
}

static void remove_chunk(TextSeq *t, uint32_t idx) {
  free(t->chunks[idx].units);
  uint32_t tail = t->chunk_count - idx - 1;
  if (tail)
    memmove(t->chunks + idx, t->chunks + idx + 1, tail * sizeof(TextChunk));
  t->chunk_count--;
}

static void try_merge_right(TextSeq *t, uint32_t idx) {
  if (idx + 1 >= t->chunk_count)
    return;
  TextChunk *left = &t->chunks[idx];
  TextChunk *right = &t->chunks[idx + 1];
  if (left->len >= 512 || left->len + right->len > TEXT_CHUNK_TARGET)
    return;
  uint32_t total = left->len + right->len;
  reserve((void **)&left->units, &left->cap, total, sizeof(uint16_t));
  memcpy(left->units + left->len, right->units, right->len * sizeof(uint16_t));
  left->len = total;
  left->lf_count += right->lf_count;
  left->nul_count += right->nul_count;
  t->units_moved += right->len;
  remove_chunk(t, idx + 1);
}

static bool splice_single_chunk(TextSeq *t, uint32_t a, uint32_t b, const uint16_t *ins,
                                uint32_t ins_len) {
  uint32_t chunk_start = 0, idx = 0;
  if (a < t->len) {
    idx = text_locate(t, a, &chunk_start);
  } else {
    idx = t->chunk_count - 1;
    chunk_start = t->len - t->chunks[idx].len;
  }
  TextChunk *c = &t->chunks[idx];
  if (b > chunk_start + c->len)
    return false;
  uint32_t del_len = b - a;
  uint32_t next_len = c->len - del_len + ins_len;
  if (next_len > TEXT_CHUNK_MAX)
    return false;
  uint32_t local_a = a - chunk_start, local_b = b - chunk_start;
  uint32_t del_lf = 0, del_nul = 0, ins_lf = 0, ins_nul = 0;
  count_specials(c->units + local_a, del_len, &del_lf, &del_nul);
  count_specials(ins, ins_len, &ins_lf, &ins_nul);
  if (next_len > c->cap)
    reserve((void **)&c->units, &c->cap, next_len, sizeof(uint16_t));
  uint32_t tail = c->len - local_b;
  if (tail && ins_len != del_len) {
    memmove(c->units + local_a + ins_len, c->units + local_b, tail * sizeof(uint16_t));
    t->units_moved += tail;
  }
  if (ins_len)
    memcpy(c->units + local_a, ins, ins_len * sizeof(uint16_t));
  c->len = next_len;
  c->lf_count = c->lf_count - del_lf + ins_lf;
  c->nul_count = c->nul_count - del_nul + ins_nul;
  t->len = t->len - del_len + ins_len;
  t->lf_count = t->lf_count - del_lf + ins_lf;
  if (c->len == 0)
    remove_chunk(t, idx);
  else
    try_merge_right(t, idx);
  text_invalidate_cache(t);
  return true;
}

typedef struct {
  const uint16_t *ptr[3];
  uint32_t len[3];
  uint32_t seg;
  uint32_t off;
} SliceStream;

static void stream_read(SliceStream *s, uint16_t *dst, uint32_t want) {
  while (want > 0) {
    while (s->seg < 3 && s->off >= s->len[s->seg]) {
      s->seg++;
      s->off = 0;
    }
    uint32_t avail = s->len[s->seg] - s->off;
    uint32_t take = want < avail ? want : avail;
    memcpy(dst, s->ptr[s->seg] + s->off, take * sizeof(uint16_t));
    dst += take;
    s->off += take;
    want -= take;
  }
}

void text_splice(TextSeq *t, uint32_t a, uint32_t b, const uint16_t *ins, uint32_t ins_len) {
  if (a == b && ins_len == 0)
    return;
  if (t->chunk_count == 0) {
    text_set(t, ins, ins_len);
    return;
  }
  if (splice_single_chunk(t, a, b, ins, ins_len))
    return;

  ensure_prefix(t);
  uint32_t start_a = 0, start_b = 0;
  uint32_t idx_a = a < t->len ? text_locate(t, a, &start_a) : t->chunk_count - 1;
  if (a == t->len)
    start_a = t->prefix_units[idx_a];
  uint32_t idx_b = b < t->len ? text_locate(t, b, &start_b) : t->chunk_count - 1;
  if (b == t->len)
    start_b = t->prefix_units[idx_b];
  if (b > a && b == start_b && idx_b > idx_a) {
    idx_b--;
    start_b = t->prefix_units[idx_b];
  }

  uint32_t pre_len = a - start_a;
  uint32_t end_b = start_b + t->chunks[idx_b].len;
  uint32_t suf_len = end_b - b;
  uint16_t *pre = pre_len ? malloc(pre_len * sizeof(uint16_t)) : NULL;
  uint16_t *suf = suf_len ? malloc(suf_len * sizeof(uint16_t)) : NULL;
  if ((pre_len && !pre) || (suf_len && !suf))
    abort();
  if (pre_len)
    memcpy(pre, t->chunks[idx_a].units, pre_len * sizeof(uint16_t));
  if (suf_len)
    memcpy(suf, t->chunks[idx_b].units + (b - start_b), suf_len * sizeof(uint16_t));

  uint32_t old_span = idx_b - idx_a + 1;
  for (uint32_t i = idx_a; i <= idx_b; i++) {
    t->lf_count -= t->chunks[i].lf_count;
    free(t->chunks[i].units);
  }

  uint32_t total = pre_len + ins_len + suf_len;
  uint32_t new_count = total ? (total + TEXT_CHUNK_TARGET - 1) / TEXT_CHUNK_TARGET : 0;
  uint32_t next_chunks = t->chunk_count - old_span + new_count;
  reserve((void **)&t->chunks, &t->chunk_cap, next_chunks, sizeof(TextChunk));

  uint32_t tail_chunks = t->chunk_count - (idx_b + 1);
  if (tail_chunks && new_count != old_span)
    memmove(t->chunks + idx_a + new_count, t->chunks + idx_b + 1, tail_chunks * sizeof(TextChunk));
  t->chunk_count = next_chunks;

  SliceStream stream = {{pre, ins, suf}, {pre_len, ins_len, suf_len}, 0, 0};
  uint32_t rem = total;
  for (uint32_t k = 0; k < new_count; k++) {
    uint32_t take = rem > TEXT_CHUNK_TARGET ? TEXT_CHUNK_TARGET : rem;
    TextChunk c = {0};
    c.cap = TEXT_CHUNK_TARGET;
    c.units = malloc(c.cap * sizeof(uint16_t));
    if (!c.units)
      abort();
    stream_read(&stream, c.units, take);
    c.len = take;
    count_specials(c.units, take, &c.lf_count, &c.nul_count);
    t->lf_count += c.lf_count;
    t->chunks[idx_a + k] = c;
    rem -= take;
  }

  free(pre);
  free(suf);
  t->len = t->len - (b - a) + ins_len;
  t->units_moved += pre_len + suf_len;
  text_invalidate_cache(t);
}

void text_copy_raw(TextSeq *t, uint32_t a, uint32_t b, uint16_t *dst) {
  if (a >= b)
    return;
  uint32_t chunk_start = 0;
  uint32_t idx = text_locate(t, a, &chunk_start);
  uint32_t pos = a;
  while (pos < b) {
    const TextChunk *c = &t->chunks[idx];
    uint32_t local = pos - chunk_start;
    uint32_t avail = c->len - local;
    uint32_t take = b - pos < avail ? b - pos : avail;
    memcpy(dst + (pos - a), c->units + local, take * sizeof(uint16_t));
    pos += take;
    chunk_start += c->len;
    idx++;
  }
}

static uint32_t find_prev_line_start(TextSeq *t, uint32_t idx) {
  while (idx > 0) {
    idx--;
    const TextChunk *c = &t->chunks[idx];
    if (!c->lf_count)
      continue;
    for (uint32_t j = c->len; j > 0; j--) {
      if (c->units[j - 1] == '\n')
        return t->prefix_units[idx] + j;
    }
  }
  return 0;
}

TSPoint text_point(TextSeq *t, uint32_t pos) {
  if (pos == 0 || t->chunk_count == 0)
    return (TSPoint){0, 0};
  if (pos > t->len)
    pos = t->len;
  ensure_prefix(t);
  if (pos == t->len) {
    uint32_t line_start = find_prev_line_start(t, t->chunk_count);
    return (TSPoint){t->lf_count, (pos - line_start) * 2};
  }
  uint32_t chunk_start = 0;
  uint32_t idx = text_locate(t, pos, &chunk_start);
  const TextChunk *c = &t->chunks[idx];
  uint32_t local = pos - chunk_start;
  uint32_t row = t->prefix_lfs[idx];
  uint32_t line_start = UINT32_MAX;
  for (uint32_t j = 0; j < local; j++) {
    if (c->units[j] == '\n') {
      row++;
      line_start = chunk_start + j + 1;
    }
  }
  if (line_start == UINT32_MAX)
    line_start = find_prev_line_start(t, idx);
  return (TSPoint){row, (pos - line_start) * 2};
}

uint32_t text_row_start(TextSeq *t, uint32_t row) {
  if (row == 0 || t->chunk_count == 0)
    return 0;
  if (row > t->lf_count)
    return t->len;
  ensure_prefix(t);
  uint32_t lo = 0, hi = t->chunk_count;
  while (lo + 1 < hi) {
    uint32_t mid = lo + (hi - lo) / 2;
    if (t->prefix_lfs[mid] < row)
      lo = mid;
    else
      hi = mid;
  }
  uint32_t want = row - t->prefix_lfs[lo];
  const TextChunk *c = &t->chunks[lo];
  for (uint32_t j = 0; j < c->len; j++) {
    if (c->units[j] == '\n' && --want == 0)
      return t->prefix_units[lo] + j + 1;
  }
  return t->len;
}
