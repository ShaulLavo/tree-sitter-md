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

static bool is_list_marker(Document *d, TSNode n) {
  for (uint32_t j = 0; j < 5; j++)
    if (is(n, d->ids.list_markers[j]))
      return true;
  return false;
}

TSNode gfm_task_marker(Document *d, TSNode item) {
  TSTreeCursor c = ts_tree_cursor_new(item);
  TSNode result = {0};
  if (ts_tree_cursor_goto_first_child(&c)) {
    do {
      TSNode ch = ts_tree_cursor_current_node(&c);
      if (!ts_node_is_named(ch))
        continue;
      if (is(ch, d->ids.task_checked) || is(ch, d->ids.task_unchecked)) {
        result = ch;
        break;
      }
      if (!is(ch, d->ids.block_continuation) && !is_list_marker(d, ch))
        break;
    } while (ts_tree_cursor_goto_next_sibling(&c));
  }
  ts_tree_cursor_delete(&c);
  return result;
}

TSNode gfm_task_content_paragraph(Document *d, TSNode task) {
  if (ts_node_is_null(task))
    return (TSNode){0};
  TSNode next = ts_node_next_named_sibling(task);
  while (!ts_node_is_null(next) && is(next, d->ids.block_continuation))
    next = ts_node_next_named_sibling(next);
  if (!is(next, d->ids.paragraph))
    return (TSNode){0};
  if (gfm_blank_between(d, end(task), start(next)))
    return (TSNode){0};
  return next;
}

bool gfm_task_has_content(Document *d, TSNode task) {
  return !ts_node_is_null(gfm_task_content_paragraph(d, task));
}
