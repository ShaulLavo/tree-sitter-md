// Adapted from github/cmark-gfm extensions/autolink.c. See licenses/cmark-gfm.txt.
#include "autolink.h"
#include "cmark_ctype.h"
#include "resolver.h"
#include "utf8.h"
#include <strings.h>
static int cmark_isalnum(uint8_t c) { return cmark_isalpha(c) || cmark_isdigit(c); }
static int cmark_utf8proc_is_punct(int32_t uc) {
  return (
      (uc < 128 && cmark_ispunct((char)uc)) || uc == 161 || uc == 167 || uc == 171 || uc == 182 ||
      uc == 183 || uc == 187 || uc == 191 || uc == 894 || uc == 903 || (uc >= 1370 && uc <= 1375) ||
      uc == 1417 || uc == 1418 || uc == 1470 || uc == 1472 || uc == 1475 || uc == 1478 ||
      uc == 1523 || uc == 1524 || uc == 1545 || uc == 1546 || uc == 1548 || uc == 1549 ||
      uc == 1563 || uc == 1566 || uc == 1567 || (uc >= 1642 && uc <= 1645) || uc == 1748 ||
      (uc >= 1792 && uc <= 1805) || (uc >= 2039 && uc <= 2041) || (uc >= 2096 && uc <= 2110) ||
      uc == 2142 || uc == 2404 || uc == 2405 || uc == 2416 || uc == 2800 || uc == 3572 ||
      uc == 3663 || uc == 3674 || uc == 3675 || (uc >= 3844 && uc <= 3858) || uc == 3860 ||
      (uc >= 3898 && uc <= 3901) || uc == 3973 || (uc >= 4048 && uc <= 4052) || uc == 4057 ||
      uc == 4058 || (uc >= 4170 && uc <= 4175) || uc == 4347 || (uc >= 4960 && uc <= 4968) ||
      uc == 5120 || uc == 5741 || uc == 5742 || uc == 5787 || uc == 5788 ||
      (uc >= 5867 && uc <= 5869) || uc == 5941 || uc == 5942 || (uc >= 6100 && uc <= 6102) ||
      (uc >= 6104 && uc <= 6106) || (uc >= 6144 && uc <= 6154) || uc == 6468 || uc == 6469 ||
      uc == 6686 || uc == 6687 || (uc >= 6816 && uc <= 6822) || (uc >= 6824 && uc <= 6829) ||
      (uc >= 7002 && uc <= 7008) || (uc >= 7164 && uc <= 7167) || (uc >= 7227 && uc <= 7231) ||
      uc == 7294 || uc == 7295 || (uc >= 7360 && uc <= 7367) || uc == 7379 ||
      (uc >= 8208 && uc <= 8231) || (uc >= 8240 && uc <= 8259) || (uc >= 8261 && uc <= 8273) ||
      (uc >= 8275 && uc <= 8286) || uc == 8317 || uc == 8318 || uc == 8333 || uc == 8334 ||
      (uc >= 8968 && uc <= 8971) || uc == 9001 || uc == 9002 || (uc >= 10088 && uc <= 10101) ||
      uc == 10181 || uc == 10182 || (uc >= 10214 && uc <= 10223) || (uc >= 10627 && uc <= 10648) ||
      (uc >= 10712 && uc <= 10715) || uc == 10748 || uc == 10749 || (uc >= 11513 && uc <= 11516) ||
      uc == 11518 || uc == 11519 || uc == 11632 || (uc >= 11776 && uc <= 11822) ||
      (uc >= 11824 && uc <= 11842) || (uc >= 12289 && uc <= 12291) ||
      (uc >= 12296 && uc <= 12305) || (uc >= 12308 && uc <= 12319) || uc == 12336 || uc == 12349 ||
      uc == 12448 || uc == 12539 || uc == 42238 || uc == 42239 || (uc >= 42509 && uc <= 42511) ||
      uc == 42611 || uc == 42622 || (uc >= 42738 && uc <= 42743) || (uc >= 43124 && uc <= 43127) ||
      uc == 43214 || uc == 43215 || (uc >= 43256 && uc <= 43258) || uc == 43310 || uc == 43311 ||
      uc == 43359 || (uc >= 43457 && uc <= 43469) || uc == 43486 || uc == 43487 ||
      (uc >= 43612 && uc <= 43615) || uc == 43742 || uc == 43743 || uc == 43760 || uc == 43761 ||
      uc == 44011 || uc == 64830 || uc == 64831 || (uc >= 65040 && uc <= 65049) ||
      (uc >= 65072 && uc <= 65106) || (uc >= 65108 && uc <= 65121) || uc == 65123 || uc == 65128 ||
      uc == 65130 || uc == 65131 || (uc >= 65281 && uc <= 65283) || (uc >= 65285 && uc <= 65290) ||
      (uc >= 65292 && uc <= 65295) || uc == 65306 || uc == 65307 || uc == 65311 || uc == 65312 ||
      (uc >= 65339 && uc <= 65341) || uc == 65343 || uc == 65371 || uc == 65373 ||
      (uc >= 65375 && uc <= 65381) || (uc >= 65792 && uc <= 65794) || uc == 66463 || uc == 66512 ||
      uc == 66927 || uc == 67671 || uc == 67871 || uc == 67903 || (uc >= 68176 && uc <= 68184) ||
      uc == 68223 || (uc >= 68336 && uc <= 68342) || (uc >= 68409 && uc <= 68415) ||
      (uc >= 68505 && uc <= 68508) || (uc >= 69703 && uc <= 69709) || uc == 69819 || uc == 69820 ||
      (uc >= 69822 && uc <= 69825) || (uc >= 69952 && uc <= 69955) || uc == 70004 || uc == 70005 ||
      (uc >= 70085 && uc <= 70088) || uc == 70093 || (uc >= 70200 && uc <= 70205) || uc == 70854 ||
      (uc >= 71105 && uc <= 71113) || (uc >= 71233 && uc <= 71235) ||
      (uc >= 74864 && uc <= 74868) || uc == 92782 || uc == 92783 || uc == 92917 ||
      (uc >= 92983 && uc <= 92987) || uc == 92996 || uc == 113823);
}

