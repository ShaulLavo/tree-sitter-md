#include "resolver.h"
#include "autolink.h"
#include "gfm.h"
#include "houdini.h"
#include "utf8.h"
#include <assert.h>
#include <strings.h>

void reserve(void **p, uint32_t *cap, uint32_t n, size_t size) {
  if (n <= *cap)
    return;
  if (!size || (size_t)n > SIZE_MAX / size)
    abort();
  size_t limit = SIZE_MAX / size;
  uint32_t max_elems = limit < UINT32_MAX ? (uint32_t)limit : UINT32_MAX;
  uint32_t next = 16;
  if (*cap)
    next = *cap > max_elems / 2 ? max_elems : *cap * 2;
  if (next > max_elems)
    next = max_elems;
  if (next < n)
    next = n;
  *p = realloc(*p, (size_t)next * size);
  if (!*p)
    abort();
  *cap = next;
}
void word(Words *v, uint32_t x) {
  if (v->n == UINT32_MAX)
    abort();
  reserve((void **)&v->v, &v->cap, v->n + 1, sizeof(*v->v));
  v->v[v->n++] = x;
}
void record(Words *v, uint32_t a, uint32_t b, uint32_t kind, uint32_t extra) {
  word(v, a);
  word(v, b);
  word(v, kind);
  word(v, extra);
}
void link_target(LinkTargets *t, uint32_t start, uint32_t end, uint32_t label_start,
                 uint32_t label_end, const char *url, uint32_t url_len) {
  if (!t)
    return;
  if (url_len > UINT32_MAX - t->url_len)
    abort();
  uint32_t off = t->url_len;
  if (url_len) {
    reserve((void **)&t->urls, &t->url_cap, off + url_len, 1);
    memcpy(t->urls + off, url, url_len);
    t->url_len = off + url_len;
  }
  word(&t->spans, start);
  word(&t->spans, end);
  word(&t->spans, label_start);
  word(&t->spans, label_end);
  word(&t->spans, off);
  word(&t->spans, url_len);
}
static void leaf_clear(Leaf *l) {
  l->n = 0;
  l->starts.n = 0;
  l->ends.n = 0;
}
static void push_character(Leaf *l, uint32_t c, uint32_t a, uint32_t b) {
  uint8_t bytes[4];
  int n = 1;
  if (c < 0x80)
    bytes[0] = c;
  else if (c < 0x800) {
    n = 2;
    bytes[0] = 0xc0 | (c >> 6);
    bytes[1] = 0x80 | (c & 63);
  } else if (c < 0x10000) {
    n = 3;
    bytes[0] = 0xe0 | (c >> 12);
    bytes[1] = 0x80 | ((c >> 6) & 63);
    bytes[2] = 0x80 | (c & 63);
  } else {
    n = 4;
    bytes[0] = 0xf0 | (c >> 18);
    bytes[1] = 0x80 | ((c >> 12) & 63);
    bytes[2] = 0x80 | ((c >> 6) & 63);
    bytes[3] = 0x80 | (c & 63);
  }
  reserve((void **)&l->text, &l->cap, l->n + n + 1, 1);
  memcpy(l->text + l->n, bytes, n);
  l->n += n;
  l->text[l->n] = 0;
  for (int i = 0; i < n; i++) {
    word(&l->starts, a);
    word(&l->ends, b);
  }
}
static uint32_t decode_leaf_scalar(Document *d, uint32_t a, uint32_t b, uint32_t *units) {
  uint32_t c = text_at(d, a);
  *units = 1;
  if (c >= 0xd800 && c < 0xdc00 && a + 1 < b) {
    uint16_t lo = text_at(d, a + 1);
    if (lo >= 0xdc00 && lo < 0xe000) {
      *units = 2;
      return 0x10000 + ((c - 0xd800) << 10) + (lo - 0xdc00);
    }
  }
  if (!c || (c >= 0xd800 && c < 0xe000))
    return 0xfffd;
  return c;
}
// Converts through the end of the current line and returns where it stopped.
static uint32_t push_line_scalar(Document *d, uint32_t a, uint32_t b, bool *line_start) {
  while (a < b) {
    uint32_t first = text_at(d, a);
    if (*line_start && (first == ' ' || first == '\t')) {
      a++;
      continue;
    }
    *line_start = false;
    uint32_t n = 1;
    uint32_t c = decode_leaf_scalar(d, a, b, &n);
    push_character(&d->leaf, c, a, a + n);
    a += n;
    if (c == '\n') {
      *line_start = true;
      return a;
    }
  }
  return a;
}
static uint32_t push_chunk_lines(Document *d, const uint16_t *u, uint32_t chunk_start,
                                 uint32_t a, uint32_t limit, uint32_t b, bool *line_start) {
  while (a < limit) {
    uint16_t c = u[a - chunk_start];
    if (*line_start && (c == ' ' || c == '\t')) {
      a++;
      continue;
    }
    // A line with non-ASCII or NUL goes through the scalar loop to its end; the
    // scalar loop already tests for newline, so pure Unicode text pays nothing.
    if (!c || c >= 0x80)
      return push_line_scalar(d, a, b, line_start);
    *line_start = false;
    uint32_t stop = a;
    do {
      uint16_t value = u[(stop++) - chunk_start];
      if (value == '\n')
        break;
    } while (stop < limit && u[stop - chunk_start] > 0 && u[stop - chunk_start] < 0x80);
    Leaf *l = &d->leaf;
    uint32_t count = stop - a, at = l->n;
    // One index for all three arrays keeps this loop about 10% faster than
    // separate ones; every UTF-8 byte pushed so far has one start and one end.
    assert(l->starts.n == at && l->ends.n == at);
    reserve((void **)&l->text, &l->cap, at + count + 1, 1);
    reserve((void **)&l->starts.v, &l->starts.cap, at + count, sizeof(uint32_t));
    reserve((void **)&l->ends.v, &l->ends.cap, at + count, sizeof(uint32_t));
    for (uint32_t j = 0; j < count; j++) {
      l->text[at + j] = (char)u[a - chunk_start + j];
      l->starts.v[at + j] = a + j;
      l->ends.v[at + j] = a + j + 1;
    }
    l->n += count;
    l->starts.n += count;
    l->ends.n += count;
    l->text[l->n] = 0;
    *line_start = u[stop - 1 - chunk_start] == '\n';
    a = stop;
  }
  return a;
}
static void push_lines(Document *d, uint32_t a, uint32_t b, bool *line_start) {
  while (a < b) {
    uint32_t chunk_start = 0;
    uint32_t idx = text_locate(&d->seq, a, &chunk_start);
    const TextChunk *chunk = &d->seq.chunks[idx];
    uint32_t chunk_end = chunk_start + chunk->len;
    uint32_t limit = b < chunk_end ? b : chunk_end;
    a = push_chunk_lines(d, chunk->units, chunk_start, a, limit, b, line_start);
  }
}
void leaf_single(Document *d, uint32_t a, uint32_t b) {
  leaf_clear(&d->leaf);
  d->leaf.source = &d->seq;
  d->leaf.source_end = b;
  bool line_start = true;
  push_lines(d, a, b, &line_start);
  word(&d->leaf.starts, b);
}
static uint32_t push_continuations(Document *d, TSNode node, uint32_t from, bool *line_start) {
  for (uint32_t i = 0; i < ts_node_named_child_count(node); i++) {
    TSNode c = ts_node_named_child(node, i);
    if (is(c, d->ids.block_continuation)) {
      if (start(c) < from)
        continue;
      push_lines(d, from, start(c), line_start);
      from = end(c);
      continue;
    }
    if (ts_node_named_child_count(c) && end(c) > from)
      from = push_continuations(d, c, from, line_start);
  }
  return from;
}
static uint32_t push_block_tail(Document *d, TSNode node, uint32_t from, bool *line_start) {
  from = push_continuations(d, node, from, line_start);
  if (from < end(node))
    push_lines(d, from, end(node), line_start);
  return end(node);
}
static void push_task_prefix(Document *d, GfmTaskItem task, uint32_t limit, bool *line_start) {
  if (ts_node_is_null(task.task)) return;
  uint32_t from = start(task.task);
  if (task.cont_end > task.cont_start && task.cont_start >= from && task.cont_end <= limit) {
    push_lines(d, from, task.cont_start, line_start);
    from = task.cont_end;
  }
  push_lines(d, from, limit, line_start);
}
bool leaf_lazy_definition_line(Document *d, TSNode paragraph) {
  if (!is(ts_node_parent(paragraph), d->ids.block_quote)) return false;
  TSNode previous = ts_node_prev_named_sibling(paragraph);
  if (!is(previous, d->ids.reference_definition)) return false;
  uint32_t count = ts_node_named_child_count(previous);
  if (!count) return false;
  TSNode tail = ts_node_named_child(previous, count - 1);
  if (!is(tail, d->ids.block_continuation) || end(tail) != start(paragraph)) return false;
  uint32_t unmatched_quotes = 0;
  for (TSNode container = ts_node_parent(paragraph); !ts_node_is_null(container);
       container = ts_node_parent(container)) {
    if (is(container, d->ids.block_quote)) unmatched_quotes++;
  }
  // The scanner's continuation token contains matched prefixes from outer to inner.
  for (uint32_t at = start(tail); at < end(tail); at++) {
    if (text_at(d, at) == ' ' || text_at(d, at) == '\t') continue;
    if (text_at(d, at) != '>') return false;
    if (--unmatched_quotes == 0) return false;
  }
  return true;
}

