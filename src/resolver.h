#ifndef TSMD_RESOLVER_H
#define TSMD_RESOLVER_H
#include "inlines.h"
#include "node.h"
#include "text.h"
#include "tree_sitter/api.h"
#include "../grammar/src/tree_sitter/parser.h"
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
  uint32_t *v, n, cap;
} Words;
typedef struct {
  char **v;
  uint32_t n, cap;
} Labels;
typedef struct {
  char *text;
  const TextSeq *source;
  uint32_t n, cap;
  uint32_t source_end;
  Words starts, ends;
} Leaf;
typedef struct {
  uint32_t start, end;
  cmark_reference_map *map;
} DefSource;
typedef struct {
  Words spans;
  char *urls;
  uint32_t url_len, url_cap;
} LinkTargets;
typedef struct Cache {
  uint64_t key;
  uint32_t used;
  Words items;
  LinkTargets links;
  Labels deps;
  struct Cache *next;
} Cache;
#include "ids.h"
typedef struct Document {
  TextSeq seq;
  uint16_t *input;
  uint32_t len, input_len, input_cap;
  uint16_t *source_flat;
  uint32_t source_flat_cap;
  bool source_flat_valid;
  uint16_t *slice_buf;
  uint32_t slice_cap;
  uint32_t *batch_meta;
  uint32_t batch_count, batch_cap;
  uint16_t *ts_read_buf;
  uint16_t ts_pair[2];
  Words out, spare;
  LinkTargets link_out;
  TSParser *parser;
  const TSLanguage *base_language;
  TSLanguage cm_language;
  TSTree *tree;
  Ids ids;
  bool gfm, frontmatter, cjk, math;
  struct Document *footnote_parent;
  const uint32_t *footnote_origins;
  uint32_t footnote_start;
  bool fm_has_open;
  uint16_t fm_marker;
  uint32_t fm_end_row;
  uint32_t metadata_end;
  Leaf leaf;
  DefSource *sources;
  uint32_t source_count, source_cap;
  bool defs_dirty;
  cmark_reference_map *defs;
  Cache **cache;
  uint32_t cache_count, epoch;
  char *semantic;
  uint32_t semantic_len;
  uint64_t ref_rebuilds;
  uint64_t fm_scans;
  uint64_t defs_visited;
} Document;
enum {
  P = 1,
  H,
  HR,
  CODE,
  BQ,
  LIST,
  LI,
  TASK,
  HBLOCK,
  DEF,
  TABLE,
  EM,
  STRONG,
  DEL,
  CSPAN,
  A,
  IMG,
  HTAG,
  BR,
  FRONTMATTER,
  HEADING_MARK = 32,
  LIST_MARK,
  QUOTE_MARK,
  FENCE_MARK,
  INFO,
  TASK_MARK,
  TABLE_DELIMITER_ROW,
  LINK_TEXT
};
enum { PARAGRAPH, SETEXT, ATX, TABLE_LEAF, STANDALONE_TASK_LEAF };
void reserve(void **p, uint32_t *cap, uint32_t n, size_t size);
void word(Words *v, uint32_t x);
void record(Words *v, uint32_t a, uint32_t b, uint32_t kind, uint32_t extra);
void link_target(LinkTargets *t, uint32_t start, uint32_t end, uint32_t label_start,
                 uint32_t label_end, const char *url, uint32_t url_len);
bool footnote_lazy_continuation(Document *d, uint32_t at);
bool leaf_lazy_definition_line(Document *d, TSNode paragraph);
uint32_t source_column(Document *d, uint32_t at);
uint32_t list_item_indent(Document *d, TSNode item);
uint32_t leaf_definition_padding(Document *d, TSNode paragraph);
typedef struct {
  TSNode task;
  TSNode owner;
  uint32_t cont_start;
  uint32_t cont_end;
} GfmTaskItem;

void leaf_build(Document *d, TSNode node, int kind);
void leaf_build_with_task(Document *d, TSNode node, int kind, GfmTaskItem task);
void leaf_single(Document *d, uint32_t a, uint32_t b);
uint32_t strip_definitions(Leaf *leaf, cmark_reference_map *map, Words *records);
void inline_resolve(Leaf *leaf, int kind, bool gfm, bool cjk, bool math, cmark_reference_map *defs, Words *out,
                    LinkTargets *links, Labels *deps);
void autolinks(Leaf *leaf, uint32_t a, uint32_t b, Words *out, bool cjk);
void highlights(Document *d);
static inline uint16_t text_at(const Document *d, uint32_t pos) {
  return text_seq_at(&d->seq, pos);
}
static inline uint16_t text_raw_at(const Document *d, uint32_t pos) {
  return text_seq_raw_at(&d->seq, pos);
}
static inline uint32_t start(TSNode n) { return ts_node_start_byte(n) / 2; }
static inline uint32_t end(TSNode n) { return ts_node_end_byte(n) / 2; }
static inline bool ws(uint16_t c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; }
static inline bool is(TSNode n, uint16_t id) {
  return !ts_node_is_null(n) && ts_node_symbol(n) == id;
}
#endif