static int is_valid_hostchar(const uint8_t *link, size_t link_len) {
  int32_t ch;
  int r = cmark_utf8proc_iterate(link, (bufsize_t)link_len, &ch);
  if (r < 0)
    return 0;
  return !cmark_utf8proc_is_space(ch) && !cmark_utf8proc_is_punct(ch);
}

static int sd_autolink_issafe(const uint8_t *link, size_t link_len) {
  static const size_t valid_uris_count = 2;
  static const char *valid_uris[] = {"http://", "https://"};

  size_t i;

  for (i = 0; i < valid_uris_count; ++i) {
    size_t len = strlen(valid_uris[i]);

    if (link_len > len && strncasecmp((char *)link, valid_uris[i], len) == 0 &&
        is_valid_hostchar(link + len, link_len - len))
      return 1;
  }

  return 0;
}

static size_t autolink_entity_end(uint8_t *data, size_t link_end) {
  if (link_end < 2)
    return 0;
  size_t new_end = link_end - 2;
  while (new_end > 0 && cmark_isalpha(data[new_end]))
    new_end--;
  if (new_end < link_end - 2 && data[new_end] == '&')
    return new_end;
  return link_end - 1;
}

static size_t autolink_trim_end(uint8_t *data, size_t link_end, size_t opening,
                                size_t *closing, bool text_fallback) {
  switch (data[link_end - 1]) {
  case ')':
    if (*closing <= opening)
      return link_end;
    (*closing)--;
    return link_end - 1;
  case ']':
  case '?':
  case '!':
  case '.':
  case ',':
  case ':':
  case '*':
  case '_':
  case '~':
  case '\'':
  case '"':
    return link_end - 1;
  case ';':
    return autolink_entity_end(data, link_end);
  case '>':
    return text_fallback ? link_end - 1 : link_end;
  default:
    return link_end;
  }
}

