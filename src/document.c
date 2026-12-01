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
  free(e->links.spans.v);
  free(e->links.urls);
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
  if (d->source_count)
    d->defs_dirty = true;
  d->source_count = 0;
}
static uint64_t mix(uint64_t h, uint64_t x) {
  return ((h << 5 | h >> 59) ^ x) * UINT64_C(0x517cc1b727220a95);
}
static uint64_t layout_key(Document *d, TSNode node, uint32_t base, uint64_t h) {
  for (uint32_t i = 0; i < ts_node_named_child_count(node); i++) {
    TSNode c = ts_node_named_child(node, i);
    if (is(c, d->ids.block_continuation))
      h = mix(h, (start(c) - base) | (uint64_t)(end(c) - base) << 32);
    else if (ts_node_named_child_count(c))
      h = layout_key(d, c, base, h);
  }
  return h;
}
static uint64_t leaf_key(Document *d, TSNode node, int kind, GfmTaskItem task, uint32_t base) {
  uint32_t i = base, e = end(node);
  uint64_t h = UINT64_C(0xcbf29ce484222325) ^ kind;
  for (; i + 4 <= e; i += 4) {
    uint64_t x = (uint64_t)text_at(d, i) | (uint64_t)text_at(d, i + 1) << 16 |
                 (uint64_t)text_at(d, i + 2) << 32 | (uint64_t)text_at(d, i + 3) << 48;
    h = mix(h, x);
  }
  for (; i < e; i++)
    h = mix(h, text_at(d, i));
  if (kind == PARAGRAPH) {
    h = mix(h, leaf_lazy_definition_line(d, node));
    h = mix(h, leaf_definition_padding(d, node));
    if (base < start(node)) {
      h = mix(h, start(node) - base);
      if (task.cont_end > task.cont_start && task.cont_start >= base &&
          task.cont_end <= start(node))
        h = mix(h, (task.cont_start - base) | (uint64_t)(task.cont_end - base) << 32);
    }
  }
  return layout_key(d, node, base, mix(h, e - base));
}
static void trim(Document *d, uint32_t *a, uint32_t *b) {
  while (*a < *b && ws(text_at(d, *a)))
    (*a)++;
  while (*b > *a && ws(text_at(d, *b - 1)))
    (*b)--;
}
static uint32_t table_alignments(Document *d, const Words *cells) {
  uint32_t aligns = 0, columns = cells->n / 4;
  for (uint32_t c = 0; c < columns && c < 12; c++) {
    uint32_t a = cells->v[c * 4], b = cells->v[c * 4 + 1];
    bool left = a < b && text_at(d, a) == ':';
    bool right = a < b && text_at(d, b - 1) == ':';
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
static void resolve_table_row(Document *d, TSNode row, Words *cells, Words *out, LinkTargets *links,
                              Labels *deps) {
  gfm_split_table_cells(d, row, cells);
  uint32_t count = cells->n / 4;
  for (uint32_t c = 0; c < count; c++) {
    gfm_leaf_table_cell(d, cells->v[c * 4], cells->v[c * 4 + 1]);
    inline_resolve(&d->leaf, ATX, d->gfm, d->cjk, d->math, d->defs, out, links, deps);
  }
}
static void table(Document *d, TSNode node, Words *out, LinkTargets *links, Labels *deps) {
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
    resolve_table_row(d, row, &cells, out, links, deps);
  }
  while (last > start(node) && (text_at(d, last - 1) == '\n' || text_at(d, last - 1) == '\r'))
    last--;
  out->v[at + 1] = last;
  out->v[at + 3] = (columns < 255 ? columns : 255) | aligns;
  free(cells.v);
}
static void build_leaf_items(Document *d, TSNode node, int kind, GfmTaskItem task, Cache *e) {
  if (kind == TABLE_LEAF) {
    table(d, node, &e->items, &e->links, &e->deps);
    return;
  }
  if (kind == STANDALONE_TASK_LEAF) {
    leaf_single(d, start(node), end(node));
    inline_resolve(&d->leaf, PARAGRAPH, d->gfm, d->cjk, d->math, d->defs, &e->items, &e->links,
                   &e->deps);
    return;
  }
  leaf_build_with_task(d, node, kind, task);
  inline_resolve(&d->leaf, kind, d->gfm, d->cjk, d->math, d->defs, &e->items, &e->links, &e->deps);
}
static Cache *get_or_build_leaf(Document *d, TSNode node, int kind, GfmTaskItem task,
                                uint32_t *out_base) {
  uint32_t base =
      (kind == PARAGRAPH && !ts_node_is_null(task.task)) ? start(task.task) : start(node);
  *out_base = base;
  uint64_t key = leaf_key(d, node, kind, task, base);
  uint32_t bucket = key & (CACHE_BUCKETS - 1);
  Cache *e = d->cache[bucket];
  while (e && e->key != key)
    e = e->next;
  if (!e) {
    e = calloc(1, sizeof(*e));
    if (!e)
      abort();
    e->key = key;
    build_leaf_items(d, node, kind, task, e);
    for (uint32_t i = 0; i < e->items.n; i += 4) {
      e->items.v[i] -= base;
      e->items.v[i + 1] -= base;
    }
    for (uint32_t i = 0; i < e->links.spans.n; i += 6) {
      e->links.spans.v[i] -= base;
      e->links.spans.v[i + 1] -= base;
      e->links.spans.v[i + 2] -= base;
      e->links.spans.v[i + 3] -= base;
    }
    e->next = d->cache[bucket];
    d->cache[bucket] = e;
    d->cache_count++;
  }
  e->used = d->epoch;
  return e;
}
static void resolve_leaf(Document *d, TSNode node, int kind, GfmTaskItem task) {
  uint32_t base = 0;
  Cache *e = get_or_build_leaf(d, node, kind, task, &base);
  for (uint32_t i = 0; i < e->items.n; i += 4)
    record(&d->out, e->items.v[i] + base, e->items.v[i + 1] + base, e->items.v[i + 2],
           e->items.v[i + 3]);
}
static void resolve_leaf_links(Document *d, TSNode node, int kind, GfmTaskItem task, uint32_t from,
                               uint32_t to) {
  uint32_t base = 0;
  Cache *e = get_or_build_leaf(d, node, kind, task, &base);
  for (uint32_t i = 0; i < e->links.spans.n; i += 6) {
    uint32_t s = e->links.spans.v[i] + base;
    uint32_t end_pos = e->links.spans.v[i + 1] + base;
    if (end_pos <= from || s >= to)
      continue;
    uint32_t ls = e->links.spans.v[i + 2] + base;
    uint32_t le = e->links.spans.v[i + 3] + base;
    uint32_t uoff = e->links.spans.v[i + 4];
    uint32_t ulen = e->links.spans.v[i + 5];
    link_target(&d->link_out, s, end_pos, ls, le, ulen ? e->links.urls + uoff : "", ulen);
  }
}
static bool has_leaves(Document *d, TSNode n) {
  Ids *i = &d->ids;
  uint16_t id = ts_node_symbol(n);
  return (!i->math_flow || id != i->math_flow) && id != i->fenced_code_block &&
         id != i->indented_code_block && id != i->html_block && id != i->pipe_table &&
         id != i->atx_heading && id != i->thematic_break && id != i->inline_node;
}
static bool same_ref(cmark_reference *a, cmark_reference *b) {
  if (!a || !b)
    return a == b;
  const char *au = a->url ? (char *)a->url : "", *bu = b->url ? (char *)b->url : "";
  const char *at = a->title ? (char *)a->title : "", *bt = b->title ? (char *)b->title : "";
  return !strcmp(au, bu) && !strcmp(at, bt);
}
static void *malloc_array(uint32_t n, size_t size) {
  if (!n)
    return NULL;
  if (!size || (size_t)n > SIZE_MAX / size)
    abort();
  void *ptr = malloc((size_t)n * size);
  if (!ptr)
    abort();
  return ptr;
}
static int ref_ptr_cmp(const void *p1, const void *p2) {
  const cmark_reference *r1 = *(const cmark_reference *const *)p1;
  const cmark_reference *r2 = *(const cmark_reference *const *)p2;
  int res = strcmp((const char *)r1->label, (const char *)r2->label);
  if (res)
    return res;
  if (r1->age < r2->age)
    return -1;
  return r1->age > r2->age ? 1 : 0;
}
static cmark_reference **collect_unique_refs(const cmark_reference_map *map, uint32_t *out_len) {
  uint32_t count = 0;
  for (cmark_reference *r = map->refs; r; r = r->next)
    count++;
  if (!count) {
    *out_len = 0;
    return NULL;
  }
  cmark_reference **refs = malloc_array(count, sizeof(*refs));
  uint32_t n = 0;
  for (cmark_reference *r = map->refs; r; r = r->next)
    refs[n++] = r;
  qsort(refs, n, sizeof(*refs), ref_ptr_cmp);
  uint32_t unique = 1;
  for (uint32_t i = 1; i < n; i++) {
    if (strcmp((const char *)refs[i]->label, (const char *)refs[unique - 1]->label) != 0)
      refs[unique++] = refs[i];
  }
  *out_len = unique;
  return refs;
}
static bool refs_changed(const cmark_reference_map *a, const cmark_reference_map *b) {
  uint32_t na = 0, nb = 0;
  cmark_reference **ra = collect_unique_refs(a, &na);
  cmark_reference **rb = collect_unique_refs(b, &nb);
  bool changed = na != nb;
  for (uint32_t i = 0; !changed && i < na; i++) {
    if (strcmp((const char *)ra[i]->label, (const char *)rb[i]->label) != 0 ||
        !same_ref(ra[i], rb[i]))
      changed = true;
  }
  free(ra);
  free(rb);
  return changed;
}
static void insert_source(Document *d, TSNode n, cmark_reference_map *map) {
  uint32_t at = 0;
  while (at < d->source_count && d->sources[at].start < start(n))
    at++;
  if (at < d->source_count && d->sources[at].start == start(n)) {
    if (refs_changed(d->sources[at].map, map))
      d->defs_dirty = true;
    cmark_reference_map_free(d->sources[at].map);
    d->sources[at] = (DefSource){start(n), end(n), map};
    return;
  }
  reserve((void **)&d->sources, &d->source_cap, d->source_count + 1, sizeof(DefSource));
  memmove(d->sources + at + 1, d->sources + at, (d->source_count - at) * sizeof(DefSource));
  d->sources[at] = (DefSource){start(n), end(n), map};
  d->source_count++;
  d->defs_dirty = true;
}
static void scan_definitions(Document *d, TSTreeCursor *cursor, uint32_t from, uint32_t to,
                             GfmTaskItem task) {
  TSNode n = ts_tree_cursor_current_node(cursor);
  if (is(n, d->ids.paragraph) || is(n, d->ids.reference_definition)) {
    TSNode in = child(n, d->ids.inline_node);
    if (ts_node_is_null(in))
      return;
    uint32_t a = start(in);
    while (a < d->len && (text_at(d, a) == ' ' || text_at(d, a) == '\t'))
      a++;
    if (a >= d->len || text_at(d, a) != '[')
      return;
    GfmTaskItem prefix = (!d->gfm && ts_node_eq(n, task.owner)) ? task : (GfmTaskItem){0};
    leaf_build_with_task(d, n, PARAGRAPH, prefix);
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
  GfmTaskItem child_task = d->gfm ? (GfmTaskItem){0} : gfm_task_item_in_range(d, n, from, to);
  do {
    if (start(ts_tree_cursor_current_node(cursor)) > to)
      break;
    scan_definitions(d, cursor, from, to, child_task);
  } while (ts_tree_cursor_goto_next_sibling(cursor));
  ts_tree_cursor_goto_parent(cursor);
}
static void scan_range(Document *d, uint32_t from, uint32_t to) {
  TSTreeCursor cursor = ts_tree_cursor_new(ts_tree_root_node(d->tree));
  scan_definitions(d, &cursor, from, to, (GfmTaskItem){0});
  ts_tree_cursor_delete(&cursor);
}
static uint32_t remove_sources(Document *d, uint32_t from, uint32_t to) {
  uint32_t j = 0, earliest = from;
  for (uint32_t i = 0; i < d->source_count; i++) {
    DefSource s = d->sources[i];
    if (s.end <= from || s.start > to) {
      d->sources[j++] = s;
      continue;
    }
    if (s.start < earliest)
      earliest = s.start;
    cmark_reference_map_free(s.map);
    d->defs_dirty = true;
  }
  d->source_count = j;
  return earliest;
}
static void copy_refs(cmark_reference_map *to, cmark_reference_map *from) {
  // Prepend in reverse so duplicate labels retain their original order.
  uint32_t count = 0;
  for (cmark_reference *r = from->refs; r; r = r->next)
    count++;
  if (!count)
    return;
  cmark_reference **refs = malloc_array(count, sizeof(*refs));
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
static bool deps_changed(Cache *e, cmark_reference_map *a, cmark_reference_map *b) {
  for (uint32_t i = 0; i < e->deps.n; i++) {
    cmark_chunk label = {(unsigned char *)e->deps.v[i], strlen(e->deps.v[i])};
    if (!same_ref(cmark_reference_lookup(a, &label), cmark_reference_lookup(b, &label)))
      return true;
  }
  return false;
}
static void evict_changed_cache_deps(Document *d, cmark_reference_map *next) {
  for (uint32_t i = 0; i < CACHE_BUCKETS; i++) {
    Cache **p = &d->cache[i];
    while (*p) {
      Cache *e = *p;
      if (!deps_changed(e, d->defs, next)) {
        p = &e->next;
        continue;
      }
      *p = e->next;
      clear_entry(e);
      d->cache_count--;
    }
  }
}
static void rebuild_defs(Document *d) {
  d->defs_dirty = false;
  d->ref_rebuilds++;
  cmark_reference_map *next = cmark_reference_map_new(cmark_get_default_mem_allocator());
  for (uint32_t i = 0; i < d->source_count; i++) {
    d->defs_visited += d->sources[i].map->size;
    copy_refs(next, d->sources[i].map);
  }
  if (refs_changed(d->defs, next))
    evict_changed_cache_deps(d, next);
  cmark_reference_map_free(d->defs);
  d->defs = next;
}
static void sweep_cache(Document *d) {
  if (d->cache_count < 8192 || d->epoch <= 256)
    return;
  uint32_t cutoff = d->epoch - 256;
  for (uint32_t i = 0; i < CACHE_BUCKETS; i++) {
    Cache **p = &d->cache[i];
    while (*p) {
      Cache *e = *p;
      if (e->used >= cutoff) {
        p = &e->next;
        continue;
      }
      *p = e->next;
      clear_entry(e);
      d->cache_count--;
    }
  }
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
static void emit_continuation_marks(Document *d, TSNode n) {
  if (is(n, d->ids.block_continuation)) {
    for (uint32_t at = start(n); at < end(n); at++)
      if (text_at(d, at) == '>')
        record(&d->out, at, at + 1, QUOTE_MARK, 0);
    return;
  }
  for (uint32_t j = 0; j < ts_node_named_child_count(n); j++)
    emit_continuation_marks(d, ts_node_named_child(n, j));
}
static void emit_nested_quote_marks(Document *d, TSNode n) {
  for (TSNode parent = ts_node_parent(n); !ts_node_is_null(parent); parent = ts_node_parent(parent)) {
    if (!is(parent, d->ids.block_quote))
      continue;
    emit_continuation_marks(d, n);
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
    while (e > tail && ws(text_at(d, e - 1)))
      e--;
    return e == tail ? item_end(d, c) : e;
  }
  while (e > start(n) && ws(text_at(d, e - 1)))
    e--;
  return e;
}
static bool emit(Document *d, TSNode n, TSNode parent, GfmTaskItem task) {
  Ids *i = &d->ids;
  uint16_t id = ts_node_symbol(n);
  uint32_t s = start(n), e = end(n);
  if (id == i->paragraph || id == i->reference_definition) {
    emit_nested_quote_marks(d, n);
    int kind = is(parent, i->setext_heading) ? SETEXT : PARAGRAPH;
    GfmTaskItem prefix =
        (!d->gfm && kind == PARAGRAPH && ts_node_eq(n, task.owner)) ? task : (GfmTaskItem){0};
    resolve_leaf(d, n, kind, prefix);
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
    resolve_leaf(d, n, ATX, (GfmTaskItem){0});
    return false;
  }
  if (id == i->setext_heading) {
    uint32_t level = emit_setext_marks(d, n);
    record(&d->out, s, e, H, level);
    return true;
  }
  if (id == i->pipe_table) {
    emit_nested_quote_marks(d, n);
    TSNode delim = child(n, i->pipe_table_delimiter_row);
    if (!ts_node_is_null(delim))
      record(&d->out, start(delim), end(delim), TABLE_DELIMITER_ROW, 0);
    resolve_leaf(d, n, TABLE_LEAF, (GfmTaskItem){0});
    return false;
  }
  if (i->math_flow && id == i->math_flow) {
    emit_nested_quote_marks(d, n);
    return false;
  }
  if (id == i->fenced_code_block) {
    record(&d->out, s, e, CODE, 1);
    emit_nested_quote_marks(d, n);
    emit_fence_marks(d, n);
    return false;
  }
  if (id == i->indented_code_block) {
    record(&d->out, s, e, CODE, 0);
    return false;
  }
  if (id == i->html_block) {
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
    emit_continuation_marks(d, n);
    return false;
  }
  if (id == i->block_quote_marker) {
    record(&d->out, s, e, QUOTE_MARK, 0);
    return false;
  }
  if (id == i->list) {
    TSNode marker = ts_node_named_child(ts_node_named_child(n, 0), 0);
    record(&d->out, s, e, LIST, is(marker, i->marker_dot) || is(marker, i->marker_paren));
    return true;
  }
  if (id == i->list_item) {
    record(&d->out, s, item_end(d, n), LI, 0);
    return true;
  }
  for (uint32_t j = 0; j < 5; j++)
    if (id == i->list_markers[j]) {
      record(&d->out, s, e, LIST_MARK, 0);
      return false;
    }
  if (id == i->task_checked || id == i->task_unchecked) {
    bool has_content = !ts_node_is_null(task.owner) && ts_node_eq(n, task.task);
    if (d->gfm && has_content) {
      record(&d->out, s, e, TASK, id == i->task_checked);
      return false;
    }
    if (!has_content)
      resolve_leaf(d, n, STANDALONE_TASK_LEAF, (GfmTaskItem){0});
    return false;
  }
  return true;
}
static bool fold(Document *d, TSNode n) {
  const char *kind = ts_node_type(n);
  uint32_t a = start(n), b = is(n, d->ids.list_item) ? item_end(d, n) : end(n);
  trim(d, &a, &b);
  bool foldable = !strcmp(kind, "section") || is(n, d->ids.fenced_code_block) ||
                  (d->math && is(n, d->ids.math_flow)) || is(n, d->ids.block_quote) ||
                  is(n, d->ids.list_item) || (d->gfm && is(n, d->ids.pipe_table)) ||
                  is(n, d->ids.html_block);
  for (uint32_t j = a; foldable && j < b; j++) {
    if (text_at(d, j) == '\n') {
      word(&d->out, a);
      word(&d->out, b);
      break;
    }
  }
  return !is(n, d->ids.paragraph) && !(d->math && is(n, d->ids.math_flow)) &&
         !is(n, d->ids.fenced_code_block) && !is(n, d->ids.html_block) &&
         !is(n, d->ids.pipe_table) && !is(n, d->ids.indented_code_block);
}
static bool injection(Document *d, TSNode n) {
  if (!is(n, d->ids.fenced_code_block))
    return has_leaves(d, n);
  TSNode info = child(n, d->ids.info_string), content = child(n, d->ids.code_fence_content);
  uint32_t a = 0, b = 0;
  if (!ts_node_is_null(info)) {
    a = start(info);
    uint32_t e = end(info);
    while (a < e && (text_at(d, a) == ' ' || text_at(d, a) == '\t'))
      a++;
    b = a;
    while (b < e && !ws(text_at(d, b)))
      b++;
  }
  if (!ts_node_is_null(content))
    record(&d->out, start(content), end(content), a, b);
  return false;
}
static bool emit_links(Document *d, TSNode n, TSNode parent, GfmTaskItem task, uint32_t from,
                       uint32_t to) {
  Ids *i = &d->ids;
  uint16_t id = ts_node_symbol(n);
  if (id == i->paragraph || id == i->reference_definition) {
    int kind = is(parent, i->setext_heading) ? SETEXT : PARAGRAPH;
    GfmTaskItem prefix =
        (!d->gfm && kind == PARAGRAPH && ts_node_eq(n, task.owner)) ? task : (GfmTaskItem){0};
    resolve_leaf_links(d, n, kind, prefix, from, to);
    return false;
  }
  if (id == i->atx_heading) {
    resolve_leaf_links(d, n, ATX, (GfmTaskItem){0}, from, to);
    return false;
  }
  if (id == i->pipe_table) {
    resolve_leaf_links(d, n, TABLE_LEAF, (GfmTaskItem){0}, from, to);
    return false;
  }
  if (id == i->task_checked || id == i->task_unchecked) {
    bool has_content = !ts_node_is_null(task.owner) && ts_node_eq(n, task.task);
    if (!has_content)
      resolve_leaf_links(d, n, STANDALONE_TASK_LEAF, (GfmTaskItem){0}, from, to);
    return false;
  }
  return has_leaves(d, n);
}
static void emit_skipped_task_paragraph(Document *d, GfmTaskItem task, TSNode ch, uint32_t from,
                                        uint32_t to, int mode) {
  if (d->gfm || ts_node_is_null(task.owner))
    return;
  if (start(task.task) >= to || end(task.owner) <= from || start(ch) > start(task.owner))
    return;
  if (mode == 3) {
    resolve_leaf_links(d, task.owner, PARAGRAPH, task, from, to);
    return;
  }
  emit_nested_quote_marks(d, task.owner);
  resolve_leaf(d, task.owner, PARAGRAPH, task);
}
static bool stop_before_child(Document *d, GfmTaskItem task, TSNode ch, uint32_t from, uint32_t to,
                              int mode) {
  bool leaf_mode = mode == 0 || mode == 3;
  if (start(ch) < to || (leaf_mode && end(ch) == start(ch)))
    return false;
  if (leaf_mode)
    emit_skipped_task_paragraph(d, task, ch, from, to, mode);
  return true;
}
static void visit(Document *d, TSTreeCursor *c, uint32_t from, uint32_t to, int mode, TSNode parent,
                  GfmTaskItem task) {
  TSNode n = ts_tree_cursor_current_node(c);
  bool descend;
  if (mode == 1)
    descend = fold(d, n);
  else if (mode == 2)
    descend = injection(d, n);
  else if (mode == 3)
    descend = emit_links(d, n, parent, task, from, to);
  else
    descend = emit(d, n, parent, task);
  if (!descend || ts_tree_cursor_goto_first_child_for_byte(c, from * 2) < 0)
    return;
  GfmTaskItem child_task =
      (mode == 0 || mode == 3) ? gfm_task_item_in_range(d, n, from, to) : (GfmTaskItem){0};
  do {
    TSNode ch = ts_tree_cursor_current_node(c);
    if (stop_before_child(d, child_task, ch, from, to, mode))
      break;
    visit(d, c, from, to, mode, n, child_task);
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
  visit(d, &c, from, to, mode, (TSNode){0}, (GfmTaskItem){0});
  ts_tree_cursor_delete(&c);
  return d->out.n;
}
static bool metadata_delimiter(Document *d, uint32_t row, uint16_t marker) {
  uint32_t lines = text_line_count(&d->seq);
  if (row >= lines)
    return false;
  uint32_t a = text_row_start(&d->seq, row);
  uint32_t b = row + 1 < lines ? text_row_start(&d->seq, row + 1) : d->len;
  if (b - a < 3 || text_at(d, a) != marker || text_at(d, a + 1) != marker ||
      text_at(d, a + 2) != marker)
    return false;
  for (uint32_t i = a + 3; i < b; i++)
    if (!ws(text_at(d, i)))
      return false;
  return true;
}
static uint32_t row_end_offset(Document *d, uint32_t row) {
  uint32_t lines = text_line_count(&d->seq);
  return row + 1 < lines ? text_row_start(&d->seq, row + 1) : d->len;
}
static void recompute_frontmatter(Document *d) {
  d->fm_has_open = false;
  d->fm_marker = 0;
  d->fm_end_row = UINT32_MAX;
  d->metadata_end = 0;
  if (!d->frontmatter || !d->len)
    return;
  uint16_t marker = text_at(d, 0);
  if (marker != '-' && marker != '+')
    return;
  d->fm_scans++;
  if (!metadata_delimiter(d, 0, marker))
    return;
  d->fm_has_open = true;
  d->fm_marker = marker;
  uint32_t lines = text_line_count(&d->seq);
  for (uint32_t row = 1; row < lines; row++) {
    if (!metadata_delimiter(d, row, marker))
      continue;
    d->fm_end_row = row;
    d->metadata_end = row_end_offset(d, row);
    return;
  }
}
typedef struct {
  uint32_t start_row;
  uint32_t new_end_row;
} EditRowSpan;

static void update_frontmatter_for_edits(Document *d, const EditRowSpan *rows, uint32_t count) {
  if (!d->frontmatter || !count)
    return;
  if (rows[0].start_row == 0) {
    recompute_frontmatter(d);
    return;
  }
  if (!d->fm_has_open)
    return;
  if (d->fm_end_row != UINT32_MAX) {
    if (rows[0].start_row <= d->fm_end_row)
      recompute_frontmatter(d);
    return;
  }
  // Opening fence exists at row 0 without a closer: check only edited rows.
  uint32_t lines = text_line_count(&d->seq);
  for (uint32_t k = 0; k < count; k++) {
    uint32_t lo = rows[k].start_row > 0 ? rows[k].start_row : 1;
    uint32_t hi = rows[k].new_end_row;
    if (hi >= lines)
      hi = lines - 1;
    for (uint32_t row = lo; row <= hi; row++) {
      if (!metadata_delimiter(d, row, d->fm_marker))
        continue;
      d->fm_end_row = row;
      d->metadata_end = row_end_offset(d, row);
      return;
    }
  }
}
static inline bool is_high_surrogate(uint16_t u) { return u >= 0xd800 && u <= 0xdbff; }
static inline bool is_low_surrogate(uint16_t u) { return u >= 0xdc00 && u <= 0xdfff; }

static const char *ts_read_chunk(void *payload, uint32_t byte_index, TSPoint position,
                                 uint32_t *bytes_read) {
  (void)position;
  Document *d = payload;
  uint32_t unit_index = byte_index / 2;
  if (unit_index >= d->seq.len) {
    *bytes_read = 0;
    return NULL;
  }
  uint32_t chunk_start = 0;
  uint32_t idx = text_locate(&d->seq, unit_index, &chunk_start);
  const TextChunk *c = &d->seq.chunks[idx];
  uint32_t in_chunk = unit_index - chunk_start;
  uint32_t avail = c->len - in_chunk;
  if (avail > TEXT_CHUNK_MAX)
    avail = TEXT_CHUNK_MAX;
  uint16_t next_unit = 0;
  if (in_chunk + avail < c->len)
    next_unit = c->units[in_chunk + avail];
  else if (idx + 1 < d->seq.chunk_count)
    next_unit = d->seq.chunks[idx + 1].units[0];
  if (is_high_surrogate(c->units[in_chunk + avail - 1]) && is_low_surrogate(next_unit)) {
    if (avail == 1) {
      d->ts_pair[0] = c->units[in_chunk];
      d->ts_pair[1] = next_unit;
      *bytes_read = 4;
      return (const char *)d->ts_pair;
    }
    avail--;
  }
  if (c->nul_count == 0) {
    *bytes_read = avail * 2;
    return (const char *)(c->units + in_chunk);
  }
  if (!d->ts_read_buf) {
    d->ts_read_buf = malloc(TEXT_CHUNK_MAX * sizeof(uint16_t));
    if (!d->ts_read_buf)
      abort();
  }
  for (uint32_t i = 0; i < avail; i++) {
    uint16_t u = c->units[in_chunk + i];
    d->ts_read_buf[i] = u ? u : 0xfffd;
  }
  *bytes_read = avail * 2;
  return (const char *)d->ts_read_buf;
}
static bool language_supports_table_profile(const TSLanguage *language) {
  if (!language || language->abi_version < 15)
    return false;
  if (!language->external_scanner.create || !language->external_scanner.deserialize)
    return false;
  return language->metadata.major_version > 0 || language->metadata.minor_version >= 2;
}
#ifdef __wasm__
static const TSLanguage *pending_cm_language = NULL;
#else
static _Thread_local const TSLanguage *pending_cm_language = NULL;
#endif
static void *cm_scanner_create(void) {
  const TSLanguage *orig = pending_cm_language;
  void *payload = orig->external_scanner.create();
  if (payload) {
    const char disable_tables = (char)0xfe;
    orig->external_scanner.deserialize(payload, &disable_tables, 1);
  }
  return payload;
}
static TSTree *parse(Document *d, TSTree *old) {
  uint32_t parse_start = d->metadata_end;
  if (!parse_start && d->len && text_at(d, 0) == 0xfeff)
    parse_start = 1;
  TSRange range = {.start_byte = parse_start * 2,
                   .end_byte = d->len * 2,
                   .start_point = text_point(&d->seq, parse_start),
                   .end_point = text_point(&d->seq, d->len)};
  ts_parser_set_included_ranges(d->parser, &range, 1);
  const TSLanguage *prev_cm_language = pending_cm_language;
  pending_cm_language = d->base_language;
  TSInput input = {.payload = d, .read = ts_read_chunk, .encoding = TSInputEncodingUTF16LE};
  TSTree *tree = ts_parser_parse(d->parser, old, input);
  pending_cm_language = prev_cm_language;
  return tree;
}
// `language` is the markdown grammar the host loaded (web-tree-sitter's Language[0]).
Document *tsmd_new(uint32_t gfm, const TSLanguage *language) {
  if (!language_supports_table_profile(language))
    return NULL;
  Document *d = calloc(1, sizeof(*d));
  d->parser = ts_parser_new();
  d->base_language = language;
  d->cm_language = *language;
  d->cm_language.external_scanner.create = cm_scanner_create;
  d->ids = make_ids(language);
  d->gfm = (gfm & 1) != 0;
  d->frontmatter = (gfm & 2) != 0;
  d->cjk = (gfm & 4) != 0;
  d->math = (gfm & 8) != 0;
  ts_parser_set_language(d->parser, d->gfm ? language : &d->cm_language);
  d->fm_end_row = UINT32_MAX;
  d->cache = calloc(CACHE_BUCKETS, sizeof(Cache *));
  d->defs = cmark_reference_map_new(cmark_get_default_mem_allocator());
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
  text_free(&d->seq);
  free(d->input);
  free(d->source_flat);
  free(d->slice_buf);
  free(d->batch_meta);
  free(d->ts_read_buf);
  free(d->out.v);
  free(d->spare.v);
  free(d->link_out.spans.v);
  free(d->link_out.urls);
  free(d->leaf.text);
  free(d->leaf.starts.v);
  free(d->leaf.ends.v);
  free(d->semantic);
  free(d);
}
uint16_t *tsmd_input(Document *d, uint32_t n) {
  if (n == UINT32_MAX)
    abort();
  reserve((void **)&d->input, &d->input_cap, n + 1, sizeof(uint16_t));
  d->input_len = n;
  return d->input;
}
uint32_t *tsmd_batch_meta(Document *d, uint32_t count) {
  if (count > UINT32_MAX / 3)
    abort();
  reserve((void **)&d->batch_meta, &d->batch_cap, count * 3, sizeof(uint32_t));
  d->batch_count = count;
  return d->batch_meta;
}
void tsmd_set_text(Document *d) {
  d->source_flat_valid = false;
  d->batch_count = 0;
  text_set(&d->seq, d->input, d->input_len);
  d->len = d->seq.len;
  d->input_len = 0;
  clear_sources(d);
  clear_cache(d);
  ts_tree_delete(d->tree);
  recompute_frontmatter(d);
  d->tree = parse(d, NULL);
  scan_range(d, 0, d->len);
  if (d->defs_dirty)
    rebuild_defs(d);
}
void tsmd_reparse(Document *d) {
  if (!d->tree)
    return;
  TSTree *old = d->tree;
  d->tree = parse(d, old);
  ts_tree_delete(old);
}
typedef struct {
  uint32_t from;
  uint32_t to;
} ScanSpan;

static void shift_sources(Document *d, uint32_t after, int64_t delta) {
  if (!delta)
    return;
  for (uint32_t i = 0; i < d->source_count; i++) {
    if (d->sources[i].start > after) {
      d->sources[i].start = (uint32_t)((int64_t)d->sources[i].start + delta);
      d->sources[i].end = (uint32_t)((int64_t)d->sources[i].end + delta);
    }
  }
}

static bool validate_batch(const Document *d, uint32_t count) {
  if (count > d->batch_count || count > d->batch_cap / 3)
    return false;
  uint32_t prev_end = 0;
  uint32_t total_ins = 0;
  uint64_t final_len = d->len;
  for (uint32_t k = 0; k < count; k++) {
    uint32_t a = d->batch_meta[k * 3];
    uint32_t b = d->batch_meta[k * 3 + 1];
    uint32_t ins_len = d->batch_meta[k * 3 + 2];
    if (a < prev_end || a > b || b > d->len)
      return false;
    if (ins_len > d->input_len - total_ins)
      return false;
    total_ins += ins_len;
    final_len = final_len - (uint64_t)(b - a) + (uint64_t)ins_len;
    if (final_len > UINT32_MAX / 2)
      return false;
    prev_end = b;
  }
  return true;
}

void tsmd_edit_batch(Document *d, uint32_t count) {
  if (!count)
    return;
  if (!validate_batch(d, count))
    abort();
  d->source_flat_valid = false;
  ScanSpan stack_spans[32];
  EditRowSpan stack_rows[32];
  ScanSpan *spans = count <= 32 ? stack_spans : malloc_array(count, sizeof(ScanSpan));
  EditRowSpan *rows = count <= 32 ? stack_rows : malloc_array(count, sizeof(EditRowSpan));

  TSTree *old = d->tree;
  uint32_t old_meta_end = d->metadata_end;
  int64_t shift = 0;
  uint32_t text_off = 0;

  for (uint32_t k = 0; k < count; k++) {
    uint32_t orig_a = d->batch_meta[k * 3];
    uint32_t orig_b = d->batch_meta[k * 3 + 1];
    uint32_t ins_len = d->batch_meta[k * 3 + 2];
    uint32_t a = (uint32_t)((int64_t)orig_a + shift);
    uint32_t b = (uint32_t)((int64_t)orig_b + shift);
    uint32_t e = a + ins_len;
    int64_t delta = (int64_t)e - (int64_t)b;

    TSInputEdit edit = {.start_byte = a * 2,
                        .old_end_byte = b * 2,
                        .new_end_byte = e * 2,
                        .start_point = text_point(&d->seq, a),
                        .old_end_point = text_point(&d->seq, b)};
    text_splice(&d->seq, a, b, d->input + text_off, ins_len);
    d->len = d->seq.len;
    edit.new_end_point = text_point(&d->seq, e);
    if (old)
      ts_tree_edit(old, &edit);

    uint32_t scan_from = remove_sources(d, a, b);
    shift_sources(d, b, delta);
    uint32_t next_from = remove_sources(d, a, e);
    if (next_from < scan_from)
      scan_from = next_from;

    spans[k] = (ScanSpan){scan_from, e};
    rows[k] = (EditRowSpan){edit.start_point.row, edit.new_end_point.row};
    shift += delta;
    text_off += ins_len;
  }
  d->input_len = 0;
  d->batch_count = 0;

  update_frontmatter_for_edits(d, rows, count);
  d->tree = parse(d, old);
  uint32_t range_count = 0;
  TSRange *ranges = old ? ts_tree_get_changed_ranges(old, d->tree, &range_count) : NULL;
  ts_tree_delete(old);
  d->epoch++;

  uint32_t fm_hi = 0;
  uint32_t fm_from = 0;
  if (old_meta_end != d->metadata_end) {
    fm_hi = old_meta_end > d->metadata_end ? old_meta_end : d->metadata_end;
    if (fm_hi > d->len)
      fm_hi = d->len;
    fm_from = remove_sources(d, 0, fm_hi);
  }

  uint32_t stack_rf[32];
  uint32_t *range_froms = range_count <= 32 ? stack_rf : malloc_array(range_count, sizeof(uint32_t));
  for (uint32_t i = 0; i < range_count; i++)
    range_froms[i] = remove_sources(d, ranges[i].start_byte / 2, ranges[i].end_byte / 2);

  if (old_meta_end != d->metadata_end)
    scan_range(d, fm_from, fm_hi);
  for (uint32_t k = 0; k < count; k++)
    scan_range(d, spans[k].from, spans[k].to);
  for (uint32_t i = 0; i < range_count; i++)
    scan_range(d, range_froms[i], ranges[i].end_byte / 2);

  if (range_count > 32)
    free(range_froms);
  free(ranges);
  if (count > 32) {
    free(spans);
    free(rows);
  }
  if (d->defs_dirty)
    rebuild_defs(d);
  sweep_cache(d);
}
void tsmd_edit(Document *d, uint32_t a, uint32_t b) {
  uint32_t *meta = tsmd_batch_meta(d, 1);
  meta[0] = a;
  meta[1] = b;
  meta[2] = d->input_len;
  tsmd_edit_batch(d, 1);
}
uint32_t tsmd_decorations(Document *d, uint32_t a, uint32_t b) { return output(d, a, b, 0); }
uint32_t tsmd_folds(Document *d, uint32_t a, uint32_t b) { return output(d, a, b, 1); }
uint32_t tsmd_injections(Document *d, uint32_t a, uint32_t b) { return output(d, a, b, 2); }
uint32_t tsmd_link_targets(Document *d, uint32_t from, uint32_t to) {
  d->link_out.spans.n = 0;
  d->link_out.url_len = 0;
  if (!d->tree)
    return 0;
  if (to > d->len)
    to = d->len;
  if (from >= to)
    return 0;
  TSTreeCursor c = ts_tree_cursor_new(ts_tree_root_node(d->tree));
  visit(d, &c, from, to, 3, (TSNode){0}, (GfmTaskItem){0});
  ts_tree_cursor_delete(&c);
  return d->link_out.spans.n / 6;
}
uint32_t *tsmd_link_spans(Document *d) { return d->link_out.spans.v; }
char *tsmd_link_urls(Document *d) { return d->link_out.urls; }
uint32_t tsmd_link_urls_len(Document *d) { return d->link_out.url_len; }
uint32_t tsmd_highlights(Document *d, uint32_t a, uint32_t b) {
  output(d, a, b, 0);
  highlights(d);
  return d->out.n;
}
uint32_t *tsmd_out(Document *d) { return d->out.v; }
uint32_t tsmd_row_start(Document *d, uint32_t row) { return text_row_start(&d->seq, row); }
uint32_t tsmd_line_count(Document *d) { return text_line_count(&d->seq); }
uint16_t *tsmd_source(Document *d) {
  if (d->source_flat_valid && d->source_flat)
    return d->source_flat;
  reserve((void **)&d->source_flat, &d->source_flat_cap, d->len + 1, sizeof(uint16_t));
  if (d->len)
    text_copy_raw(&d->seq, 0, d->len, d->source_flat);
  d->source_flat[d->len] = 0;
  d->source_flat_valid = true;
  return d->source_flat;
}
uint16_t *tsmd_source_slice(Document *d, uint32_t from, uint32_t to) {
  if (from > to || to > d->len)
    return NULL;
  uint32_t count = to - from;
  reserve((void **)&d->slice_buf, &d->slice_cap, count + 1, sizeof(uint16_t));
  if (count)
    text_copy_raw(&d->seq, from, to, d->slice_buf);
  d->slice_buf[count] = 0;
  return d->slice_buf;
}
static uint32_t clamp_u32(uint64_t v) { return v > UINT32_MAX ? UINT32_MAX : (uint32_t)v; }
uint32_t tsmd_stats(Document *d) {
  d->out.n = 0;
  word(&d->out, clamp_u32(d->seq.units_moved));
  word(&d->out, clamp_u32(d->seq.lines_shifted));
  word(&d->out, clamp_u32(d->ref_rebuilds));
  word(&d->out, clamp_u32(d->fm_scans));
  word(&d->out, clamp_u32(d->defs_visited));
  return d->out.n;
}
