#ifndef TSMD_GFM_H
#define TSMD_GFM_H
#include "resolver.h"

typedef struct {
  TSNode table;
  TSNode end_node;
  uint32_t end;
  uint32_t code_resume;
} PlainTableSpan;

uint32_t gfm_authored_end(Document *d, uint32_t a, uint32_t limit);
void gfm_split_table_cells(Document *d, TSNode row, Words *out);
void gfm_leaf_table_cell(Document *d, uint32_t a, uint32_t b);
bool gfm_blank_between(Document *d, uint32_t a, uint32_t b);
TSNode gfm_task_marker(Document *d, TSNode item);
TSNode gfm_task_content_paragraph(Document *d, TSNode item, TSNode task);
bool gfm_task_has_content(Document *d, TSNode item, TSNode task);
PlainTableSpan gfm_plain_table_span(Document *d, TSNode table);
bool gfm_consumed_by_plain_table(Document *d, TSNode node, TSNode *owner_table,
                                 uint32_t *code_resume);
#endif