static size_t autolink_delim(uint8_t *data, size_t link_end, bool text_fallback) {
  size_t closing = 0, opening = 0;
  for (size_t i = 0; i < link_end; ++i) {
    const uint8_t c = data[i];
    if (c == '<') {
      link_end = i;
      break;
    }
    if (c == '(')
      opening++;
    if (c == ')')
      closing++;
  }
  /* Count parentheses once; each trim consumes a disjoint suffix. */
  while (link_end > 0) {
    size_t new_end = autolink_trim_end(data, link_end, opening, &closing, text_fallback);
    if (new_end == link_end)
      return link_end;
    link_end = new_end;
  }
  return link_end;
}

static size_t check_domain(const uint8_t *data, size_t size, bool explicit_scheme) {
  size_t i = 0, np = 0, uscore1 = 0, uscore2 = 0;

  /* Decode scalars to retain final-label underscore checks after Unicode. */
  while (i < size) {
    if (data[i] == '\\' && i + 1 < size)
      i++;
    int32_t ch;
    int width = cmark_utf8proc_iterate(data + i, (bufsize_t)(size - i), &ch);
    if (width <= 0)
      break;
    if (ch == '_')
      uscore2++;
    else if (ch == '.') {
      uscore1 = uscore2;
      uscore2 = 0;
      np++;
    } else if (ch != '-' && (cmark_utf8proc_is_space(ch) || cmark_utf8proc_is_punct(ch)))
      break;
    i += width;
  }

  /* Retain cmark-gfm's bounded rejection policy for very long domains:
   * https://github.com/github/cmark-gfm/security/advisories/GHSA-29g3-96g3-jg6c */
  if (np <= 10 && (uscore1 || uscore2))
    return 0;
  return (np || explicit_scheme) ? i : 0;
}

/* The reference fallback needs whitespace, punctuation or a symbol in the UTF-16 unit before the
 * scheme, so a supplementary-plane character there counts as a word character. */
static bool word_before(const uint8_t *data, size_t start) {
  if (!start)
    return false;
  size_t at = start - 1;
  while (at > 0 && start - at < 4 && (data[at] & 0xc0) == 0x80)
    at--;
  int32_t ch;
  if (cmark_utf8proc_iterate(data + at, (bufsize_t)(start - at), &ch) <= 0)
    return false;
  if (ch == 0x2028 || ch == 0x2029 || ch == 0xfeff)
    return false;
  return ch > 0xffff || (!cmark_utf8proc_is_space(ch) && !cmark_utf8proc_is_punctuation_or_symbol(ch));
}

/* Labels are checked on their unescaped text, so a label that is only an escape is empty. */
static bool host_label_ok(const uint8_t *data, size_t size) {
  bool text = false, alnum = false;
  for (size_t i = 0; i < size; i++) {
    if (data[i] == '\\')
      continue;
    if (data[i] == '_')
      return false;
    text = true;
    alnum = alnum || cmark_isalnum(data[i]);
  }
  return !text || alnum;
}

/* The reference fallback reads the ASCII host run, needs a dot, and checks its last two labels. */
static bool fallback_host(const uint8_t *data, size_t size) {
  size_t end = 0, last = 0, previous = 0, dots = 0;
  while (end < size) {
    /* The reference unescapes `\.`, `\-` and `\_` before reading the host. */
    size_t width = data[end] == '\\' && end + 1 < size && data[end + 1] && strchr(".-_", data[end + 1]) ? 2 : 1;
    uint8_t c = data[end + width - 1];
    if (!cmark_isalnum(c) && c != '-' && c != '_' && c != '.')
      break;
    end += width;
    if (c != '.')
      continue;
    previous = last;
    last = end;
    dots++;
  }
  if (!dots)
    return false;
  return host_label_ok(data + last, end - last) && host_label_ok(data + previous, last - 1 - previous);
}

