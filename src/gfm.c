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
