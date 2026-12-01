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

static uint32_t strip_line_continuation(Document *d, TSNode node, uint32_t *child_idx,
                                        uint32_t line_start, uint32_t line_end) {
  uint32_t at = line_start;
  uint32_t count = ts_node_named_child_count(node);
  while (*child_idx < count) {
    TSNode c = ts_node_named_child(node, *child_idx);
    if (start(c) >= line_end)
      break;
    if (is(c, d->ids.block_continuation) && start(c) <= at && end(c) > at && end(c) <= line_end)
      at = end(c);
    (*child_idx)++;
  }
  return at;
}

static bool line_is_blank(Document *d, uint32_t content_start, uint32_t line_end) {
  uint32_t at = content_start;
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
  uint32_t at = start(code), limit = end(code), child_idx = 0;
  *para_end = limit;
  *resume = 0;
  bool seen_content = false;
  while (at < limit) {
    uint32_t stop = at;
    while (stop < limit && d->text[stop] != '\n' && d->text[stop] != '\r')
      stop++;
    uint32_t next = next_line_start(d, stop, limit);
    uint32_t content = strip_line_continuation(d, code, &child_idx, at, stop);
    if (!line_is_blank(d, content, stop)) {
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
      uint32_t s_content = strip_line_continuation(d, code, &child_idx, scan, s_stop);
      if (!line_is_blank(d, s_content, s_stop)) {
        *resume = s_content;
        break;
      }
      scan = next_line_start(d, s_stop, limit);
    }
    return true;
  }
  return false;
}