static bool email_protocol(uint8_t *data, size_t at, const char *protocol) {
  size_t n = strlen(protocol);
  if (at < n || strncasecmp((char *)data + at - n, protocol, n))
    return false;
  return at == n || !cmark_isalnum(data[at - n - 1]);
}
static size_t email_end(uint8_t *data, size_t size, size_t at, size_t lower, size_t *begin,
                        bool *has_scheme) {
  size_t a = at, b = at + 1, dots = 0;
  while (a > lower) {
    if (cmark_isalnum(data[a - 1]) || strchr(".+-_", data[a - 1])) {
      a--;
      continue;
    }
    if (data[a - 1] == '\\' && a < size && strchr(".+-_", data[a]) &&
        (a < 2 || data[a - 2] != '\\')) {
      a--;
      continue;
    }
    break;
  }
  if (a == at || (a > 0 && data[a - 1] == '/'))
    return 0;
  bool xmpp = email_protocol(data, a, "xmpp:");
  bool mailto = !xmpp && email_protocol(data, a, "mailto:");
  if (xmpp)
    a -= 5;
  else if (mailto)
    a -= 7;
  while (b < size) {
    uint8_t c = data[b];
    if (c == '/' && xmpp) {
      b++;
      continue;
    }
    if (c == '.' && b + 1 < size && cmark_isalnum(data[b + 1]))
      dots++;
    else if (!cmark_isalnum(c) && c != '-' && c != '_')
      break;
    b++;
  }
  if (!dots || b <= at + 1 || !cmark_isalpha(data[b - 1]))
    return 0;
  *begin = a;
  *has_scheme = xmpp || mailto;
  return b;
}
static size_t cjk_autolink_end(const uint8_t *data, size_t a, size_t b) {
  for (size_t i = a; i < b;) {
    int32_t c = 0; int width = cmark_utf8proc_iterate(data + i, b - i, &c);
    if (width <= 0) break;
    if (c == 0x3002 || c == 0xff0e || c == 0xff0c || c == 0x3001 || c == 0xff1f || c == 0xff01 ||
        c == 0xff1a || c == 0xff1b || c == 0xff08 || c == 0xff09 || c == 0x3010 || c == 0x3011 ||
        c == 0x300c || c == 0x300d || c == 0x300e || c == 0x300f || c == 0x3008 || c == 0x3009 ||
        c == 0x300a || c == 0x300b) return i;
    i += width;
  }
  return b;
}
static size_t url_extent(const uint8_t *data, size_t size, size_t begin, size_t finish, bool cjk) {
  while (finish < size && !cmark_isspace(data[finish]) && data[finish] != '<') {
    if (data[finish] == ']' && finish + 1 < size &&
        (cmark_isspace(data[finish + 1]) || strchr("([", data[finish + 1])))
      break;
    finish++;
  }
  return cjk ? cjk_autolink_end(data, begin, finish) : finish;
}
static size_t www_email_end(const uint8_t *data, size_t size, size_t lower, size_t start,
                            size_t finish) {
  for (size_t j = start; j < finish; j++) {
    if (data[j] == '@') {
      size_t email_begin = j;
      bool has_scheme = false;
      size_t email_finish = email_end((uint8_t *)data, size, j, lower, &email_begin, &has_scheme);
      return (email_finish > 0 && email_begin <= start) ? email_finish : 0;
    }
    if (!cmark_isalnum(data[j]) && !strchr(".+-_", data[j]))
      return 0;
  }
  return 0;
}
static bool autolink_match(const uint8_t *data, size_t size, size_t lower, size_t at,
                           size_t *begin, size_t *end, bool cjk, bool text_fallback,
                           size_t *skip_until) {
  size_t start = at, finish = 0;
  size_t domain = at;
  bool explicit_scheme = false;

  if (at >= size)
    return false;
  if (size - at >= 4 && !strncasecmp((const char *)data + at, "www.", 4) &&
      (!at || cmark_isspace(data[at - 1]) || strchr("*_~([]", data[at - 1]))) {
    finish = at + 4;
  } else if (data[at] == ':' && size - at > 3 && data[at + 1] == '/' && data[at + 2] == '/') {
    while (start > 0 && cmark_isalpha(data[start - 1]))
      start--;
    if (text_fallback && word_before(data, start))
      return false;
    if (!sd_autolink_issafe(data + start, size - start))
      return false;
    finish = at + 3;
    domain = finish;
    explicit_scheme = true;
  } else {
    return false;
  }

  size_t extent = url_extent(data, size, start, finish, cjk);
  finish = start + autolink_delim((uint8_t *)data + start, extent - start, false);
  if (finish <= start)
    return false;
  if (!explicit_scheme) {
    size_t email_finish = www_email_end(data, size, lower, start, finish);
    if (email_finish) {
      if (skip_until && email_finish > *skip_until)
        *skip_until = email_finish;
      return false;
    }
  }
  /* Text fallback validates the authored ASCII host; a trailing dot counts once trimmed. */
  if (text_fallback && explicit_scheme && !fallback_host(data + domain, extent - domain))
    return false;
  if (finish <= domain || !check_domain(data + domain, finish - domain, explicit_scheme))
    return false;
  /* Validate the authored host before text-only terminal punctuation is removed. */
  if (text_fallback && explicit_scheme)
    finish = start + autolink_delim((uint8_t *)data + start, finish - start, true);
  *begin = start;
  *end = finish;
  return true;
}
bool tsmd_gfm_autolink_match(const uint8_t *data, size_t size, size_t at,
                             size_t *begin, size_t *end, bool cjk, size_t *skip_until) {
  /* The inline tokenizer accepts dotless HTTP hosts; text fallback requires a dot. */
  return autolink_match(data, size, 0, at, begin, end, cjk, false, skip_until);
}
static bool truncated_invalid_url(const uint8_t *data, size_t size, size_t source_size,
                                  size_t at, bool cjk) {
  if (data[at] != ':' || size == source_size)
    return false;
  size_t begin, end;
  /* An unterminated candidate can be a host split before an underscore. */
  return !tsmd_gfm_autolink_match(data, source_size, at, &begin, &end, cjk, NULL);
}
/* A host accepted only for its trimmed trailing dot can continue past this text node. */
static bool trailing_dot_host(const uint8_t *data, size_t at, size_t finish) {
  return data[at] == ':' && finish > at + 3 && !memchr(data + at + 3, '.', finish - at - 3);
}
void autolinks(Leaf *l, uint32_t a, uint32_t b, Words *out, bool cjk) {
  uint8_t *data = (uint8_t *)l->text + a;
  size_t size = b - a, consumed = 0, www_skip_until = 0;
  for (size_t i = 0; i < size; i++) {
    size_t begin = i, finish = 0;
    bool has_scheme = false;
    bool implicit_mailto = false;
    if (data[i] == '@') {
      finish = email_end(data, size, i, consumed, &begin, &has_scheme);
      implicit_mailto = !has_scheme;
    } else if (data[i] == ':' || i >= www_skip_until) {
      autolink_match(data, size, consumed, i, &begin, &finish, cjk, true, &www_skip_until);
    }
    if (!finish)
      continue;
    size_t reach = trailing_dot_host(data, i, finish) ? url_extent(data, size, begin, finish, cjk) : finish;
    if (reach == size && truncated_invalid_url(data, size, l->n - a, i, cjk))
      continue;
    if (finish <= begin)
      continue;
    record(out, l->starts.v[a + begin], l->ends.v[a + finish - 1], A, implicit_mailto);
    consumed = finish;
    i = finish - 1;
  }
}
