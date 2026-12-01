#include "resolver.h"
#include "gfm.h"
#define CACHE_BUCKETS 16384

static TSNode child(TSNode node, uint16_t id) {
  for (uint32_t i = 0; i < ts_node_named_child_count(node); i++) {
    TSNode c = ts_node_named_child(node, i);
    if (is(c, id))
      return c;
  }
  return (TSNode){0};
}
static void clear_entry(Cache *e) {
  for (uint32_t i = 0; i < e->deps.n; i++)
    free(e->deps.v[i]);
  free(e->deps.v);
  free(e->items.v);
  free(e);
}
static void clear_cache(Document *d) {
  for (uint32_t i = 0; i < CACHE_BUCKETS; i++) {
    Cache *e = d->cache[i];
    while (e) {
      Cache *next = e->next;
      clear_entry(e);
      e = next;
    }
    d->cache[i] = NULL;
  }
  d->cache_count = 0;
}
static void clear_sources(Document *d) {
  for (uint32_t i = 0; i < d->source_count; i++)
    cmark_reference_map_free(d->sources[i].map);
  d->source_count = 0;
}
static uint64_t mix(uint64_t h, uint64_t x) {
  return ((h << 5 | h >> 59) ^ x) * UINT64_C(0x517cc1b727220a95);
}
static uint64_t layout_key_limit(Document *d, TSNode node, uint32_t base, uint32_t limit,
                                 uint64_t h) {
  for (uint32_t i = 0; i < ts_node_named_child_count(node); i++) {
    TSNode c = ts_node_named_child(node, i);
    if (start(c) >= limit)
      break;
    if (is(c, d->ids.block_continuation)) {
      uint32_t ce = end(c) < limit ? end(c) : limit;
      h = mix(h, (start(c) - base) | (uint64_t)(ce - base) << 32);
    } else if (ts_node_named_child_count(c))
      h = layout_key_limit(d, c, base, limit, h);
  }
  return h;
}
static uint64_t prefix_layout_key(Document *d, TSNode parent, uint32_t base, uint32_t limit,
                                  uint64_t h) {
  for (uint32_t i = 0; i < ts_node_named_child_count(parent); i++) {
    TSNode c = ts_node_named_child(parent, i);
    if (!is(c, d->ids.block_continuation) || start(c) < base || end(c) > limit)
      continue;
    h = mix(h, (start(c) - base) | (uint64_t)(end(c) - base) << 32);
  }
  return h;
}
static uint64_t leaf_key(Document *d, TSNode node, int kind, uint32_t base, uint32_t limit) {
  uint32_t i = base;
  uint64_t h = UINT64_C(0xcbf29ce484222325) ^ kind;
  for (; i + 4 <= limit; i += 4) {
    uint64_t x = (uint64_t)d->text[i] | (uint64_t)d->text[i + 1] << 16 |
                 (uint64_t)d->text[i + 2] << 32 | (uint64_t)d->text[i + 3] << 48;
    h = mix(h, x);
  }
  for (; i < limit; i++)
    h = mix(h, d->text[i]);
  if (kind == PARAGRAPH) {
    h = mix(h, leaf_lazy_definition_line(d, node));
    h = mix(h, leaf_definition_padding(d, node));
    if (base < start(node)) {
      h = mix(h, start(node) - base);
      h = prefix_layout_key(d, ts_node_parent(node), base, start(node), h);
    }
  }
  h = mix(h, limit - base);
  if (kind == PLAIN_TABLE_LEAF) {
    TSNode cur = node;
    while (!ts_node_is_null(cur) && start(cur) < limit) {
      h = layout_key_limit(d, cur, base, limit, h);
      if (end(cur) >= limit)
        break;
      cur = ts_node_next_named_sibling(cur);
    }
    return h;
  }
  return layout_key_limit(d, node, base, limit, h);
}
static void trim(Document *d, uint32_t *a, uint32_t *b) {
  while (*a < *b && ws(d->text[*a]))
    (*a)++;
  while (*b > *a && ws(d->text[*b - 1]))
    (*b)--;
}
static uint32_t table_alignments(Document *d, const Words *cells) {
  uint32_t aligns = 0, columns = cells->n / 4;
  for (uint32_t c = 0; c < columns && c < 12; c++) {
    uint32_t a = cells->v[c * 4], b = cells->v[c * 4 + 1];
    bool left = a < b && d->text[a] == ':';
    bool right = a < b && d->text[b - 1] == ':';
    uint32_t bits = 0;
    if (left && right)
      bits = 2;
    else if (left)
      bits = 1;
    else if (right)
      bits = 3;
    aligns |= bits << (8 + c * 2);
  }
  return aligns;
}
static void resolve_table_row(Document *d, TSNode row, Words *cells, Words *out, Labels *deps) {
  gfm_split_table_cells(d, row, cells);
  uint32_t count = cells->n / 4;
  for (uint32_t c = 0; c < count; c++) {
    gfm_leaf_table_cell(d, cells->v[c * 4], cells->v[c * 4 + 1]);
    inline_resolve(&d->leaf, ATX, d->gfm, d->cjk, d->math, d->defs, out, deps);
  }
}
static void table(Document *d, TSNode node, Words *out, Labels *deps) {
  uint32_t last = start(node), columns = 0, aligns = 0;
  Words cells = {0};
  uint32_t at = out->n;
  record(out, start(node), 0, TABLE, 0);
  TSNode delim = child(node, d->ids.pipe_table_delimiter_row);
  if (!ts_node_is_null(delim)) {
    gfm_split_table_cells(d, delim, &cells);
    columns = cells.n / 4;
    aligns = table_alignments(d, &cells);
  }
  for (uint32_t i = 0; i < ts_node_named_child_count(node); i++) {
    TSNode row = ts_node_named_child(node, i);
    if (is(row, d->ids.block_continuation))
      continue;
    last = end(row);
    if (is(row, d->ids.pipe_table_delimiter_row))
      continue;
    resolve_table_row(d, row, &cells, out, deps);
  }
  while (last > start(node) && (d->text[last - 1] == '\n' || d->text[last - 1] == '\r'))
    last--;
  out->v[at + 1] = last;
  out->v[at + 3] = (columns < 255 ? columns : 255) | aligns;
  free(cells.v);
}
static void build_leaf_items(Document *d, TSNode node, int kind, uint32_t limit, Cache *e) {
  if (kind == TABLE_LEAF) {
    table(d, node, &e->items, &e->deps);
    return;
  }
  if (kind == PLAIN_TABLE_LEAF) {
    leaf_build_plain_table(d, node, limit);
    inline_resolve(&d->leaf, PARAGRAPH, d->gfm, d->cjk, d->math, d->defs, &e->items, &e->deps);
    return;
  }
  if (kind == STANDALONE_TASK_LEAF) {
    leaf_single(d, start(node), end(node));
    inline_resolve(&d->leaf, PARAGRAPH, d->gfm, d->cjk, d->math, d->defs, &e->items, &e->deps);
    return;
  }
  leaf_build(d, node, kind);
  inline_resolve(&d->leaf, kind, d->gfm, d->cjk, d->math, d->defs, &e->items, &e->deps);
}
static void resolve_leaf(Document *d, TSNode node, int kind) {
  uint32_t base = start(node);
  uint32_t limit = end(node);
  if (kind == PARAGRAPH) {
    TSNode prefix = leaf_literal_task_prefix(d, node);
    if (!ts_node_is_null(prefix))
      base = start(prefix);
  } else if (kind == PLAIN_TABLE_LEAF) {
    limit = gfm_plain_table_span(d, node).end;
  }
  uint64_t key = leaf_key(d, node, kind, base, limit);
  uint32_t bucket = key & (CACHE_BUCKETS - 1);
  Cache *e = d->cache[bucket];
  while (e && e->key != key)
    e = e->next;
  if (!e) {
    e = calloc(1, sizeof(*e));
    e->key = key;
    build_leaf_items(d, node, kind, limit, e);
    for (uint32_t i = 0; i < e->items.n; i += 4) {
      e->items.v[i] -= base;
      e->items.v[i + 1] -= base;
    }
    e->next = d->cache[bucket];
    d->cache[bucket] = e;
    d->cache_count++;
  }
  e->used = d->epoch;
  for (uint32_t i = 0; i < e->items.n; i += 4)
    record(&d->out, e->items.v[i] + base, e->items.v[i + 1] + base, e->items.v[i + 2],
           e->items.v[i + 3]);
}
static bool has_leaves(Document *d, TSNode n) {
  Ids *i = &d->ids;
  uint16_t id = ts_node_symbol(n);
  return (!i->math_flow || id != i->math_flow) && id != i->fenced_code_block && id != i->indented_code_block && id != i->html_block &&
         id != i->pipe_table && id != i->atx_heading && id != i->thematic_break &&
         id != i->inline_node;
}
static void insert_source(Document *d, TSNode n, cmark_reference_map *map) {
  uint32_t at = 0;
  while (at < d->source_count && d->sources[at].start < start(n))
    at++;
  if (at < d->source_count && d->sources[at].start == start(n)) {
    cmark_reference_map_free(d->sources[at].map);
    d->sources[at] = (DefSource){start(n), end(n), map};
    return;
  }
  reserve((void **)&d->sources, &d->source_cap, d->source_count + 1, sizeof(DefSource));
  memmove(d->sources + at + 1, d->sources + at, (d->source_count - at) * sizeof(DefSource));
  d->sources[at] = (DefSource){start(n), end(n), map};
  d->source_count++;
}
static void scan_definitions(Document *d, TSTreeCursor *cursor, uint32_t from, uint32_t to) {
  TSNode n = ts_tree_cursor_current_node(cursor);
  if (is(n, d->ids.paragraph) || is(n, d->ids.reference_definition)) {
    TSNode in = child(n, d->ids.inline_node);
    uint32_t a = start(in);
    if (ts_node_is_null(in))
      return;
    while (a < d->len && (d->text[a] == ' ' || d->text[a] == '\t'))
      a++;
    if (a >= d->len || d->text[a] != '[')
      return;
    leaf_build(d, n, PARAGRAPH);
    cmark_reference_map *map = cmark_reference_map_new(cmark_get_default_mem_allocator());
    strip_definitions(&d->leaf, map, NULL);
    if (map->size)
      insert_source(d, n, map);
    else
      cmark_reference_map_free(map);
    return;
  }
  if (!has_leaves(d, n) || ts_tree_cursor_goto_first_child_for_byte(cursor, from * 2) < 0)
    return;
  do {
    if (start(ts_tree_cursor_current_node(cursor)) > to)
      break;
    scan_definitions(d, cursor, from, to);
  } while (ts_tree_cursor_goto_next_sibling(cursor));
  ts_tree_cursor_goto_parent(cursor);
}
static void scan_range(Document *d, uint32_t from, uint32_t to) {
  TSTreeCursor cursor = ts_tree_cursor_new(ts_tree_root_node(d->tree));
  scan_definitions(d, &cursor, from, to);
  ts_tree_cursor_delete(&cursor);
}
static uint32_t remove_sources(Document *d, uint32_t from, uint32_t to) {
  uint32_t j = 0, earliest = from;
  for (uint32_t i = 0; i < d->source_count; i++) {
    DefSource s = d->sources[i];
    if (s.end <= from || s.start > to)
      d->sources[j++] = s;
    else {
      if (s.start < earliest)
        earliest = s.start;
      cmark_reference_map_free(s.map);
    }
  }
  d->source_count = j;
  return earliest;
}
static void copy_refs(cmark_reference_map *to, cmark_reference_map *from) {
  // Prepend in reverse so duplicate labels retain their original order.
  cmark_reference **refs = malloc(from->size * sizeof(*refs));
  uint32_t n = 0;
  for (cmark_reference *r = from->refs; r; r = r->next)
    refs[n++] = r;
  while (n) {
    cmark_reference *r = refs[--n], *c = calloc(1, sizeof(*c));
    c->label = (unsigned char *)strdup((char *)r->label);
    c->url = r->url ? (unsigned char *)strdup((char *)r->url) : NULL;
    c->title = r->title ? (unsigned char *)strdup((char *)r->title) : NULL;
    c->age = to->size++;
    c->next = to->refs;
    to->refs = c;
  }
  free(refs);
}
static bool same_ref(cmark_reference *a, cmark_reference *b) {
  if (!a || !b)
    return a == b;
  const char *au = a->url ? (char *)a->url : "", *bu = b->url ? (char *)b->url : "";
  const char *at = a->title ? (char *)a->title : "", *bt = b->title ? (char *)b->title : "";
  return !strcmp(au, bu) && !strcmp(at, bt);
}
static bool deps_changed(Cache *e, cmark_reference_map *a, cmark_reference_map *b) {
  for (uint32_t i = 0; i < e->deps.n; i++) {
    cmark_chunk label = {(unsigned char *)e->deps.v[i], strlen(e->deps.v[i])};
    if (!same_ref(cmark_reference_lookup(a, &label), cmark_reference_lookup(b, &label)))
      return true;
  }
  return false;
}
static bool refs_changed(cmark_reference_map *a, cmark_reference_map *b) {
  for (cmark_reference *r = a->refs; r; r = r->next) {
    cmark_chunk label = {r->label, strlen((char *)r->label)};
    if (!same_ref(cmark_reference_lookup(a, &label), cmark_reference_lookup(b, &label)))
      return true;
  }
  return false;
}
static void rebuild_defs(Document *d) {
  cmark_reference_map *next = cmark_reference_map_new(cmark_get_default_mem_allocator());
  for (uint32_t i = 0; i < d->source_count; i++)
    copy_refs(next, d->sources[i].map);
  bool sweep = d->cache_count >= 8192;
  bool changed = refs_changed(d->defs, next) || refs_changed(next, d->defs);
  if (!changed && !sweep) {
    cmark_reference_map_free(d->defs);
    d->defs = next;
    return;
  }
  for (uint32_t i = 0; i < CACHE_BUCKETS; i++) {
    Cache **p = &d->cache[i];
    while (*p) {
      Cache *e = *p;
      bool stale = sweep && d->epoch > 256 && e->used < d->epoch - 256;
      if (!stale && (!changed || !deps_changed(e, d->defs, next))) {
        p = &e->next;
        continue;
      }
      *p = e->next;
      clear_entry(e);
      d->cache_count--;
    }
  }
  cmark_reference_map_free(d->defs);
  d->defs = next;
}
static uint32_t emit_setext_marks(Document *d, TSNode n) {
  uint32_t level = 2;
  for (uint32_t j = 0; j < ts_node_named_child_count(n); j++) {
    TSNode c = ts_node_named_child(n, j);
    if (is(c, d->ids.setext_h1))
      level = 1;
    if (!is(c, d->ids.paragraph) && !is(c, d->ids.reference_definition) &&
        !is(c, d->ids.block_continuation))
      record(&d->out, start(c), end(c), HEADING_MARK, level);
  }
  return level;
}
static void emit_fence_marks(Document *d, TSNode n) {
  for (uint32_t j = 0; j < ts_node_named_child_count(n); j++) {
    TSNode c = ts_node_named_child(n, j);
    if (is(c, d->ids.info_string))
      record(&d->out, start(c), end(c), INFO, 0);
    if (is(c, d->ids.fence_delimiter))
      record(&d->out, start(c), end(c), FENCE_MARK, 0);
  }
}
static void emit_continuation_marks(Document *d, TSNode n, uint32_t limit) {
  if (start(n) >= limit)
    return;
  if (is(n, d->ids.block_continuation)) {
    uint32_t stop = end(n) < limit ? end(n) : limit;
    for (uint32_t at = start(n); at < stop; at++)
      if (d->text[at] == '>')
        record(&d->out, at, at + 1, QUOTE_MARK, 0);
    return;
  }
  for (uint32_t j = 0; j < ts_node_named_child_count(n); j++)
    emit_continuation_marks(d, ts_node_named_child(n, j), limit);
}
static void emit_nested_quote_marks(Document *d, TSNode n) {
  for (TSNode parent = ts_node_parent(n); !ts_node_is_null(parent); parent = ts_node_parent(parent)) {
    if (!is(parent, d->ids.block_quote))
      continue;
    emit_continuation_marks(d, n, end(n));
    return;
  }
}
static uint32_t item_end(Document *d, TSNode n) {
  uint32_t e = end(n);
  if (!is(n, d->ids.list_item) && !is(n, d->ids.list) && !is(n, d->ids.paragraph))
    return e;
  for (uint32_t j = ts_node_named_child_count(n); j > 0; j--) {
    TSNode c = ts_node_named_child(n, j - 1);
    if (is(c, d->ids.block_continuation)) {
      e = start(c);
      continue;
    }
    uint32_t tail = end(c);
    while (e > tail && ws(d->text[e - 1]))
      e--;
    return e == tail ? item_end(d, c) : e;
  }
  while (e > start(n) && ws(d->text[e - 1]))
    e--;
  return e;
}
static void emit_plain_table_quote_marks(Document *d, TSNode table) {
  bool in_quote = false;
  for (TSNode p = ts_node_parent(table); !ts_node_is_null(p); p = ts_node_parent(p)) {
    if (is(p, d->ids.block_quote)) {
      in_quote = true;
      break;
    }
  }
  if (!in_quote)
    return;
  uint32_t limit = gfm_plain_table_span(d, table).end;
  TSNode cur = table;
  while (!ts_node_is_null(cur) && start(cur) < limit) {
    emit_continuation_marks(d, cur, limit);
    if (end(cur) >= limit)
      break;
    cur = ts_node_next_named_sibling(cur);
  }
}
static bool emit(Document *d, TSNode n, uint32_t from, uint32_t to) {
  Ids *i = &d->ids;
  uint16_t id = ts_node_symbol(n);
  uint32_t s = start(n), e = end(n);
  if (id == i->paragraph || id == i->reference_definition) {
    if (id == i->paragraph && gfm_consumed_by_plain_table(d, n, NULL, NULL))
      return false;
    emit_nested_quote_marks(d, n);
    resolve_leaf(d, n, is(ts_node_parent(n), i->setext_heading) ? SETEXT : PARAGRAPH);
    return false;
  }
  if (id == i->atx_heading) {
    TSNode marker = ts_node_named_child(n, 0);
    uint32_t level = 1;
    for (uint32_t j = 0; j < 6; j++)
      if (is(marker, i->atx_markers[j]))
        level = j + 1;
    record(&d->out, s, e, H, level);
    if (!ts_node_is_null(marker))
      record(&d->out, start(marker), end(marker), HEADING_MARK, level);
    resolve_leaf(d, n, ATX);
    return false;
  }
  if (id == i->setext_heading) {
    uint32_t level = emit_setext_marks(d, n);
    record(&d->out, s, e, H, level);
    return true;
  }
  if (id == i->pipe_table) {
    if (!d->gfm) {
      emit_plain_table_quote_marks(d, n);
      resolve_leaf(d, n, PLAIN_TABLE_LEAF);
      return false;
    }
    emit_nested_quote_marks(d, n);
    TSNode delim = child(n, i->pipe_table_delimiter_row);
    if (!ts_node_is_null(delim))
      record(&d->out, start(delim), end(delim), TABLE_DELIMITER_ROW, 0);
    resolve_leaf(d, n, TABLE_LEAF);
    return false;
  }
  if (i->math_flow && id == i->math_flow) { emit_nested_quote_marks(d, n); return false; }
  if (id == i->fenced_code_block) {
    record(&d->out, s, e, CODE, 1);
    emit_nested_quote_marks(d, n);
    emit_fence_marks(d, n);
    return false;
  }
  if (id == i->indented_code_block) {
    uint32_t resume = 0;
    if (gfm_consumed_by_plain_table(d, n, NULL, &resume)) {
      if (resume && resume < to && e > from)
        record(&d->out, resume, e, CODE, 0);
      return false;
    }
    record(&d->out, s, e, CODE, 0);
    return false;
  }
  if (id == i->html_block) {
    if (gfm_consumed_by_plain_table(d, n, NULL, NULL))
      return false;
    record(&d->out, s, e, HBLOCK, 0);
    return false;
  }
  if (id == i->thematic_break) {
    record(&d->out, s, e, HR, 0);
    return false;
  }
  if (id == i->minus_metadata || id == i->plus_metadata) {
    record(&d->out, s, e, FRONTMATTER, 0);
    return false;
  }
  if (id == i->block_quote) {
    record(&d->out, s, e, BQ, 0);
    return true;
  }
  if (id == i->block_continuation) {
    emit_continuation_marks(d, n, e);
    return false;
  }
  if (id == i->block_quote_marker) {
    record(&d->out, s, e, QUOTE_MARK, 0);
    return false;
  }
  if (id == i->list) {
    uint32_t resume_item = 0;
    if (gfm_consumed_by_plain_table(d, n, NULL, &resume_item)) {
      if (!resume_item)
        return false;
      TSNode first = ts_node_named_child(n, resume_item);
      if (start(first) < to && e > from) {
        TSNode marker = ts_node_named_child(first, 0);
        record(&d->out, start(first), e, LIST,
               is(marker, i->marker_dot) || is(marker, i->marker_paren));
      }
      return true;
    }
    TSNode marker = ts_node_named_child(ts_node_named_child(n, 0), 0);
    record(&d->out, s, e, LIST, is(marker, i->marker_dot) || is(marker, i->marker_paren));
    return true;
  }
  if (id == i->list_item) {
    if (gfm_list_item_consumed(d, n))
      return false;
    record(&d->out, s, item_end(d, n), LI, 0);
    return true;
  }
  for (uint32_t j = 0; j < 5; j++)
    if (id == i->list_markers[j]) {
      record(&d->out, s, e, LIST_MARK, 0);
      return false;
    }
  if (id == i->task_checked || id == i->task_unchecked) {
    TSNode parent = ts_node_parent(n);
    bool has_content = is(parent, i->list_item) && gfm_task_has_content(d, parent, n);
    if (d->gfm && has_content) {
      record(&d->out, s, e, TASK, id == i->task_checked);
      return false;
    }
    if (!has_content)
      resolve_leaf(d, n, STANDALONE_TASK_LEAF);
    return false;
  }
  return true;
}
static bool fold(Document *d, TSNode n) {
  if (is(n, d->ids.html_block) && gfm_consumed_by_plain_table(d, n, NULL, NULL))
    return false;
  if (is(n, d->ids.list_item) && gfm_list_item_consumed(d, n))
    return false;
  const char *kind = ts_node_type(n);
  uint32_t a = start(n), b = is(n, d->ids.list_item) ? item_end(d, n) : end(n);
  trim(d, &a, &b);
  bool foldable = !strcmp(kind, "section") || is(n, d->ids.fenced_code_block) || (d->math && is(n, d->ids.math_flow)) ||
                  is(n, d->ids.block_quote) || is(n, d->ids.list_item) ||
                  (d->gfm && is(n, d->ids.pipe_table)) || is(n, d->ids.html_block);
  for (uint32_t j = a; foldable && j < b; j++) {
    if (d->text[j] == '\n') {
      word(&d->out, a);
      word(&d->out, b);
      break;
    }
  }
  return !is(n, d->ids.paragraph) && !(d->math && is(n, d->ids.math_flow)) && !is(n, d->ids.fenced_code_block) &&
         !is(n, d->ids.html_block) && !is(n, d->ids.pipe_table) &&
         !is(n, d->ids.indented_code_block);
}
static bool injection(Document *d, TSNode n) {
  if (!is(n, d->ids.fenced_code_block))
    return has_leaves(d, n);
  TSNode info = child(n, d->ids.info_string), content = child(n, d->ids.code_fence_content);
  uint32_t a = 0, b = 0;
  if (!ts_node_is_null(info)) {
    a = start(info);
    uint32_t e = end(info);
    while (a < e && (d->text[a] == ' ' || d->text[a] == '\t'))
      a++;
    b = a;
    while (b < e && !ws(d->text[b]))
      b++;
  }
  if (!ts_node_is_null(content))
    record(&d->out, start(content), end(content), a, b);
  return false;
}
static void emit_skipped_task_paragraph(Document *d, TSNode parent, TSNode ch, uint32_t from,
                                        uint32_t to) {
  if (d->gfm || !is(parent, d->ids.list_item))
    return;
  TSNode task = gfm_task_marker(d, parent);
  if (ts_node_is_null(task) || start(task) >= to)
    return;
  TSNode para = gfm_task_content_paragraph(d, parent, task);
  if (ts_node_is_null(para) || end(para) <= from || start(ch) > start(para))
    return;
  emit_nested_quote_marks(d, para);
  resolve_leaf(d, para, PARAGRAPH);
}
static void emit_skipped_plain_table(Document *d, TSNode first_child, uint32_t from, uint32_t to) {
  if (d->gfm)
    return;
  TSNode owner = {0};
  if (!gfm_consumed_by_plain_table(d, first_child, &owner, NULL))
    return;
  PlainTableSpan span = gfm_plain_table_span(d, owner);
  if (end(owner) <= from && span.end > from && start(owner) < to) {
    emit_plain_table_quote_marks(d, owner);
    resolve_leaf(d, owner, PLAIN_TABLE_LEAF);
  }
}
static void visit(Document *d, TSTreeCursor *c, uint32_t from, uint32_t to, int mode) {
  TSNode n = ts_tree_cursor_current_node(c);
  bool descend;
  if (mode == 1)
    descend = fold(d, n);
  else if (mode == 2)
    descend = injection(d, n);
  else
    descend = emit(d, n, from, to);
  if (!descend || ts_tree_cursor_goto_first_child_for_byte(c, from * 2) < 0)
    return;
  if (mode == 0)
    emit_skipped_plain_table(d, ts_tree_cursor_current_node(c), from, to);
  do {
    TSNode ch = ts_tree_cursor_current_node(c);
    if (start(ch) >= to && (mode || end(ch) > start(ch))) {
      if (mode == 0)
        emit_skipped_task_paragraph(d, n, ch, from, to);
      break;
    }
    visit(d, c, from, to, mode);
  } while (ts_tree_cursor_goto_next_sibling(c));
  ts_tree_cursor_goto_parent(c);
}
static uint32_t output(Document *d, uint32_t from, uint32_t to, int mode) {
  d->out.n = 0;
  if (!d->tree)
    return 0;
  if (d->metadata_end > from && to > 0 && mode == 0)
    record(&d->out, 0, d->metadata_end, FRONTMATTER, 0);
  TSTreeCursor c = ts_tree_cursor_new(ts_tree_root_node(d->tree));
  visit(d, &c, from, to, mode);
  ts_tree_cursor_delete(&c);
  return d->out.n;
}
static uint32_t upper(Words *v, uint32_t value) {
  uint32_t a = 0, b = v->n;
  while (a < b) {
    uint32_t m = a + (b - a) / 2;
    if (v->v[m] <= value)
      a = m + 1;
    else
      b = m;
  }
  return a;
}
static TSPoint point(Document *d, uint32_t pos) {
  uint32_t row = upper(&d->lines, pos) - 1;
  return (TSPoint){row, (pos - d->lines.v[row]) * 2};
}
static bool metadata_delimiter(Document *d, uint32_t row, uint16_t marker) {
  uint32_t a = d->lines.v[row];
  uint32_t b = row + 1 < d->lines.n ? d->lines.v[row + 1] : d->len;
  if (b - a < 3 || d->text[a] != marker || d->text[a + 1] != marker ||
      d->text[a + 2] != marker)
    return false;
  for (uint32_t i = a + 3; i < b; i++)
    if (!ws(d->text[i]))
      return false;
  return true;
}
static uint32_t metadata_end(Document *d) {
  if (!d->frontmatter || !d->len || (d->text[0] != '-' && d->text[0] != '+'))
    return 0;
  uint16_t marker = d->text[0];
  if (!metadata_delimiter(d, 0, marker))
    return 0;
  for (uint32_t row = 1; row < d->lines.n; row++)
    if (metadata_delimiter(d, row, marker))
      return row + 1 < d->lines.n ? d->lines.v[row + 1] : d->len;
  return 0;
}
static TSTree *parse(Document *d, TSTree *old) {
  d->metadata_end = metadata_end(d);
  uint32_t parse_start = d->metadata_end;
  if (!parse_start && d->len && d->text[0] == 0xfeff) parse_start = 1;
  TSRange range = {.start_byte = parse_start * 2, .end_byte = d->len * 2,
                   .start_point = point(d, parse_start), .end_point = point(d, d->len)};
  ts_parser_set_included_ranges(d->parser, &range, 1);
  return ts_parser_parse_string_encoding(d->parser, old, (char *)d->text, d->len * 2,
                                         TSInputEncodingUTF16LE);
}
// `language` is the markdown grammar the host loaded (web-tree-sitter's Language[0]).
Document *tsmd_new(uint32_t gfm, const TSLanguage *language) {
  Document *d = calloc(1, sizeof(*d));
  d->parser = ts_parser_new();
  ts_parser_set_language(d->parser, language);
  d->ids = make_ids(language);
  d->gfm = (gfm & 1) != 0;
  d->frontmatter = (gfm & 2) != 0;
  d->cjk = (gfm & 4) != 0;
  d->math = (gfm & 8) != 0;
  d->cache = calloc(CACHE_BUCKETS, sizeof(Cache *));
  d->defs = cmark_reference_map_new(cmark_get_default_mem_allocator());
  word(&d->lines, 0);
  return d;
}
void tsmd_free(Document *d) {
  if (!d)
    return;
  clear_cache(d);
  clear_sources(d);
  cmark_reference_map_free(d->defs);
  ts_tree_delete(d->tree);
  ts_parser_delete(d->parser);
  free(d->cache);
  free(d->sources);
  free(d->text);
  free(d->source);
  free(d->input);
  free(d->lines.v);
  free(d->out.v);
  free(d->spare.v);
  free(d->leaf.text);
  free(d->leaf.starts.v);
  free(d->leaf.ends.v);
  free(d->semantic);
  free(d);
}
uint16_t *tsmd_input(Document *d, uint32_t n) {
  reserve((void **)&d->input, &d->input_cap, n + 1, sizeof(uint16_t));
  d->input_len = n;
  return d->input;
}
void tsmd_set_text(Document *d) {
  free(d->text);
  free(d->source);
  d->text = NULL;
  d->cap = 0;
  d->source = d->input;
  d->raw_cap = d->input_cap;
  d->len = d->input_len;
  reserve((void **)&d->text, &d->cap, d->len + 1, sizeof(uint16_t));
  memcpy(d->text, d->source, d->len * sizeof(uint16_t));
  d->input = NULL;
  d->input_len = 0;
  d->input_cap = 0;
  d->lines.n = 0;
  word(&d->lines, 0);
  for (uint32_t i = 0; i < d->len; i++)
    if (!d->text[i]) d->text[i] = 0xfffd;
    else if (d->text[i] == '\n')
      word(&d->lines, i + 1);
  clear_sources(d);
  clear_cache(d);
  ts_tree_delete(d->tree);
  d->tree = parse(d, NULL);
  scan_range(d, 0, d->len);
  rebuild_defs(d);
}
void tsmd_reparse(Document *d) {
  if (!d->tree)
    return;
  TSTree *old = d->tree;
  d->tree = parse(d, old);
  ts_tree_delete(old);
}
void tsmd_edit(Document *d, uint32_t a, uint32_t b) {
  uint32_t e = a + d->input_len;
  int64_t delta = (int64_t)e - b;
  uint32_t next_len = (uint32_t)((int64_t)d->len + delta);
  TSInputEdit edit = {.start_byte = a * 2,
                      .old_end_byte = b * 2,
                      .new_end_byte = e * 2,
                      .start_point = point(d, a),
                      .old_end_point = point(d, b)};
  reserve((void **)&d->source, &d->raw_cap, next_len + 1, sizeof(uint16_t));
  memmove(d->source + e, d->source + b, (d->len - b) * sizeof(uint16_t));
  memcpy(d->source + a, d->input, d->input_len * sizeof(uint16_t));
  reserve((void **)&d->text, &d->cap, next_len + 1, sizeof(uint16_t));
  memmove(d->text + e, d->text + b, (d->len - b) * sizeof(uint16_t));
  memcpy(d->text + a, d->input, d->input_len * sizeof(uint16_t));
  for (uint32_t i = a; i < e; i++) if (!d->text[i]) d->text[i] = 0xfffd;
  d->len = next_len;
  uint32_t la = upper(&d->lines, a), lb = upper(&d->lines, b), fresh = 0;
  for (uint32_t i = 0; i < d->input_len; i++)
    if (d->input[i] == '\n')
      fresh++;
  reserve((void **)&d->lines.v, &d->lines.cap, d->lines.n + fresh, sizeof(uint32_t));
  for (uint32_t i = lb; i < d->lines.n; i++)
    d->lines.v[i] += delta;
  memmove(d->lines.v + la + fresh, d->lines.v + lb, (d->lines.n - lb) * sizeof(uint32_t));
  d->lines.n += fresh - (lb - la);
  for (uint32_t i = 0; i < d->input_len; i++)
    if (d->input[i] == '\n')
      d->lines.v[la++] = a + i + 1;
  edit.new_end_point = point(d, e);
  TSTree *old = d->tree;
  if (old) ts_tree_edit(old, &edit);
  d->tree = parse(d, old);
  uint32_t count = 0;
  TSRange *ranges = old ? ts_tree_get_changed_ranges(old, d->tree, &count) : NULL;
  ts_tree_delete(old);
  d->epoch++;
  uint32_t scan_from = remove_sources(d, a, b);
  for (uint32_t i = 0; i < d->source_count; i++) {
    if (d->sources[i].start > b) {
      d->sources[i].start += delta;
      d->sources[i].end += delta;
    }
  }
  uint32_t next_from = remove_sources(d, a, e);
  if (next_from < scan_from)
    scan_from = next_from;
  for (uint32_t i = 0; i < count; i++) {
    next_from = remove_sources(d, ranges[i].start_byte / 2, ranges[i].end_byte / 2);
    if (next_from < scan_from)
      scan_from = next_from;
  }
  scan_range(d, scan_from, e);
  for (uint32_t i = 0; i < count; i++)
    scan_range(d, ranges[i].start_byte / 2, ranges[i].end_byte / 2);
  free(ranges);
  rebuild_defs(d);
}
uint32_t tsmd_decorations(Document *d, uint32_t a, uint32_t b) { return output(d, a, b, 0); }
uint32_t tsmd_folds(Document *d, uint32_t a, uint32_t b) { return output(d, a, b, 1); }
uint32_t tsmd_injections(Document *d, uint32_t a, uint32_t b) { return output(d, a, b, 2); }
uint32_t tsmd_highlights(Document *d, uint32_t a, uint32_t b) {
  output(d, a, b, 0);
  highlights(d);
  return d->out.n;
}
uint32_t *tsmd_out(Document *d) { return d->out.v; }
uint32_t tsmd_row_start(Document *d, uint32_t row) {
  return row < d->lines.n ? d->lines.v[row] : d->len;
}
uint32_t tsmd_line_count(Document *d) { return d->lines.n; }
uint16_t *tsmd_source(Document *d) { return d->source; }
