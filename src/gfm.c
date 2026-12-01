#include "gfm.h"

uint32_t gfm_authored_end(Document *d, uint32_t a, uint32_t limit) {
  uint32_t b = limit;
  while (b > a && ws(d->text[b - 1]))
    b--;
  while (b < limit && (d->text[b] == ' ' || d->text[b] == '\t'))
    b++;
  return b;
}

static void push_cell_bounds(Document *d, Words *out, uint32_t a, uint32_t b, uint32_t from,
                             uint32_t to) {
  while (a < b && ws(d->text[a]))
    a++;
  while (b > a && ws(d->text[b - 1]))
    b--;
  word(out, a);
  word(out, b);
  word(out, from);
  word(out, to);
}

static bool has_unescaped_trailing_pipe(Document *d, uint32_t a, uint32_t b) {
  if (b <= a || d->text[b - 1] != '|')
    return false;
  uint32_t escapes = 0;
  uint32_t at = b - 1;
  while (at > a && d->text[--at] == '\\')
    escapes++;
  return (escapes % 2) == 0;
}

void gfm_split_table_cells(Document *d, TSNode row, Words *out) {
  out->n = 0;
  uint32_t a = start(row);
  uint32_t b = gfm_authored_end(d, a, end(row));
  uint32_t finish = b;
  while (a < b && ws(d->text[a]))
    a++;
  uint32_t owner = a;
  while (b > a && ws(d->text[b - 1]))
    b--;
  if (a < b && d->text[a] == '|')
    a++;
  if (has_unescaped_trailing_pipe(d, a, b))
    b--;
  uint32_t from = a;
  for (; a < b; a++) {
    if (d->text[a] == '\\' && a + 1 < b) {
      a++;
      continue;
    }
    if (d->text[a] != '|')
      continue;
    push_cell_bounds(d, out, from, a, owner, a);
    from = a + 1;
    owner = a;
  }
  push_cell_bounds(d, out, from, b, owner, finish);
}

void gfm_leaf_table_cell(Document *d, uint32_t a, uint32_t b) {
  leaf_single(d, a, b);
  Leaf *leaf = &d->leaf;
  if (!leaf->n)
    return;
  uint32_t at = 0;
  for (uint32_t j = 0; j < leaf->n; j++) {
    uint32_t from = j;
    if (leaf->text[j] == '\\' && j + 1 < leaf->n && leaf->text[j + 1] == '|')
      j++;
    leaf->text[at] = leaf->text[j];
    leaf->starts.v[at] = leaf->starts.v[from];
    leaf->ends.v[at++] = leaf->ends.v[j];
  }
  leaf->n = at;
  leaf->starts.n = at + 1;
  leaf->ends.n = at;
  leaf->text[at] = 0;
  leaf->starts.v[at] = b;
}

bool gfm_blank_between(Document *d, uint32_t a, uint32_t b) {
  uint32_t lines = 0;
  for (; a < b; a++) {
    if (d->text[a] == '\r') {
      lines++;
      if (a + 1 < b && d->text[a + 1] == '\n')
        a++;
      continue;
    }
    if (d->text[a] == '\n')
      lines++;
  }
  return lines > 1;
}

TSNode gfm_task_marker(Document *d, TSNode item) {
  for (uint32_t i = 0; i < ts_node_named_child_count(item); i++) {
    TSNode c = ts_node_named_child(item, i);
    if (is(c, d->ids.task_checked) || is(c, d->ids.task_unchecked))
      return c;
  }
  return (TSNode){0};
}

TSNode gfm_task_content_paragraph(Document *d, TSNode item, TSNode task) {
  TSNode para = {0};
  for (uint32_t i = 0; i < ts_node_named_child_count(item); i++) {
    TSNode c = ts_node_named_child(item, i);
    if (is(c, d->ids.paragraph)) {
      para = c;
      break;
    }
  }
  if (ts_node_is_null(para))
    return (TSNode){0};
  if (!ts_node_is_null(task) && gfm_blank_between(d, end(task), start(para)))
    return (TSNode){0};
  return para;
}

bool gfm_task_has_content(Document *d, TSNode item, TSNode task) {
  return !ts_node_is_null(gfm_task_content_paragraph(d, item, task));
}

static uint32_t block_content_end(Document *d, TSNode n) {
  uint32_t b = gfm_authored_end(d, start(n), end(n));
  for (uint32_t i = ts_node_named_child_count(n); i > 0; i--) {
    TSNode c = ts_node_named_child(n, i - 1);
    if (end(c) < b)
      break;
    if (is(c, d->ids.block_continuation))
      b = start(c);
  }
  return gfm_authored_end(d, start(n), b);
}