uint32_t source_column(Document *d, uint32_t a) {
  uint32_t line = a, column = 0;
  while (line && text_at(d, line - 1) != '\n' && text_at(d, line - 1) != '\r') line--;
  for (; line < a; line++) column += text_at(d, line) == '\t' ? 4 - column % 4 : 1;
  return column;
}
uint32_t list_item_indent(Document *d, TSNode item) {
  TSNode marker = ts_node_named_child(item, 0); uint32_t a = start(marker), b = end(marker);
  uint32_t original = source_column(d, a), column = original;
  while (a < b && ws(text_at(d, a))) { column += text_at(d, a) == '\t' ? 4 - column % 4 : 1; a++; }
  while (a < b && !ws(text_at(d, a))) { column++; a++; }
  uint32_t padding = column;
  while (a < b && ws(text_at(d, a))) { column += text_at(d, a) == '\t' ? 4 - column % 4 : 1; a++; }
  uint32_t spaces = column - padding;
  return padding - original + (spaces == 0 || spaces > 4 ? 1 : spaces);
}
static uint32_t prefix_width(Document *d, uint32_t at) {
  return text_at(d, at) == '\t' ? 4 - source_column(d, at) % 4 : 1;
}
static bool definition_prefix(Document *d, TSNode container, uint32_t *at,
                              uint32_t limit, uint32_t *padding) {
  if (is(container, d->ids.list_item)) {
    uint32_t required = list_item_indent(d, container);
    while (*padding < required && *at < limit && (text_at(d, *at) == ' ' || text_at(d, *at) == '\t')) {
      *padding += prefix_width(d, *at); (*at)++;
    }
    if (*padding < required) return false;
    *padding -= required;
    return true;
  }
  while (*at < limit && (text_at(d, *at) == ' ' || text_at(d, *at) == '\t')) (*at)++;
  if (*at == limit || text_at(d, *at) != '>') return false;
  (*at)++; *padding = 0;
  if (*at == limit) return true;
  if (text_at(d, *at) == ' ') { (*at)++; return true; }
  if (text_at(d, *at) == '\t') { *padding = prefix_width(d, *at) - 1; (*at)++; }
  return true;
}
uint32_t leaf_definition_padding(Document *d, TSNode paragraph) {
  if (!leaf_lazy_definition_line(d, paragraph)) return 0;
  TSNode previous = ts_node_prev_named_sibling(paragraph);
  TSNode tail = ts_node_named_child(previous, ts_node_named_child_count(previous) - 1);
  TSNode path[200]; uint32_t count = 0;
  for (TSNode n = ts_node_parent(paragraph); !ts_node_is_null(n); n = ts_node_parent(n)) {
    if (count == 200) break;
    if (is(n, d->ids.list_item) || is(n, d->ids.block_quote)) path[count++] = n;
  }
  uint32_t at = start(tail), padding = 0;
  while (count) {
    if (!definition_prefix(d, path[--count], &at, end(tail), &padding)) break;
  }
  return padding;
}

