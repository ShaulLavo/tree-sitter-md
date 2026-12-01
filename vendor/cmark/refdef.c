#include "inlines.h"
#include "utf8.h"

#define MAX_LINK_LABEL_LENGTH 999

static unsigned char ref_peek(const cmark_chunk *input, bufsize_t pos) {
  return pos < input->len ? input->data[pos] : 0;
}

static void ref_skip_spaces(const cmark_chunk *input, bufsize_t *pos) {
  while (*pos < input->len && (input->data[*pos] == ' ' || input->data[*pos] == '\t'))
    (*pos)++;
}

static bool ref_skip_line_end(const cmark_chunk *input, bufsize_t *pos) {
  bool seen = false;
  if (ref_peek(input, *pos) == '\r') {
    (*pos)++;
    seen = true;
  }
  if (ref_peek(input, *pos) == '\n') {
    (*pos)++;
    seen = true;
  }
  return seen || *pos >= input->len;
}

static void ref_spnl(const cmark_chunk *input, bufsize_t *pos) {
  ref_skip_spaces(input, pos);
  if (ref_skip_line_end(input, pos))
    ref_skip_spaces(input, pos);
}

static int ref_label_step(const cmark_chunk *input, bufsize_t *pos, unsigned char c) {
  if (c == '\\') {
    int consumed = cmark_ispunct(ref_peek(input, *pos + 1)) ? 2 : 1;
    *pos += consumed;
    return consumed;
  }
  int32_t scalar;
  int width = cmark_utf8proc_iterate(input->data + *pos, input->len - *pos, &scalar);
  *pos += width > 0 ? width : 1;
  return 1;
}

static int ref_link_label(const cmark_chunk *input, bufsize_t *pos, cmark_chunk *raw_label) {
  bufsize_t startpos = *pos;
  int length = 0;
  unsigned char c;

  if (ref_peek(input, *pos) != '[')
    return 0;
  (*pos)++;

  while ((c = ref_peek(input, *pos)) && c != '[' && c != ']') {
    length += ref_label_step(input, pos, c);
    if (length > MAX_LINK_LABEL_LENGTH) {
      *pos = startpos;
      return 0;
    }
  }

  if (c == ']') {
    *raw_label = cmark_chunk_dup(input, startpos + 1, *pos - (startpos + 1));
    cmark_chunk_trim(raw_label);
    (*pos)++;
    return 1;
  }

  *pos = startpos;
  return 0;
}

static bufsize_t manual_scan_link_url_2(const cmark_chunk *input, bufsize_t offset,
                                        cmark_chunk *output, bool *incomplete) {
  bufsize_t i = offset;
  size_t nb_p = 0;

  while (i < input->len) {
    if (input->data[i] == '\\' && i + 1 < input->len && cmark_ispunct(input->data[i + 1])) {
      i += 2;
    } else if (input->data[i] == '(') {
      ++nb_p;
      ++i;
      if (nb_p > 32)
        return -1;
    } else if (input->data[i] == ')') {
      if (nb_p == 0)
        break;
      --nb_p;
      ++i;
    } else if (cmark_isspace(input->data[i])) {
      if (i == offset)
        return -1;
      break;
    } else {
      ++i;
    }
  }

  if (nb_p != 0) {
    if (incomplete)
      *incomplete = i == input->len;
    return -1;
  }

  output->data = input->data + offset;
  output->len = i - offset;
  return i - offset;
}

bufsize_t cmark_manual_scan_link_url(const cmark_chunk *input, bufsize_t offset,
                                     cmark_chunk *output, bool *incomplete) {
  bufsize_t i = offset;
  if (incomplete)
    *incomplete = false;

  if (i >= input->len || input->data[i] != '<')
    return manual_scan_link_url_2(input, offset, output, incomplete);

  ++i;
  while (i < input->len) {
    if (input->data[i] == '>') {
      ++i;
      break;
    }
    if (input->data[i] == '\\') {
      i += 2;
      continue;
    }
    if (input->data[i] == '\n' || input->data[i] == '<')
      return -1;
    ++i;
  }

  if (i > input->len || input->data[i - 1] != '>') {
    if (incomplete)
      *incomplete = true;
    return -1;
  }

  output->data = input->data + offset + 1;
  output->len = i - 2 - offset;
  return i - offset;
}

static bufsize_t scan_link_title_manual(const cmark_chunk *input, bufsize_t offset) {
  if (offset >= input->len)
    return 0;
  unsigned char open = input->data[offset];
  if (open != '"' && open != '\'' && open != '(')
    return 0;
  unsigned char close = open == '(' ? ')' : open;
  bufsize_t i = offset + 1;
  while (i < input->len) {
    unsigned char c = input->data[i];
    if (c == 0)
      return 0;
    if (c == close)
      return (i + 1) - offset;
    if (open == '(' && c == '(')
      return 0;
    if (c == '\\' && i + 1 < input->len && cmark_ispunct(input->data[i + 1])) {
      i += 2;
      continue;
    }
    i++;
  }
  return 0;
}

bufsize_t cmark_parse_reference_parts(cmark_chunk *input, cmark_chunk *lab,
                                      cmark_chunk *url, cmark_chunk *title,
                                      bufsize_t *title_start) {
  bufsize_t pos = 0;
  bufsize_t matchlen = 0;
  bufsize_t beforetitle;

  if (!ref_link_label(input, &pos, lab) || lab->len == 0)
    return 0;

  if (ref_peek(input, pos) != ':')
    return 0;
  pos++;

  ref_spnl(input, &pos);
  matchlen = cmark_manual_scan_link_url(input, pos, url, NULL);
  if (matchlen <= 0)
    return 0;
  pos += matchlen;

  beforetitle = pos;
  ref_spnl(input, &pos);
  unsigned char lead = ref_peek(input, pos);
  if (title_start && pos > beforetitle && (lead == '\'' || lead == '"' || lead == '('))
    *title_start = pos;
  matchlen = pos == beforetitle ? 0 : scan_link_title_manual(input, pos);
  if (matchlen) {
    *title = cmark_chunk_dup(input, pos, matchlen);
    pos += matchlen;
  } else {
    pos = beforetitle;
    *title = cmark_chunk_literal("");
  }

  ref_skip_spaces(input, &pos);
  if (!ref_skip_line_end(input, &pos) && pos < input->len) {
    if (!matchlen)
      return 0;
    pos = beforetitle;
    ref_skip_spaces(input, &pos);
    if (!ref_skip_line_end(input, &pos) && pos < input->len)
      return 0;
  }
  return pos;
}

bufsize_t cmark_reference_definition_length(cmark_chunk *input, bufsize_t *title_start) {
  cmark_chunk label, url, title;
  *title_start = -1;
  return cmark_parse_reference_parts(input, &label, &url, &title, title_start);
}
