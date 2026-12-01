#include "gfm.h"

uint32_t gfm_authored_end(Document *d, uint32_t a, uint32_t limit) {
  uint32_t b = limit;
  while (b > a && ws(text_at(d, b - 1)))
    b--;
  while (b < limit && (text_at(d, b) == ' ' || text_at(d, b) == '\t'))
    b++;
  return b;
}

static void push_cell_bounds(Document *d, Words *out, uint32_t a, uint32_t b, uint32_t from,
                             uint32_t to) {
  while (a < b && ws(text_at(d, a)))
    a++;
  while (b > a && ws(text_at(d, b - 1)))
    b--;
  word(out, a);
  word(out, b);
  word(out, from);
  word(out, to);
}

static bool has_unescaped_trailing_pipe(Document *d, uint32_t a, uint32_t b) {
  if (b <= a || text_at(d, b - 1) != '|')
    return false;
  uint32_t escapes = 0;
  uint32_t at = b - 1;
  while (at > a && text_at(d, --at) == '\\')
    escapes++;
  return (escapes % 2) == 0;
}

void gfm_split_table_cells(Document *d, TSNode row, Words *out) {
  out->n = 0;
  uint32_t a = start(row);
  uint32_t b = gfm_authored_end(d, a, end(row));
  uint32_t finish = b;
  while (a < b && ws(text_at(d, a)))
    a++;
  uint32_t owner = a;
  while (b > a && ws(text_at(d, b - 1)))
    b--;
  if (a < b && text_at(d, a) == '|')
    a++;
  if (has_unescaped_trailing_pipe(d, a, b))
    b--;
  uint32_t from = a;
  for (; a < b; a++) {
    uint16_t ch = text_at(d, a);
    if (ch == '\\' && a + 1 < b) {
      a++;
      continue;
    }
    if (ch != '|')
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
    uint16_t ch = text_at(d, a);
    if (ch == '\r') {
      if (++lines > 1)
        return true;
      if (a + 1 < b && text_at(d, a + 1) == '\n')
        a++;
      continue;
    }
    if (ch == '\n' && ++lines > 1)
      return true;
  }
  return false;
}

static bool is_list_marker(Document *d, TSNode n) {
  for (uint32_t j = 0; j < 5; j++)
    if (is(n, d->ids.list_markers[j]))
      return true;
  return false;
}

static bool resolve_task_owner(Document *d, GfmTaskItem *info, TSNode next, uint32_t from) {
  if (!is(next, d->ids.paragraph))
    return end(info->task) > from;
  if (end(next) <= from)
    return false;
  if (!gfm_blank_between(d, end(info->task), start(next)))
    info->owner = next;
  return true;
}

GfmTaskItem gfm_task_item_in_range(Document *d, TSNode item, uint32_t from, uint32_t to) {
  GfmTaskItem info = {0};
  if (!is(item, d->ids.list_item))
    return info;
  TSTreeCursor c = ts_tree_cursor_new(item);
  if (!ts_tree_cursor_goto_first_child(&c)) {
    ts_tree_cursor_delete(&c);
    return info;
  }
  do {
    TSNode ch = ts_tree_cursor_current_node(&c);
    if (!ts_node_is_named(ch))
      continue;
    if (is(ch, d->ids.task_checked) || is(ch, d->ids.task_unchecked)) {
      info.task = ch;
      break;
    }
    if (!is(ch, d->ids.block_continuation) && !is_list_marker(d, ch))
      break;
  } while (ts_tree_cursor_goto_next_sibling(&c));
  if (ts_node_is_null(info.task) || start(info.task) >= to) {
    ts_tree_cursor_delete(&c);
    return (GfmTaskItem){0};
  }
  bool saw_cont = false;
  while (ts_tree_cursor_goto_next_sibling(&c)) {
    TSNode next = ts_tree_cursor_current_node(&c);
    if (!ts_node_is_named(next))
      continue;
    if (!is(next, d->ids.block_continuation)) {
      if (!resolve_task_owner(d, &info, next, from))
        info = (GfmTaskItem){0};
      break;
    }
    if (saw_cont) {
      info = end(info.task) > from ? (GfmTaskItem){.task = info.task} : (GfmTaskItem){0};
      break;
    }
    saw_cont = true;
    info.cont_start = start(next);
    info.cont_end = end(next);
  }
  ts_tree_cursor_delete(&c);
  return info;
}

GfmTaskItem gfm_task_item(Document *d, TSNode item) {
  return gfm_task_item_in_range(d, item, 0, UINT32_MAX);
}