static void push_canonical_lines(Document *d, uint32_t a, uint32_t b, bool *line_start) {
  if (!d->footnote_parent) { push_lines(d, a, b, line_start); return; }
  while (a < b) {
    *line_start = false;
    a = push_line_scalar(d, a, b, line_start);
  }
}

static bool prepared_lazy_prefix(Document *d, TSNode node) {
  if (!d->footnote_parent) return false;
  for (uint32_t at = start(node); at < end(node); at++)
    if (text_at(d, at) != ' ' && text_at(d, at) != '\t') return false;
  return footnote_lazy_continuation(d, start(node));
}

static uint32_t continuation_padding(Document *d, TSNode paragraph, TSNode continuation) {
  TSNode path[200]; uint32_t count = 0;
  for (TSNode node = ts_node_parent(paragraph); !ts_node_is_null(node); node = ts_node_parent(node)) {
    if (!is(node, d->ids.list_item) && !is(node, d->ids.block_quote)) continue;
    if (count == 200) return 0;
    path[count++] = node;
  }
  uint32_t at = start(continuation), padding = 0;
  while (count) {
    if (!definition_prefix(d, path[--count], &at, end(continuation), &padding)) return 0;
  }
  return padding;
}

static void push_continuation_padding(Document *d, TSNode continuation, uint32_t padding,
                                       bool ordinary, Words *generated) {
  for (uint32_t j = 0; j < padding; j++) {
    if (ordinary) word(generated, d->leaf.n);
    push_character(&d->leaf, ' ', end(continuation) - 1, end(continuation));
  }
}

