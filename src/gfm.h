#ifndef TSMD_GFM_H
#define TSMD_GFM_H
#include "resolver.h"

uint32_t gfm_authored_end(Document *d, uint32_t a, uint32_t limit);
void gfm_split_table_cells(Document *d, TSNode row, Words *out);
void gfm_leaf_table_cell(Document *d, uint32_t a, uint32_t b);
bool gfm_blank_between(Document *d, uint32_t a, uint32_t b);
GfmTaskItem gfm_task_item(Document *d, TSNode item);
GfmTaskItem gfm_task_item_in_range(Document *d, TSNode item, uint32_t from, uint32_t to);
#endif