static uint32_t strip_line_continuation(Document *d, TSNode node, uint32_t line_start,
                                        uint32_t line_end) {
  uint32_t at = line_start;
  for (uint32_t i = 0; i < ts_node_named_child_count(node); i++) {
    TSNode c = ts_node_named_child(node, i);
    if (!is(c, d->ids.block_continuation))
      continue;
    if (start(c) <= at && end(c) > at && end(c) <= line_end)
      at = end(c);
  }
  return at;
}

static bool line_is_blank(Document *d, TSNode node, uint32_t line_start, uint32_t line_end) {
  uint32_t at = strip_line_continuation(d, node, line_start, line_end);
  while (at < line_end && (d->text[at] == ' ' || d->text[at] == '\t'))
    at++;
  return at == line_end;
}

static uint32_t next_line_start(Document *d, uint32_t line_end, uint32_t limit) {
  if (line_end >= limit)
    return limit;
  if (d->text[line_end] == '\r') {
    line_end++;
    if (line_end < limit && d->text[line_end] == '\n')
      line_end++;
    return line_end;
  }
  if (d->text[line_end] == '\n')
    return line_end + 1;
  return line_end;
}

static bool split_indented_code(Document *d, TSNode code, uint32_t *para_end, uint32_t *resume) {
  uint32_t at = start(code), limit = end(code);
  *para_end = limit;
  *resume = 0;
  bool seen_content = false;
  while (at < limit) {
    uint32_t stop = at;
    while (stop < limit && d->text[stop] != '\n' && d->text[stop] != '\r')
      stop++;
    uint32_t next = next_line_start(d, stop, limit);
    if (!line_is_blank(d, code, at, stop)) {
      seen_content = true;
      at = next;
      continue;
    }
    if (!seen_content) {
      at = next;
      continue;
    }
    *para_end = at;
    // Advance past all consecutive blank lines to find whether code resumes.
    uint32_t scan = next;
    while (scan < limit) {
      uint32_t s_stop = scan;
      while (s_stop < limit && d->text[s_stop] != '\n' && d->text[s_stop] != '\r')
        s_stop++;
      if (!line_is_blank(d, code, scan, s_stop)) {
        *resume = strip_line_continuation(d, code, scan, s_stop);
        break;
      }
      scan = next_line_start(d, s_stop, limit);
    }
    return true;
  }
  return false;
}

PlainTableSpan gfm_plain_table_span(Document *d, TSNode table) {
  PlainTableSpan span = {.end_node = table, .end = end(table), .code_resume = 0};
  if (d->gfm || !is(table, d->ids.pipe_table))
    return span;
  uint32_t last_end = block_content_end(d, table);
  TSNode next = ts_node_next_named_sibling(table);
  while (!ts_node_is_null(next)) {
    bool is_code = is(next, d->ids.indented_code_block);
    bool is_para = is(next, d->ids.paragraph);
    if (!is_code && !is_para)
      break;
    if (gfm_blank_between(d, last_end, start(next)))
      break;
    if (is_code) {
      uint32_t para_end = 0, resume = 0;
      bool split = split_indented_code(d, next, &para_end, &resume);
      span.end_node = next;
      span.end = para_end;
      span.code_resume = resume;
      if (split)
        break;
      last_end = block_content_end(d, next);
      next = ts_node_next_named_sibling(next);
      continue;
    }
    span.end_node = next;
    span.end = end(next);
    last_end = block_content_end(d, next);
    next = ts_node_next_named_sibling(next);
  }
  return span;
}

bool gfm_consumed_by_plain_table(Document *d, TSNode node, TSNode *owner_table,
                                 uint32_t *code_resume) {
  if (d->gfm)
    return false;
  if (!is(node, d->ids.indented_code_block) && !is(node, d->ids.paragraph))
    return false;
  TSNode next = node;
  TSNode cur = ts_node_prev_named_sibling(node);
  while (!ts_node_is_null(cur)) {
    if (gfm_blank_between(d, block_content_end(d, cur), start(next)))
      return false;
    if (is(cur, d->ids.pipe_table)) {
      PlainTableSpan span = gfm_plain_table_span(d, cur);
      if (start(node) >= span.end)
        return false;
      if (owner_table)
        *owner_table = cur;
      if (code_resume)
        *code_resume = ts_node_eq(node, span.end_node) ? span.code_resume : 0;
      return true;
    }
    if (!is(cur, d->ids.indented_code_block) && !is(cur, d->ids.paragraph))
      return false;
    next = cur;
    cur = ts_node_prev_named_sibling(cur);
  }
  return false;
}