static void code_intervals(cmark_node *node, uint32_t offset, Words *intervals) {
  for (cmark_node *n = node; n; n = n->next) {
    if (n->type == CMARK_NODE_CODE) {
      word(intervals, offset + n->source_start);
      word(intervals, offset + n->source_end);
    }
    if (n->first_child) code_intervals(n->first_child, offset, intervals);
  }
}

static void compact_code_padding(Leaf *leaf, const Words *generated, const Words *codes) {
  uint32_t written = 0, next = 0, code = 0;
  for (uint32_t at = 0; at < leaf->n; at++) {
    while (code < codes->n && codes->v[code + 1] <= at) code += 2;
    bool padding = next < generated->n && generated->v[next] == at;
    if (padding) next++;
    if (padding && (code == codes->n || at < codes->v[code])) continue;
    leaf->text[written] = leaf->text[at];
    leaf->starts.v[written] = leaf->starts.v[at];
    leaf->ends.v[written++] = leaf->ends.v[at];
  }
  leaf->n = leaf->starts.n = leaf->ends.n = written;
  leaf->text[written] = 0;
}

static void retain_code_padding(Document *d, Words *generated) {
  if (!generated->n) return;
  Leaf *leaf = &d->leaf;
  cmark_reference_map *defs = cmark_reference_map_new(cmark_get_default_mem_allocator());
  uint32_t body = strip_definitions(leaf, defs, NULL);
  cmark_node *root = cmark_node_new(CMARK_NODE_PARAGRAPH);
  root->data = (unsigned char *)leaf->text + body;
  root->len = leaf->n - body;
  root->start_line = root->start_column = 1;
  defs->match_autolink = tsmd_gfm_autolink_match;
  // Only tab-spill leaves pay for classification; ordinary breaks keep their bytes.
  cmark_inline_source source = {text_at_cb, leaf->source, leaf->starts.v + body};
  cmark_parse_inlines(cmark_get_default_mem_allocator(), root, defs,
                      (d->gfm ? CMARK_OPT_GFM : 0) | (d->cjk ? CMARK_OPT_CJK : 0) |
                        (d->math ? CMARK_OPT_MATH : 0), NULL, &source);
  Words codes = {0};
  code_intervals(root->first_child, body, &codes);
  root->data = NULL;
  root->len = 0;
  cmark_node_free(root);
  cmark_reference_map_free(defs);
  compact_code_padding(leaf, generated, &codes);
  free(codes.v);
  free(generated->v);
}