static bool ascii_alpha(uint16_t c) {
  return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

static bool ascii_alnum(uint16_t c) {
  return ascii_alpha(c) || (c >= '0' && c <= '9');
}

static char ascii_lower(uint16_t c) {
  return (char)(c >= 'A' && c <= 'Z' ? c + 32 : c);
}

static bool match_tag(const char *name, const char *const *list, size_t count) {
  for (size_t i = 0; i < count; i++)
    if (!strcmp(name, list[i]))
      return true;
  return false;
}

static bool is_html_block_type_7(Document *d, TSNode node) {
  static const char *const type1_tags[] = {"pre", "script", "style", "textarea"};
  static const char *const type6_tags[] = {
      "address",  "article",    "aside",  "base",     "basefont", "blockquote",
      "body",     "caption",    "center", "col",      "colgroup", "dd",
      "details",  "dialog",     "dir",    "div",      "dl",       "dt",
      "fieldset", "figcaption", "figure", "footer",   "form",     "frame",
      "frameset", "h1",         "h2",     "h3",       "h4",       "h5",
      "h6",       "head",       "header", "hr",       "html",     "iframe",
      "legend",   "li",         "link",   "main",     "menu",     "menuitem",
      "nav",      "noframes",   "ol",     "optgroup", "option",   "p",
      "param",    "section",    "source", "summary",  "table",    "tbody",
      "td",       "tfoot",      "th",     "thead",    "title",    "tr",
      "track",    "ul"};
  uint32_t at = start(node), limit = end(node);
  while (at < limit && (d->text[at] == ' ' || d->text[at] == '\t'))
    at++;
  if (at >= limit || d->text[at] != '<')
    return false;
  at++;
  if (at >= limit)
    return false;
  if (d->text[at] == '?')
    return false; // type 3
  if (d->text[at] == '!') {
    at++;
    if (at < limit && d->text[at] == '-' && at + 1 < limit && d->text[at + 1] == '-')
      return false; // type 2
    if (at < limit && ascii_alpha(d->text[at]))
      return false; // type 4
    if (at + 6 < limit && d->text[at] == '[' && d->text[at + 1] == 'C' &&
        d->text[at + 2] == 'D' && d->text[at + 3] == 'A' && d->text[at + 4] == 'T' &&
        d->text[at + 5] == 'A' && d->text[at + 6] == '[')
      return false; // type 5
    return true;
  }
  bool closing = d->text[at] == '/';
  if (closing)
    at++;
  if (at >= limit || !ascii_alpha(d->text[at]))
    return false;
  char name[12];
  size_t len = 0;
  while (at < limit && ascii_alnum(d->text[at])) {
    if (len < sizeof(name) - 1)
      name[len++] = ascii_lower(d->text[at]);
    else
      len = sizeof(name);
    at++;
  }
  if (len >= sizeof(name))
    return true;
  name[len] = 0;
  bool next_valid = at >= limit || d->text[at] == ' ' || d->text[at] == '\t' ||
                    d->text[at] == '\n' || d->text[at] == '\r' || d->text[at] == '>';
  if (!closing && next_valid &&
      match_tag(name, type1_tags, sizeof(type1_tags) / sizeof(type1_tags[0])))
    return false; // type 1
  bool self_closed = !next_valid && at + 1 < limit && d->text[at] == '/' && d->text[at + 1] == '>';
  if ((next_valid || self_closed) &&
      match_tag(name, type6_tags, sizeof(type6_tags) / sizeof(type6_tags[0])))
    return false; // type 6
  return true;
}

static bool list_item_cannot_interrupt(Document *d, TSNode item) {
  TSNode marker = ts_node_named_child(item, 0);
  if (ts_node_is_null(marker))
    return false;
  uint32_t at = end(marker), limit = end(item);
  while (at < limit && (d->text[at] == ' ' || d->text[at] == '\t'))
    at++;
  if (at >= limit || d->text[at] == '\n' || d->text[at] == '\r')
    return true;
  if (!is(marker, d->ids.marker_dot) && !is(marker, d->ids.marker_paren))
    return false;
  uint32_t p = start(marker), value = 0;
  while (p < end(marker) && (d->text[p] == ' ' || d->text[p] == '\t'))
    p++;
  while (p < end(marker) && d->text[p] >= '0' && d->text[p] <= '9') {
    value = value < 2 ? value * 10 + (d->text[p] - '0') : 2;
    p++;
  }
  return value != 1;
}

static bool list_item_plain_continuation(Document *d, TSNode item) {
  if (!list_item_cannot_interrupt(d, item))
    return false;
  uint32_t block_count = 0;
  for (uint32_t i = 1; i < ts_node_named_child_count(item); i++) {
    TSNode c = ts_node_named_child(item, i);
    if (is(c, d->ids.block_continuation))
      continue;
    if (block_count == 0 && (is(c, d->ids.task_checked) || is(c, d->ids.task_unchecked)))
      continue;
    if (!is(c, d->ids.paragraph) || block_count > 0)
      return false;
    block_count++;
  }
  return true;
}

static bool consume_plain_table_list(Document *d, TSNode list, uint32_t *para_end,
                                     uint32_t *resume_item) {
  uint32_t count = ts_node_named_child_count(list);
  uint32_t consumed = 0, last_end = 0;
  TSNode last_item = {0};
  for (uint32_t k = 0; k < count; k++) {
    TSNode item = ts_node_named_child(list, k);
    if (!is(item, d->ids.list_item))
      break;
    if (consumed > 0 && gfm_blank_between(d, last_end, start(item)))
      break;
    if (!list_item_plain_continuation(d, item))
      break;
    last_item = item;
    last_end = block_content_end(d, item);
    consumed++;
  }
  if (!consumed)
    return false;
  if (consumed < count) {
    *para_end = next_line_start(d, last_end, end(last_item));
    *resume_item = consumed;
    return true;
  }
  *para_end = end(list);
  *resume_item = 0;
  return true;
}

static bool can_continue_plain_table(Document *d, TSNode node) {
  return is(node, d->ids.paragraph) || is(node, d->ids.indented_code_block) ||
         (is(node, d->ids.html_block) && is_html_block_type_7(d, node)) ||
         (is(node, d->ids.list) && ts_node_named_child_count(node) > 0 &&
          list_item_plain_continuation(d, ts_node_named_child(node, 0)));
}

PlainTableSpan gfm_plain_table_span(Document *d, TSNode table) {
  PlainTableSpan span = {
      .end_node = table, .end = end(table), .code_resume = 0, .list_resume_item = 0};
  if (d->gfm || !is(table, d->ids.pipe_table))
    return span;
  uint32_t last_end = block_content_end(d, table);
  TSNode next = ts_node_next_named_sibling(table);
  while (!ts_node_is_null(next)) {
    if (!can_continue_plain_table(d, next))
      break;
    if (gfm_blank_between(d, last_end, start(next)))
      break;
    if (is(next, d->ids.indented_code_block)) {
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
    if (is(next, d->ids.list)) {
      uint32_t para_end = 0, resume_item = 0;
      if (!consume_plain_table_list(d, next, &para_end, &resume_item))
        break;
      span.end_node = next;
      span.end = para_end;
      span.list_resume_item = resume_item;
      if (resume_item)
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
                                 uint32_t *resume_out) {
  if (d->gfm || !can_continue_plain_table(d, node))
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
      if (resume_out) {
        bool at_end = ts_node_eq(node, span.end_node);
        if (at_end && is(node, d->ids.indented_code_block))
          *resume_out = span.code_resume;
        else if (at_end && is(node, d->ids.list))
          *resume_out = span.list_resume_item;
        else
          *resume_out = 0;
      }
      return true;
    }
    if (!can_continue_plain_table(d, cur))
      return false;
    next = cur;
    cur = ts_node_prev_named_sibling(cur);
  }
  return false;
}

bool gfm_list_item_consumed(Document *d, TSNode item) {
  if (d->gfm || !is(item, d->ids.list_item))
    return false;
  TSNode parent = ts_node_parent(item);
  uint32_t resume_item = 0;
  if (!is(parent, d->ids.list) || !gfm_consumed_by_plain_table(d, parent, NULL, &resume_item))
    return false;
  if (!resume_item)
    return true;
  return start(item) < start(ts_node_named_child(parent, resume_item));
}
