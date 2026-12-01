#include "resolver.h"
#include "autolink.h"
#include "gfm.h"
#include "utf8.h"
#include <assert.h>

void reserve(void **p, uint32_t *cap, uint32_t n, size_t size) {
  if (n <= *cap)
    return;
  uint32_t next = *cap ? *cap * 2 : 16;
  if (next < n)
    next = n;
  *p = realloc(*p, next * size);
  if (!*p)
    abort();
  *cap = next;
}
void word(Words *v, uint32_t x) {
  reserve((void **)&v->v, &v->cap, v->n + 1, sizeof(*v->v));
  v->v[v->n++] = x;
}
void record(Words *v, uint32_t a, uint32_t b, uint32_t kind, uint32_t extra) {
  word(v, a);
  word(v, b);
  word(v, kind);
  word(v, extra);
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
// Converts through the end of the current line and returns where it stopped.
static uint32_t push_line_scalar(Document *d, uint32_t a, uint32_t b, bool *line_start) {
  while (a < b) {
    uint32_t c = d->text[a], n = 1;
    if (*line_start && (c == ' ' || c == '\t')) {
      a++;
      continue;
    }
    *line_start = false;
    if (c >= 0xd800 && c < 0xdc00 && a + 1 < b && d->text[a + 1] >= 0xdc00 &&
        d->text[a + 1] < 0xe000) {
      c = 0x10000 + ((c - 0xd800) << 10) + (d->text[a + 1] - 0xdc00);
      n = 2;
    }
    if (c >= 0xd800 && c < 0xe000)
      c = 0xfffd;
    if (!c)
      c = 0xfffd;
    push_character(&d->leaf, c, a, a + n);
    a += n;
    if (c == '\n') {
      *line_start = true;
      return a;
    }
  }
  return a;
}
static void push_lines(Document *d, uint32_t a, uint32_t b, bool *line_start) {
  while (a < b) {
    uint16_t c = d->text[a];
    if (*line_start && (c == ' ' || c == '\t')) {
      a++;
      continue;
    }
    // A line with non-ASCII or NUL goes through the scalar loop to its end; the
    // scalar loop already tests for newline, so pure Unicode text pays nothing.
    if (!c || c >= 0x80) {
      a = push_line_scalar(d, a, b, line_start);
      continue;
    }
    *line_start = false;
    uint32_t stop = a;
    do {
      uint16_t value = d->text[stop++];
      if (value == '\n')
        break;
    } while (stop < b && d->text[stop] > 0 && d->text[stop] < 0x80);
    Leaf *l = &d->leaf;
    uint32_t count = stop - a, at = l->n;
    // One index for all three arrays keeps this loop about 10% faster than
    // separate ones; every UTF-8 byte pushed so far has one start and one end.
    assert(l->starts.n == at && l->ends.n == at);
    reserve((void **)&l->text, &l->cap, at + count + 1, 1);
    reserve((void **)&l->starts.v, &l->starts.cap, at + count, sizeof(uint32_t));
    reserve((void **)&l->ends.v, &l->ends.cap, at + count, sizeof(uint32_t));
    for (uint32_t j = 0; j < count; j++) {
      l->text[at + j] = (char)d->text[a + j];
      l->starts.v[at + j] = a + j;
      l->ends.v[at + j] = a + j + 1;
    }
    l->n += count;
    l->starts.n += count;
    l->ends.n += count;
    l->text[l->n] = 0;
    *line_start = d->text[stop - 1] == '\n';
    a = stop;
  }
}
void leaf_single(Document *d, uint32_t a, uint32_t b) {
  leaf_clear(&d->leaf);
  d->leaf.source = d->text;
  d->leaf.source_end = b;
  bool line_start = true;
  push_lines(d, a, b, &line_start);
  word(&d->leaf.starts, b);
}
static uint32_t push_continuations_limit(Document *d, TSNode node, uint32_t from, uint32_t limit,
                                         bool *line_start) {
  for (uint32_t i = 0; i < ts_node_named_child_count(node); i++) {
    TSNode c = ts_node_named_child(node, i);
    if (start(c) >= limit)
      break;
    if (is(c, d->ids.block_continuation)) {
      if (start(c) < from)
        continue;
      push_lines(d, from, start(c), line_start);
      from = end(c) < limit ? end(c) : limit;
      continue;
    }
    if (ts_node_named_child_count(c) && end(c) > from)
      from = push_continuations_limit(d, c, from, limit, line_start);
  }
  return from;
}
static uint32_t push_block_tail_limit(Document *d, TSNode node, uint32_t from, uint32_t limit,
                                      bool *line_start) {
  from = push_continuations_limit(d, node, from, limit, line_start);
  if (from < limit)
    push_lines(d, from, limit, line_start);
  return limit;
}
static uint32_t push_block_tail(Document *d, TSNode node, uint32_t from, bool *line_start) {
  return push_block_tail_limit(d, node, from, end(node), line_start);
}
void leaf_build_plain_table(Document *d, TSNode node, uint32_t limit) {
  leaf_clear(&d->leaf);
  d->leaf.source = d->text;
  d->leaf.source_end = limit;
  bool line_start = true;
  uint32_t from = start(node);
  TSNode cur = node;
  while (!ts_node_is_null(cur) && start(cur) < limit) {
    uint32_t stop = end(cur) < limit ? end(cur) : limit;
    from = push_block_tail_limit(d, cur, from, stop, &line_start);
    if (stop >= limit)
      break;
    cur = ts_node_next_named_sibling(cur);
  }
  word(&d->leaf.starts, limit);
}
TSNode leaf_literal_task_prefix(Document *d, TSNode paragraph) {
  TSNode parent = ts_node_parent(paragraph);
  if (d->gfm || !is(parent, d->ids.list_item))
    return (TSNode){0};
  TSNode task = gfm_task_marker(d, parent);
  if (ts_node_is_null(task))
    return (TSNode){0};
  TSNode owner = gfm_task_content_paragraph(d, parent, task);
  return !ts_node_is_null(owner) && ts_node_eq(owner, paragraph) ? task : (TSNode){0};
}
static void push_task_prefix(Document *d, TSNode paragraph, uint32_t limit, bool *line_start) {
  TSNode task = leaf_literal_task_prefix(d, paragraph);
  if (ts_node_is_null(task)) return;
  uint32_t from = start(task);
  TSNode parent = ts_node_parent(paragraph);
  for (uint32_t i = 0; i < ts_node_named_child_count(parent); i++) {
    TSNode child = ts_node_named_child(parent, i);
    if (!is(child, d->ids.block_continuation) || start(child) < from || end(child) > limit) continue;
    push_lines(d, from, start(child), line_start); from = end(child);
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
    if (d->text[at] == ' ' || d->text[at] == '\t') continue;
    if (d->text[at] != '>') return false;
    if (--unmatched_quotes == 0) return false;
  }
  return true;
}

uint32_t source_column(Document *d, uint32_t a) {
  uint32_t line = a, column = 0;
  while (line && d->text[line - 1] != '\n' && d->text[line - 1] != '\r') line--;
  for (; line < a; line++) column += d->text[line] == '\t' ? 4 - column % 4 : 1;
  return column;
}
uint32_t list_item_indent(Document *d, TSNode item) {
  TSNode marker = ts_node_named_child(item, 0); uint32_t a = start(marker), b = end(marker);
  uint32_t original = source_column(d, a), column = original;
  while (a < b && ws(d->text[a])) { column += d->text[a] == '\t' ? 4 - column % 4 : 1; a++; }
  while (a < b && !ws(d->text[a])) { column++; a++; }
  uint32_t padding = column;
  while (a < b && ws(d->text[a])) { column += d->text[a] == '\t' ? 4 - column % 4 : 1; a++; }
  uint32_t spaces = column - padding;
  return padding - original + (spaces == 0 || spaces > 4 ? 1 : spaces);
}
static uint32_t prefix_width(Document *d, uint32_t at) {
  return d->text[at] == '\t' ? 4 - source_column(d, at) % 4 : 1;
}
static bool definition_prefix(Document *d, TSNode container, uint32_t *at,
                              uint32_t limit, uint32_t *padding) {
  if (is(container, d->ids.list_item)) {
    uint32_t required = list_item_indent(d, container);
    while (*padding < required && *at < limit && (d->text[*at] == ' ' || d->text[*at] == '\t')) {
      *padding += prefix_width(d, *at); (*at)++;
    }
    if (*padding < required) return false;
    *padding -= required;
    return true;
  }
  while (*at < limit && (d->text[*at] == ' ' || d->text[*at] == '\t')) (*at)++;
  if (*at == limit || d->text[*at] != '>') return false;
  (*at)++; *padding = 0;
  if (*at == limit) return true;
  if (d->text[*at] == ' ') { (*at)++; return true; }
  if (d->text[*at] == '\t') { *padding = prefix_width(d, *at) - 1; (*at)++; }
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
    if (d->text[at] != ' ' && d->text[at] != '\t') return false;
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
  cmark_inline_source source = {leaf->source, leaf->starts.v + body};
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

void leaf_build(Document *d, TSNode node, int kind) {
  leaf_clear(&d->leaf);
  d->leaf.source = d->text;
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
    while (a < b && ws(d->text[a]))
      a++;
    while (b > a && ws(d->text[b - 1]))
      b--;
    uint32_t h = b;
    while (h > a && d->text[h - 1] == '#')
      h--;
    bool closed = h < b && (h == a || d->text[h - 1] == ' ' || d->text[h - 1] == '\t');
    if (closed)
      b = h;
    while (b > a && ws(d->text[b - 1]))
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
  if (kind == PARAGRAPH) push_task_prefix(d, node, a, &line_start);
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
static cmark_node *text_run(Leaf *leaf, cmark_node *n, uint32_t offset, Words *out, bool cjk) {
  uint32_t a = n->source_start, b = n->source_end;
  while (n->next && n->next->type == CMARK_NODE_TEXT && n->next->source_start == b) {
    n = n->next;
    b = n->source_end;
  }
  autolinks(leaf, offset + a, offset + b, out, cjk);
  return n;
}
static void inline_nodes(Leaf *leaf, bool gfm, cmark_node *node, uint32_t offset, Words *out,
                         bool in_link, bool cjk) {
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
      inline_nodes(leaf, gfm, n->first_child, offset, out, in_link || kind == A || kind == IMG, cjk);
    if ((kind == A || kind == IMG) && !(n->flags & CMARK_NODE__GFM_AUTOLINK) && n->label_end > n->label_start)
      leaf_record(leaf, out, offset + n->label_start, offset + n->label_end, LINK_TEXT);
    if (gfm && !in_link && n->type == CMARK_NODE_TEXT)
      n = text_run(leaf, n, offset, out, cjk);
  }
}
void inline_resolve(Leaf *leaf, int kind, bool gfm, bool cjk, bool math, cmark_reference_map *defs, Words *out,
                    Labels *deps) {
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
  cmark_inline_source source = {l->source, l->starts.v + body};
  cmark_parse_inlines(cmark_get_default_mem_allocator(), root, defs,
                      (gfm ? CMARK_OPT_GFM : 0) | (cjk ? CMARK_OPT_CJK : 0) |
                        (math ? CMARK_OPT_MATH : 0), NULL, &source);
  defs->lookup_label = NULL;
  defs->lookup_context = NULL;
  inline_nodes(leaf, gfm, root->first_child, body, out, false, cjk);
  root->data = NULL;
  root->len = 0;
  cmark_node_free(root);
  for (uint32_t i = 0; i < definitions.n; i++)
    word(out, definitions.v[i]);
  free(definitions.v);
}