void leaf_build_with_task(Document *d, TSNode node, int kind, GfmTaskItem task) {
  leaf_clear(&d->leaf);
  d->leaf.source = &d->seq;
  d->leaf.source_end = end(node);
  TSNode in = {0};
  uint32_t count = ts_node_named_child_count(node);
  for (uint32_t i = 0; i < count; i++) {
    TSNode c = ts_node_named_child(node, i);
    if (is(c, d->ids.inline_node)) {
      in = c;
      break;
    }
  }
  if (ts_node_is_null(in)) {
    word(&d->leaf.starts, end(node));
    return;
  }
  uint32_t a = start(in), b = end(in);
  for (uint32_t i = 0; i < count; i++) {
    TSNode c = ts_node_named_child(node, i);
    if (is(c, d->ids.task_checked) || is(c, d->ids.task_unchecked)) a = start(node);
  }
  if (kind == ATX) {
    while (a < b && ws(text_at(d, a)))
      a++;
    while (b > a && ws(text_at(d, b - 1)))
      b--;
    uint32_t h = b;
    while (h > a && text_at(d, h - 1) == '#')
      h--;
    bool closed = h < b && (h == a || text_at(d, h - 1) == ' ' || text_at(d, h - 1) == '\t');
    if (closed)
      b = h;
    while (b > a && ws(text_at(d, b - 1)))
      b--;
    leaf_single(d, a, closed ? b : end(in));
    d->leaf.source_end = closed ? b : end(node);
    return;
  }
  // The first body line after a definition can already be a lazy continuation.
  bool lazy = kind == PARAGRAPH && leaf_lazy_definition_line(d, node);
  bool line_start = !lazy;
  uint32_t padding = lazy ? leaf_definition_padding(d, node) : 0;
  uint32_t prefix = lazy ? start(node) : a;
  // Virtual columns belong to the consumed tab, before any authored inline prefix.
  for (uint32_t i = 0; i < padding; i++) push_character(&d->leaf, ' ', prefix - 1, prefix);
  if (lazy) a = prefix;
  if (kind == PARAGRAPH) push_task_prefix(d, task, a, &line_start);
  Words generated = {0};
  count = ts_node_named_child_count(in);
  for (uint32_t i = 0; i < count; i++) {
    TSNode c = ts_node_named_child(in, i);
    if (!is(c, d->ids.block_continuation))
      continue;
    push_canonical_lines(d, a, start(c), &line_start);
    bool lazy = prepared_lazy_prefix(d, c);
    uint32_t padding = 0;
    if (!lazy && (d->footnote_parent || kind == PARAGRAPH))
      padding = continuation_padding(d, node, c);
    push_continuation_padding(d, c, padding, !d->footnote_parent && kind == PARAGRAPH, &generated);
    a = lazy ? start(c) : end(c);
  }
  push_canonical_lines(d, a, b, &line_start);
  if (kind == PARAGRAPH && b < end(node)) b = push_block_tail(d, node, b, &line_start);
  retain_code_padding(d, &generated);
  word(&d->leaf.starts, b);
}
void leaf_build(Document *d, TSNode node, int kind) {
  leaf_build_with_task(d, node, kind, (GfmTaskItem){0});
}
static void leaf_record(Leaf *l, Words *out, uint32_t a, uint32_t b, uint32_t kind) {
  if (a > b || b > l->n)
    abort();
  uint32_t s = l->starts.v[a], e = b ? l->ends.v[b - 1] : s;
  record(out, s, e < s ? s : e, kind, 0);
}
uint32_t strip_definitions(Leaf *l, cmark_reference_map *map, Words *records) {
  uint32_t pos = 0;
  while (pos < l->n && l->text[pos] == '[') {
    cmark_chunk chunk = {(unsigned char *)l->text + pos, l->n - pos};
    int n = cmark_parse_reference_inline(cmark_get_default_mem_allocator(), &chunk, map);
    if (!n)
      break;
    uint32_t b = pos + n;
    while (b > pos && ws(l->text[b - 1]))
      b--;
    if (records)
      leaf_record(l, records, pos, b, DEF);
    pos += n;
    while (pos < l->n && ws(l->text[pos]))
      pos++;
  }
  return pos;
}
static void dependency(void *ctx, const char *label) {
  Labels *labels = ctx;
  for (uint32_t i = 0; i < labels->n; i++)
    if (!strcmp(labels->v[i], label))
      return;
  reserve((void **)&labels->v, &labels->cap, labels->n + 1, sizeof(char *));
  labels->v[labels->n++] = strdup(label);
}
typedef struct {
  cmark_node *node;
  const cmark_node *checked;
  bool prefix;
} TextCursor;

static bool text_node_matches_prefix(const Leaf *l, const cmark_node *n, uint32_t offset,
                                     TextCursor *cursor) {
  if (cursor->checked == n)
    return cursor->prefix;
  uint32_t len = (uint32_t)n->len;
  uint32_t span = (uint32_t)(n->source_end - n->source_start);
  cursor->checked = n;
  cursor->prefix = len <= span && !memcmp(l->text + offset + n->source_start, n->data, len);
  return cursor->prefix;
}
static void decode_text_node_slice(cmark_strbuf *out, const Leaf *l, const cmark_node *n,
                                   uint32_t offset, uint32_t low, uint32_t high,
                                   TextCursor *cursor) {
  bool prefix = text_node_matches_prefix(l, n, offset, cursor);
  if (prefix && high > (uint32_t)(n->source_start + n->len))
    high = (uint32_t)(n->source_start + n->len);
  if (low >= high)
    return;
  if (prefix) {
    cmark_strbuf_put(out, n->data + (low - n->source_start), (bufsize_t)(high - low));
    return;
  }
  if (low == (uint32_t)n->source_start && high == (uint32_t)n->source_end) {
    cmark_strbuf_put(out, n->data, n->len);
    return;
  }
  cmark_strbuf part = CMARK_BUF_INIT(cmark_get_default_mem_allocator());
  houdini_unescape_html_f(&part, (const unsigned char *)l->text + offset + low,
                          (bufsize_t)(high - low));
  cmark_strbuf_unescape(&part);
  cmark_strbuf_put(out, part.ptr, part.size);
  cmark_strbuf_free(&part);
}
static void emit_autolink_target(const Leaf *leaf, TextCursor *cursor, cmark_node *last,
                                 uint32_t offset, uint32_t x, uint32_t y, uint32_t s, uint32_t e,
                                 bool implicit_mailto, LinkTargets *links) {
  if (!links)
    return;
  cmark_node *cur = cursor->node;
  while (cur && cur != last && (uint32_t)cur->source_end <= x)
    cur = cur->next;
  cursor->node = cur;
  cmark_strbuf value = CMARK_BUF_INIT(cmark_get_default_mem_allocator());
  for (cmark_node *n = cur; n; n = n->next) {
    if ((uint32_t)n->source_start >= y)
      break;
    uint32_t low = x > (uint32_t)n->source_start ? x : (uint32_t)n->source_start;
    uint32_t high = y < (uint32_t)n->source_end ? y : (uint32_t)n->source_end;
    if (low < high)
      decode_text_node_slice(&value, leaf, n, offset, low, high, cursor);
    if ((uint32_t)n->source_end <= y && n != last)
      cursor->node = n->next;
    if (n == last)
      break;
  }
  cmark_strbuf url = CMARK_BUF_INIT(cmark_get_default_mem_allocator());
  if (implicit_mailto)
    cmark_strbuf_puts(&url, "mailto:");
  else if (value.size >= 4 && !strncasecmp((const char *)value.ptr, "www.", 4))
    cmark_strbuf_puts(&url, "http://");
  cmark_strbuf_put(&url, value.ptr, value.size);
  link_target(links, s, e, s, e, (const char *)url.ptr, (uint32_t)url.size);
  cmark_strbuf_free(&url);
  cmark_strbuf_free(&value);
}
static cmark_node *text_run(Leaf *leaf, cmark_node *n, uint32_t offset, Words *out,
                            LinkTargets *links, bool cjk) {
  TextCursor cursor = {.node = n, .checked = NULL, .prefix = false};
  uint32_t a = n->source_start, b = n->source_end;
  while (n->next && n->next->type == CMARK_NODE_TEXT && n->next->source_start == b) {
    n = n->next;
    b = n->source_end;
  }
  Words found = {0};
  autolinks(leaf, offset + a, offset + b, &found, cjk);
  uint32_t at = a;
  for (uint32_t i = 0; i < found.n; i += 4) {
    uint32_t s = found.v[i], e = found.v[i + 1];
    bool implicit_mailto = found.v[i + 3] != 0;
    record(out, s, e, A, 0);
    record(out, s, e, LINK_TEXT, 0);
    while (at < b && leaf->starts.v[offset + at] < s)
      at++;
    uint32_t x = at, y = at;
    while (y < b && leaf->ends.v[offset + y] <= e)
      y++;
    emit_autolink_target(leaf, &cursor, n, offset, x, y, s, e, implicit_mailto, links);
    at = y;
  }
  free(found.v);
  return n;
}
static void record_link_node(Leaf *leaf, const cmark_node *n, uint32_t offset, Words *out,
                             LinkTargets *links) {
  uint32_t s_idx = offset + n->source_start;
  uint32_t e_idx = offset + n->source_end;
  if (e_idx <= s_idx || e_idx > leaf->n)
    return;
  uint32_t link_s = leaf->starts.v[s_idx];
  uint32_t link_e = leaf->ends.v[e_idx - 1];
  uint32_t label_s = link_s, label_e = link_s;
  bool is_gfm_autolink = (n->flags & CMARK_NODE__GFM_AUTOLINK) != 0;
  bool is_angle_autolink = !is_gfm_autolink && n->label_end <= n->label_start &&
                           leaf->text[s_idx] == '<' && e_idx > s_idx + 2;
  if (is_gfm_autolink) {
    leaf_record(leaf, out, s_idx, e_idx, LINK_TEXT);
    label_s = link_s;
    label_e = link_e;
  } else if (is_angle_autolink) {
    leaf_record(leaf, out, s_idx + 1, e_idx - 1, LINK_TEXT);
    label_s = leaf->starts.v[s_idx + 1];
    label_e = leaf->ends.v[e_idx - 2];
  } else if (n->label_end > n->label_start) {
    leaf_record(leaf, out, offset + n->label_start, offset + n->label_end, LINK_TEXT);
    label_s = leaf->starts.v[offset + n->label_start];
    label_e = leaf->ends.v[offset + n->label_end - 1];
  } else if (offset + n->label_start < leaf->n) {
    label_s = leaf->starts.v[offset + n->label_start];
    label_e = label_s;
  }
  const char *url = n->as.link.url ? (const char *)n->as.link.url : "";
  link_target(links, link_s, link_e, label_s, label_e, url, (uint32_t)strlen(url));
}
static void inline_nodes(Leaf *leaf, bool gfm, cmark_node *node, uint32_t offset, Words *out,
                         LinkTargets *links, bool in_link, bool cjk) {
  for (cmark_node *n = node; n; n = n->next) {
    uint32_t kind = 0;
    switch (n->type) {
    case CMARK_NODE_EMPH:
      kind = EM;
      break;
    case CMARK_NODE_STRONG:
      kind = STRONG;
      break;
    case CMARK_NODE_STRIKETHROUGH:
      kind = DEL;
      break;
    case CMARK_NODE_CODE:
      kind = CSPAN;
      break;
    case CMARK_NODE_LINK:
      kind = A;
      break;
    case CMARK_NODE_IMAGE:
      kind = IMG;
      break;
    case CMARK_NODE_HTML_INLINE:
      kind = HTAG;
      break;
    case CMARK_NODE_LINEBREAK:
      kind = BR;
      break;
    }
    if (kind)
      leaf_record(leaf, out, offset + n->source_start, offset + n->source_end, kind);
    if (n->first_child)
      inline_nodes(leaf, gfm, n->first_child, offset, out, links, in_link || kind == A || kind == IMG,
                   cjk);
    if (kind == A)
      record_link_node(leaf, n, offset, out, links);
    else if (kind == IMG && n->label_end > n->label_start)
      leaf_record(leaf, out, offset + n->label_start, offset + n->label_end, LINK_TEXT);
    if (gfm && !in_link && n->type == CMARK_NODE_TEXT)
      n = text_run(leaf, n, offset, out, links, cjk);
  }
}
void inline_resolve(Leaf *leaf, int kind, bool gfm, bool cjk, bool math, cmark_reference_map *defs, Words *out,
                    LinkTargets *links, Labels *deps) {
  Leaf *l = leaf;
  if (!l->n)
    return;
  uint32_t body = 0;
  Words definitions = {0};
  if (kind == PARAGRAPH || kind == SETEXT) {
    cmark_reference_map *local = cmark_reference_map_new(cmark_get_default_mem_allocator());
    body = strip_definitions(l, local, &definitions);
    cmark_reference_map_free(local);
  }
  uint32_t b = l->n;
  while (b > body && ws(l->text[b - 1]))
    b--;
  if (kind == PARAGRAPH && b > body)
    leaf_record(l, out, body, b, P);
  cmark_node *root = cmark_node_new(CMARK_NODE_PARAGRAPH);
  root->data = (unsigned char *)l->text + body;
  root->len = b - body;
  root->start_line = 1;
  root->start_column = 1;
  defs->match_autolink = tsmd_gfm_autolink_match;
  defs->lookup_label = dependency;
  defs->lookup_context = deps;
  cmark_inline_source source = {text_at_cb, l->source, l->starts.v + body};
  cmark_parse_inlines(cmark_get_default_mem_allocator(), root, defs,
                      (gfm ? CMARK_OPT_GFM : 0) | (cjk ? CMARK_OPT_CJK : 0) |
                        (math ? CMARK_OPT_MATH : 0), NULL, &source);
  defs->lookup_label = NULL;
  defs->lookup_context = NULL;
  inline_nodes(leaf, gfm, root->first_child, body, out, links, false, cjk);
  root->data = NULL;
  root->len = 0;
  cmark_node_free(root);
  for (uint32_t i = 0; i < definitions.n; i++)
    word(out, definitions.v[i]);
  free(definitions.v);
}
