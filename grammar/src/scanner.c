#include "tree_sitter/parser.h"
#include <assert.h>
#include <string.h>
#include "inlines.h"
#include "utf8.h"

// ASCII classes: tag names and ordered-list digits are ASCII, and this keeps the scanner free of
// libc so it builds for wasm32-unknown-unknown.
static inline bool md_isdigit(int32_t c) { return c >= '0' && c <= '9'; }
static inline bool md_isalpha(int32_t c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
static inline bool md_isalnum(int32_t c) { return md_isalpha(c) || md_isdigit(c); }
static inline int32_t md_tolower(int32_t c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }

// For explanation of the tokens see grammar.js
typedef enum {
    LINE_ENDING,
    SOFT_LINE_ENDING,
    BLOCK_CLOSE,
    BLOCK_CONTINUATION,
    BLOCK_QUOTE_START,
    INDENTED_CHUNK_START,
    ATX_H1_MARKER,
    ATX_H2_MARKER,
    ATX_H3_MARKER,
    ATX_H4_MARKER,
    ATX_H5_MARKER,
    ATX_H6_MARKER,
    SETEXT_H1_UNDERLINE,
    SETEXT_H2_UNDERLINE,
    THEMATIC_BREAK,
    LIST_MARKER_MINUS,
    LIST_MARKER_PLUS,
    LIST_MARKER_STAR,
    LIST_MARKER_PARENTHESIS,
    LIST_MARKER_DOT,
    LIST_MARKER_MINUS_DONT_INTERRUPT,
    LIST_MARKER_PLUS_DONT_INTERRUPT,
    LIST_MARKER_STAR_DONT_INTERRUPT,
    LIST_MARKER_PARENTHESIS_DONT_INTERRUPT,
    LIST_MARKER_DOT_DONT_INTERRUPT,
    FENCED_CODE_BLOCK_START_BACKTICK,
    FENCED_CODE_BLOCK_START_TILDE,
    BLANK_LINE_START,
    FENCED_CODE_BLOCK_END_BACKTICK,
    FENCED_CODE_BLOCK_END_TILDE,
    HTML_BLOCK_1_START,
    HTML_BLOCK_1_END,
    HTML_BLOCK_2_START,
    HTML_BLOCK_3_START,
    HTML_BLOCK_4_START,
    HTML_BLOCK_5_START,
    HTML_BLOCK_6_START,
    HTML_BLOCK_7_START,
    CLOSE_BLOCK,
    NO_INDENTED_CHUNK,
    ERROR,
    TRIGGER_ERROR,
    TOKEN_EOF,
    MINUS_METADATA,
    PLUS_METADATA,
    PIPE_TABLE_START,
    PIPE_TABLE_LINE_ENDING,
    REFERENCE_START,
    REFERENCE_LINE,
    REFERENCE_LAST_LINE,
    STANDALONE_REFERENCE_START,
#ifdef TSMD_MATH
    MATH_FLOW_START,
    MATH_FLOW_END,
#endif
} TokenType;

// Description of a block on the block stack.
//
// LIST_ITEM is a list item with minimal indentation (content begins at indent
// level 2) while LIST_ITEM_MAX_INDENTATION represents a list item with maximal
// indentation without being considered a indented code block.
//
// ANONYMOUS represents any block that whose close is not handled by the
// external s.
typedef enum {
    BLOCK_QUOTE,
    INDENTED_CODE_BLOCK,
    LIST_ITEM,
    LIST_ITEM_1_INDENTATION,
    LIST_ITEM_2_INDENTATION,
    LIST_ITEM_3_INDENTATION,
    LIST_ITEM_4_INDENTATION,
    LIST_ITEM_5_INDENTATION,
    LIST_ITEM_6_INDENTATION,
    LIST_ITEM_7_INDENTATION,
    LIST_ITEM_8_INDENTATION,
    LIST_ITEM_9_INDENTATION,
    LIST_ITEM_10_INDENTATION,
    LIST_ITEM_11_INDENTATION,
    LIST_ITEM_12_INDENTATION,
    LIST_ITEM_13_INDENTATION,
    LIST_ITEM_14_INDENTATION,
    LIST_ITEM_MAX_INDENTATION,
    FENCED_CODE_BLOCK,
#ifdef TSMD_MATH
    MATH_FLOW,
#endif
    ANONYMOUS,
} Block;

// Determines if a character is punctuation as defined by the markdown spec.
static bool is_punctuation(char chr) {
    return (chr >= '!' && chr <= '/') || (chr >= ':' && chr <= '@') ||
           (chr >= '[' && chr <= '`') || (chr >= '{' && chr <= '~');
}

// Returns the indentation level which lines of a list item should have at
// minimum. Should only be called with blocks for which `is_list_item` returns
// true.
static uint8_t list_item_indentation(Block block) {
    return (uint8_t)(block - LIST_ITEM + 2);
}

#define NUM_HTML_TAG_NAMES_RULE_1 4

static const char *const HTML_TAG_NAMES_RULE_1[NUM_HTML_TAG_NAMES_RULE_1] = {
    "pre", "script", "style", "textarea"};

#define NUM_HTML_TAG_NAMES_RULE_7 62

static const char *const HTML_TAG_NAMES_RULE_7[NUM_HTML_TAG_NAMES_RULE_7] = {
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

// For explanation of the tokens see grammar.js
static const bool paragraph_interrupt_symbols[] = {
    false, // LINE_ENDING,
    false, // SOFT_LINE_ENDING,
    false, // BLOCK_CLOSE,
    false, // BLOCK_CONTINUATION,
    true,  // BLOCK_QUOTE_START,
    false, // INDENTED_CHUNK_START,
    true,  // ATX_H1_MARKER,
    true,  // ATX_H2_MARKER,
    true,  // ATX_H3_MARKER,
    true,  // ATX_H4_MARKER,
    true,  // ATX_H5_MARKER,
    true,  // ATX_H6_MARKER,
    true,  // SETEXT_H1_UNDERLINE,
    true,  // SETEXT_H2_UNDERLINE,
    true,  // THEMATIC_BREAK,
    true,  // LIST_MARKER_MINUS,
    true,  // LIST_MARKER_PLUS,
    true,  // LIST_MARKER_STAR,
    true,  // LIST_MARKER_PARENTHESIS,
    true,  // LIST_MARKER_DOT,
    false, // LIST_MARKER_MINUS_DONT_INTERRUPT,
    false, // LIST_MARKER_PLUS_DONT_INTERRUPT,
    false, // LIST_MARKER_STAR_DONT_INTERRUPT,
    false, // LIST_MARKER_PARENTHESIS_DONT_INTERRUPT,
    false, // LIST_MARKER_DOT_DONT_INTERRUPT,
    true,  // FENCED_CODE_BLOCK_START_BACKTICK,
    true,  // FENCED_CODE_BLOCK_START_TILDE,
    true,  // BLANK_LINE_START,
    false, // FENCED_CODE_BLOCK_END_BACKTICK,
    false, // FENCED_CODE_BLOCK_END_TILDE,
    true,  // HTML_BLOCK_1_START,
    false, // HTML_BLOCK_1_END,
    true,  // HTML_BLOCK_2_START,
    true,  // HTML_BLOCK_3_START,
    true,  // HTML_BLOCK_4_START,
    true,  // HTML_BLOCK_5_START,
    true,  // HTML_BLOCK_6_START,
    false, // HTML_BLOCK_7_START,
    false, // CLOSE_BLOCK,
    false, // NO_INDENTED_CHUNK,
    false, // ERROR,
    false, // TRIGGER_ERROR,
    false, // EOF,
    false, // MINUS_METADATA,
    false, // PLUS_METADATA,
    true,  // PIPE_TABLE_START,
    false, // PIPE_TABLE_LINE_ENDING,
    false, // REFERENCE_START,
    false, // REFERENCE_LINE,
    false, // REFERENCE_LAST_LINE,
    false, // STANDALONE_REFERENCE_START,
#ifdef TSMD_MATH
    true,  // MATH_FLOW_START,
    false, // MATH_FLOW_END,
#endif
};

// State bitflags used with `Scanner.state`

// Currently matching (at the beginning of a line)
static const uint8_t STATE_MATCHING = 0x1 << 0;
// Last line break was inside a paragraph
static const uint8_t STATE_WAS_SOFT_LINE_BREAK = 0x1 << 1;
// Block should be closed after next line break
static const uint8_t STATE_AFTER_DEFINITION = 0x1 << 2;
static const uint8_t STATE_LIST_INTERRUPTS_PARAGRAPH = 0x1 << 3;
static const uint8_t STATE_CLOSE_BLOCK = 0x1 << 4;
static const uint8_t STATE_TABLE_REJECTED = 0x1 << 5;

static size_t roundup_32(size_t x) {
    x--;

    x |= x >> 1;
    x |= x >> 2;
    x |= x >> 4;
    x |= x >> 8;
    x |= x >> 16;

    x++;

    return x;
}

typedef struct {
    // A stack of open blocks in the current parse state
    struct {
        size_t size;
        size_t capacity;
        Block *items;
    } open_blocks;

    // Parser state flags
    uint8_t state;
    // Number of blocks that have been matched so far. Only changes during
    // matching and is reset after every line ending
    uint8_t matched;
    // Consumed but "unused" indentation. Sometimes a tab needs to be "split" to
    // be used in multiple tokens.
    uint8_t indentation;
    // The current column. Used to decide how many spaces a tab should equal
    uint8_t column;
    // The delimiter length of the currently open fenced code block
    uint32_t fenced_code_block_delimiter_length;

#ifdef TSMD_MATH
    uint32_t math_flow_width;
#endif
    uint32_t reference_lines;
    bool simulate;
    bool disable_tables;
} Scanner;

// Keep scanner serialization and resolver traversal within the host's fixed bounds.
#define MAX_CONTAINER_DEPTH 200
static bool push_block(Scanner *s, Block b) {
    if (s->open_blocks.size >= MAX_CONTAINER_DEPTH)
        return false;
    if (s->open_blocks.size == s->open_blocks.capacity) {
        s->open_blocks.capacity =
            s->open_blocks.capacity ? s->open_blocks.capacity << 1 : 8;
        void *tmp = realloc(s->open_blocks.items,
                            sizeof(Block) * s->open_blocks.capacity);
        assert(tmp != NULL);
        s->open_blocks.items = tmp;
    }

    s->open_blocks.items[s->open_blocks.size++] = b;
    return true;
}

static inline Block pop_block(Scanner *s) {
    s->state &= ~(STATE_TABLE_REJECTED | STATE_AFTER_DEFINITION);
    return s->open_blocks.items[--s->open_blocks.size];
}

// Write the whole state of a Scanner to a byte buffer
static unsigned serialize(Scanner *s, char *buffer) {
    unsigned size = 0;
#ifdef TSMD_MATH
    memcpy(buffer, &s->math_flow_width, sizeof(s->math_flow_width));
    size += sizeof(s->math_flow_width);
#endif
    memcpy(buffer + size, &s->reference_lines, sizeof(s->reference_lines));
    size += sizeof(s->reference_lines);
    buffer[size++] = (char)s->state;
    buffer[size++] = (char)s->matched;
    buffer[size++] = (char)s->indentation;
    buffer[size++] = (char)s->column;
    memcpy(&buffer[size], &s->fenced_code_block_delimiter_length,
           sizeof(s->fenced_code_block_delimiter_length));
    size += sizeof(s->fenced_code_block_delimiter_length);
    size_t blocks_count = s->open_blocks.size;
    if (blocks_count > 0) {
        memcpy(&buffer[size], s->open_blocks.items,
               blocks_count * sizeof(Block));
        size += blocks_count * sizeof(Block);
    }
    return size;
}

// Read the whole state of a Scanner from a byte buffer
// `serizalize` and `deserialize` should be fully symmetric.
static void deserialize(Scanner *s, const char *buffer, unsigned length) {
    // 1-byte profile control packet (normal serialized scanner state is >= 12 bytes).
    if (length == 1 && (uint8_t)buffer[0] == 0xfe) {
        s->disable_tables = true;
        return;
    }
#ifdef TSMD_MATH
    s->math_flow_width = 0;
#endif
    s->reference_lines = 0;
    s->open_blocks.size = 0;
    s->open_blocks.capacity = 0;
    s->state = 0;
    s->matched = 0;
    s->indentation = 0;
    s->column = 0;
    s->fenced_code_block_delimiter_length = 0;
    if (length > 0) {
        size_t size = 0;
#ifdef TSMD_MATH
        memcpy(&s->math_flow_width, buffer, sizeof(s->math_flow_width));
        size += sizeof(s->math_flow_width);
#endif
        memcpy(&s->reference_lines, buffer + size, sizeof(s->reference_lines));
        size += sizeof(s->reference_lines);
        s->state = (uint8_t)buffer[size++];
        s->matched = (uint8_t)buffer[size++];
        s->indentation = (uint8_t)buffer[size++];
        s->column = (uint8_t)buffer[size++];
        memcpy(&s->fenced_code_block_delimiter_length, &buffer[size],
               sizeof(s->fenced_code_block_delimiter_length));
        size += sizeof(s->fenced_code_block_delimiter_length);
        size_t blocks_size = length - size;
        if (blocks_size > 0) {
            size_t blocks_count = blocks_size / sizeof(Block);

            // ensure open blocks has enough room
            if (s->open_blocks.capacity < blocks_count) {
              size_t capacity = roundup_32(blocks_count);
              void *tmp = realloc(s->open_blocks.items,
                            sizeof(Block) * capacity);
              assert(tmp != NULL);
              s->open_blocks.items = tmp;
              s->open_blocks.capacity = capacity;
            }
            memcpy(s->open_blocks.items, &buffer[size], blocks_size);
            s->open_blocks.size = blocks_count;
        }
    }
}

static void mark_end(Scanner *s, TSLexer *lexer) {
    if (!s->simulate) {
        lexer->mark_end(lexer);
    }
}

// Convenience function to emit the error token. This is done to stop invalid
// parse branches. Specifically:
// 1. When encountering a newline after a line break that ended a paragraph, and
// no new block
//    has been opened.
// 2. When encountering a new block after a soft line break.
// 3. When a `$._trigger_error` token is valid, which is used to stop parse
// branches through
//    normal tree-sitter grammar rules.
//
// See also the `$._soft_line_break` and `$._paragraph_end_newline` tokens in
// grammar.js
static bool error(TSLexer *lexer) {
    lexer->result_symbol = ERROR;
    return true;
}

// Advance the lexer one character
// Also keeps track of the current column, counting tabs as spaces with tab stop
// 4 See https://github.github.com/gfm/#tabs
static size_t advance(Scanner *s, TSLexer *lexer) {
    if (lexer->lookahead == '\n' || lexer->lookahead == '\r')
        s->state &= ~STATE_LIST_INTERRUPTS_PARAGRAPH;
    size_t size = 1;
    if (lexer->lookahead == '\t') {
        size = 4 - s->column;
        s->column = 0;
    } else {
        s->column = (s->column + 1) % 4;
    }
    lexer->advance(lexer, false);
    return size;
}

// Try to match the given block, i.e. consume all tokens that belong to the
// block. These are
// 1. indentation for list items and indented code blocks
// 2. '>' for block quotes
// Returns true if the block is matched and false otherwise
static bool match(Scanner *s, TSLexer *lexer, Block block) {
    switch (block) {
        case INDENTED_CODE_BLOCK:
            while (s->indentation < 4) {
                if (lexer->lookahead == ' ' || lexer->lookahead == '\t') {
                    s->indentation += advance(s, lexer);
                } else {
                    break;
                }
            }
            if (s->indentation >= 4 && lexer->lookahead != '\n' &&
                lexer->lookahead != '\r') {
                s->indentation -= 4;
                return true;
            }
            break;
        case LIST_ITEM:
        case LIST_ITEM_1_INDENTATION:
        case LIST_ITEM_2_INDENTATION:
        case LIST_ITEM_3_INDENTATION:
        case LIST_ITEM_4_INDENTATION:
        case LIST_ITEM_5_INDENTATION:
        case LIST_ITEM_6_INDENTATION:
        case LIST_ITEM_7_INDENTATION:
        case LIST_ITEM_8_INDENTATION:
        case LIST_ITEM_9_INDENTATION:
        case LIST_ITEM_10_INDENTATION:
        case LIST_ITEM_11_INDENTATION:
        case LIST_ITEM_12_INDENTATION:
        case LIST_ITEM_13_INDENTATION:
        case LIST_ITEM_14_INDENTATION:
        case LIST_ITEM_MAX_INDENTATION:
            while (s->indentation < list_item_indentation(block)) {
                if (lexer->lookahead == ' ' || lexer->lookahead == '\t') {
                    s->indentation += advance(s, lexer);
                } else {
                    break;
                }
            }
            if (s->indentation >= list_item_indentation(block)) {
                s->indentation -= list_item_indentation(block);
                return true;
            }
            if (lexer->lookahead == '\n' || lexer->lookahead == '\r') {
                s->indentation = 0;
                return true;
            }
            break;
        case BLOCK_QUOTE:
            while (lexer->lookahead == ' ' || lexer->lookahead == '\t') {
                s->indentation += advance(s, lexer);
            }
            if (lexer->lookahead == '>') {
                advance(s, lexer);
                s->indentation = 0;
                if (lexer->lookahead == ' ' || lexer->lookahead == '\t') {
                    s->indentation += advance(s, lexer) - 1;
                }
                return true;
            }
            break;
        case FENCED_CODE_BLOCK:
#ifdef TSMD_MATH
        case MATH_FLOW:
#endif
        case ANONYMOUS:
            return true;
    }
    return false;
}

static bool scan(Scanner *s, TSLexer *lexer, const bool *valid_symbols);

typedef struct {
    TSLexer lexer;
    const unsigned char *text;
    uint32_t at, length;
} ReferenceLexer;

static void reference_advance(TSLexer *lexer, bool skip) {
    (void)skip;
    ReferenceLexer *r = (ReferenceLexer *)lexer;
    if (r->at < r->length)
        r->at++;
    lexer->lookahead = r->at < r->length ? r->text[r->at] : 0;
}
static void reference_mark(TSLexer *lexer) { (void)lexer; }
static bool reference_eof(const TSLexer *lexer) {
    const ReferenceLexer *r = (const ReferenceLexer *)lexer;
    return r->at == r->length;
}
static bool reference_interrupted(Scanner *s, cmark_strbuf *text, uint32_t begin) {
    ReferenceLexer r = {.text = text->ptr + begin, .length = text->size - begin};
    r.lexer = (TSLexer){.lookahead = r.text[0], .advance = reference_advance,
                       .mark_end = reference_mark, .eof = reference_eof};
    Scanner probe = *s;
    probe.state = 0;
    probe.simulate = true;
    probe.matched = probe.open_blocks.size;
    return scan(&probe, &r.lexer, paragraph_interrupt_symbols);
}

static bool reference_next_line(Scanner *s, TSLexer *lexer) {
    if (lexer->eof(lexer))
        return false;
    if (lexer->lookahead == '\r')
        advance(s, lexer);
    if (lexer->lookahead == '\n')
        advance(s, lexer);
    s->indentation = 0;
    s->column = 0;
    for (uint32_t i = 0; i < s->open_blocks.size; i++)
        if (!match(s, lexer, s->open_blocks.items[i]))
            return false;
    while (lexer->lookahead == ' ' || lexer->lookahead == '\t')
        s->indentation += advance(s, lexer);
    return !lexer->eof(lexer) && lexer->lookahead != '\n' && lexer->lookahead != '\r';
}

static uint32_t reference_length(cmark_strbuf *text, bufsize_t *title_start) {
    cmark_chunk input = {text->ptr, text->size};
    return cmark_reference_definition_length(&input, title_start);
}

static bool title_closed(cmark_strbuf *text, uint32_t *at, int32_t close) {
    while (*at < (uint32_t)text->size) {
        int32_t c = text->ptr[(*at)++];
        if (c == close)
            return true;
        if (c == '\\' && *at < (uint32_t)text->size)
            (*at)++;
    }
    return false;
}

static void reference_character(TSLexer *lexer, cmark_strbuf *text) {
    int32_t c = lexer->lookahead;
    if (!c || (c >= 0xd800 && c <= 0xdfff))
        c = 0xfffd;
    cmark_utf8proc_encode_char(c, text);
}

static uint32_t reference_lines(Scanner *s, TSLexer *lexer, cmark_strbuf *text) {
    uint32_t lines = 1, label = 0, valid = 0, line_start = 0;
    bool escaped = false, closed = false;
    uint32_t title_at = 0;
    int32_t close = 0;
    // Reject ordinary links before scanning the rest of their paragraph.
    while (!lexer->eof(lexer) && label++ <= MAX_LINK_LABEL_LENGTH + 1) {
        int32_t c = lexer->lookahead;
        if (c == '\n' || c == '\r') {
            cmark_strbuf_putc(text, '\n');
            if (lines > 1 && reference_interrupted(s, text, line_start))
                return 0;
            if (!reference_next_line(s, lexer))
                return 0;
            line_start = text->size;
            lines++;
            continue;
        }
        reference_character(lexer, text);
        advance(s, lexer);
        if (c == ']' && !escaped) {
            closed = true;
            break;
        }
        if (c == '[' && label > 1 && !escaped)
            return 0;
        escaped = c == '\\' && !escaped;
    }
    if (!closed || lexer->lookahead != ':')
        return 0;
    for (;;) {
        while (!lexer->eof(lexer) && lexer->lookahead != '\n' && lexer->lookahead != '\r') {
            reference_character(lexer, text);
            advance(s, lexer);
        }
        cmark_strbuf_putc(text, '\n');
        if (lines > 1 && reference_interrupted(s, text, line_start))
            return valid;
        bool pending = close && !title_closed(text, &title_at, close);
        bufsize_t title_start = -1;
        uint32_t length = pending ? 0 : reference_length(text, &title_start);
        if (!close && title_start >= 0) {
            close = text->ptr[title_start] == '(' ? ')' : text->ptr[title_start];
            title_at = title_start + 1;
            pending = !title_closed(text, &title_at, close);
        }
        if (length == (uint32_t)text->size)
            valid = lines;
        if (!pending && length && length < (uint32_t)text->size)
            return valid;
        if (close && !pending)
            return valid;
        if (!reference_next_line(s, lexer))
            return valid;
        if (!pending && valid && lexer->lookahead != '\'' && lexer->lookahead != '"' && lexer->lookahead != '(')
            return valid;
        // A destination can start on the next line; other invalid prefixes cannot recover.
        if (!pending && !valid && lines > 1)
            return 0;
        lines++;
        line_start = text->size;
    }
}

static bool reference_underline(Scanner *s, TSLexer *lexer) {
    int32_t marker = lexer->lookahead;
    if (marker != '=' && marker != '-')
        return false;
    while (lexer->lookahead == marker)
        advance(s, lexer);
    while (lexer->lookahead == ' ' || lexer->lookahead == '\t')
        advance(s, lexer);
    return lexer->eof(lexer) || lexer->lookahead == '\n' || lexer->lookahead == '\r';
}

static bool parse_reference(Scanner *s, TSLexer *lexer) {
    mark_end(s, lexer);
    Scanner saved = *s;
    cmark_strbuf text = CMARK_BUF_INIT(cmark_get_default_mem_allocator());
    uint32_t lines = reference_lines(s, lexer, &text);
    cmark_strbuf_free(&text);
    bool standalone = lines && reference_underline(s, lexer);
    *s = saved;
    s->reference_lines = lines;
    lexer->result_symbol = standalone ? STANDALONE_REFERENCE_START : REFERENCE_START;
    return lines > 0;
}

typedef enum {
    TABLE_CELL_START,
    TABLE_CELL_COLON,
    TABLE_CELL_DASHES,
    TABLE_CELL_END,
    TABLE_CELL_INVALID,
} TableDelimiterState;

static TableDelimiterState table_delimiter_step(TableDelimiterState state, int32_t c) {
    if (state == TABLE_CELL_INVALID) return state;
    if (c == '|') return state >= TABLE_CELL_DASHES ? TABLE_CELL_START : TABLE_CELL_INVALID;
    if (c == ' ' || c == '\t') {
        if (state == TABLE_CELL_DASHES) return TABLE_CELL_END;
        if (state == TABLE_CELL_COLON) return TABLE_CELL_INVALID;
        return state;
    }
    if (c == ':') {
        if (state == TABLE_CELL_START) return TABLE_CELL_COLON;
        if (state == TABLE_CELL_DASHES) return TABLE_CELL_END;
        return TABLE_CELL_INVALID;
    }
    if (c == '-' && state < TABLE_CELL_END) return TABLE_CELL_DASHES;
    return TABLE_CELL_INVALID;
}

static void reject_table_delimiter_tail(Scanner *s, TSLexer *lexer, TableDelimiterState state) {
    bool pipe = false;
    while (lexer->lookahead != '\r' && lexer->lookahead != '\n' && !lexer->eof(lexer)) {
        pipe |= lexer->lookahead == '|';
        state = table_delimiter_step(state, lexer->lookahead);
        advance(s, lexer);
    }
    if (pipe && (state == TABLE_CELL_START || state == TABLE_CELL_DASHES || state == TABLE_CELL_END))
        s->state |= STATE_TABLE_REJECTED;
}

static bool parse_pipe_table(Scanner *s, TSLexer *lexer, bool header_prefix);

#ifdef TSMD_MATH
static bool parse_math_flow(Scanner *s, TSLexer *lexer, const bool *valid_symbols) {
    if (s->indentation >= 4) return false;
    uint32_t width = 0;
    while (lexer->lookahead == '$') { advance(s, lexer); width++; }
    mark_end(s, lexer);
    if (valid_symbols[MATH_FLOW_END] && width >= s->math_flow_width) {
        while (lexer->lookahead == ' ' || lexer->lookahead == '\t') advance(s, lexer);
        if (lexer->lookahead != '\n' && lexer->lookahead != '\r' && !lexer->eof(lexer)) return false;
        mark_end(s, lexer);
        s->math_flow_width = 0;
        lexer->result_symbol = MATH_FLOW_END;
        return true;
    }
    if (!valid_symbols[MATH_FLOW_START] || width < 2) return false;
    while (lexer->lookahead != '\n' && lexer->lookahead != '\r' && !lexer->eof(lexer)) {
        if (lexer->lookahead == '$') return false;
        advance(s, lexer);
    }
    if (!s->simulate && !push_block(s, MATH_FLOW)) return false;
    s->math_flow_width = width;
    s->indentation = 0;
    lexer->result_symbol = MATH_FLOW_START;
    return true;
}
#endif

static bool parse_fenced_code_block(Scanner *s, const char delimiter,
                                    TSLexer *lexer, const bool *valid_symbols) {
    // Keep a zero-width table start until a real fence delimiter is known.
    mark_end(s, lexer);
    uint32_t level = 0;
    while (lexer->lookahead == delimiter) {
        advance(s, lexer);
        level++;
    }
    if (!s->disable_tables && level < 3 && valid_symbols[PIPE_TABLE_START])
        return parse_pipe_table(s, lexer, true);
    mark_end(s, lexer);
    // If this is able to close a fenced code block then that is the only valid
    // interpretation. It can only close a fenced code block if the number of
    // backticks is at least the number of backticks of the opening delimiter.
    // Also it cannot be indented more than 3 spaces.
    if ((delimiter == '`' ? valid_symbols[FENCED_CODE_BLOCK_END_BACKTICK]
                          : valid_symbols[FENCED_CODE_BLOCK_END_TILDE]) &&
        s->indentation < 4 && level >= s->fenced_code_block_delimiter_length) {
        while (lexer->lookahead == ' ' || lexer->lookahead == '\t') {
            advance(s, lexer);
        }
        const bool is_eof = lexer->eof(lexer);
        if (is_eof) {
            // A closing fence may end the input without a line ending. Nothing
            // follows to consume the trailing whitespace, so it joins the token.
            mark_end(s, lexer);
        }
        if (lexer->lookahead == '\n' || lexer->lookahead == '\r' || is_eof) {
            s->fenced_code_block_delimiter_length = 0;
            lexer->result_symbol = delimiter == '`'
                                       ? FENCED_CODE_BLOCK_END_BACKTICK
                                       : FENCED_CODE_BLOCK_END_TILDE;
            return true;
        }
    }
    // If this could be the start of a fenced code block, check if the info
    // string contains any backticks.
    if ((delimiter == '`' ? valid_symbols[FENCED_CODE_BLOCK_START_BACKTICK]
                          : valid_symbols[FENCED_CODE_BLOCK_START_TILDE]) &&
        level >= 3) {
        bool info_string_has_backtick = false;
        if (delimiter == '`') {
            while (lexer->lookahead != '\n' && lexer->lookahead != '\r' &&
                   !lexer->eof(lexer)) {
                if (lexer->lookahead == '`') {
                    info_string_has_backtick = true;
                    break;
                }
                advance(s, lexer);
            }
        }
        // If it does not then choose to interpret this as the start of a fenced
        // code block.
        if (!info_string_has_backtick) {
            lexer->result_symbol = delimiter == '`'
                                       ? FENCED_CODE_BLOCK_START_BACKTICK
                                       : FENCED_CODE_BLOCK_START_TILDE;
            if (!s->simulate)
                if (!push_block(s, FENCED_CODE_BLOCK))
                    return false;
            // Remember the length of the delimiter for later, since we need it
            // to decide whether a sequence of backticks can close the block.
            s->fenced_code_block_delimiter_length = level;
            s->indentation = 0;
            return true;
        }
    }
    return false;
}

static bool empty_list_marker_allowed(const Scanner *s) {
    if (!(s->state & STATE_LIST_INTERRUPTS_PARAGRAPH) || !s->open_blocks.size)
        return true;
    Block parent = s->open_blocks.items[s->open_blocks.size - 1];
    return parent < LIST_ITEM || parent > LIST_ITEM_MAX_INDENTATION;
}

static bool parse_star(Scanner *s, TSLexer *lexer, const bool *valid_symbols) {
    // Nothing to emit here; bail before scanning the (possibly long) run of
    // `*`, which would otherwise be O(n^2) across a paragraph.
    if (!valid_symbols[THEMATIC_BREAK] && !valid_symbols[LIST_MARKER_STAR] &&
        !valid_symbols[LIST_MARKER_STAR_DONT_INTERRUPT]) {
        return false;
    }
    advance(s, lexer);
    mark_end(s, lexer);
    // Otherwise count the number of stars permitting whitespaces between them.
    size_t star_count = 1;
    // Also remember how many stars there are before the first whitespace...
    // ...and how many spaces follow the first star.
    uint8_t extra_indentation = 0;
    for (;;) {
        if (lexer->lookahead == '*') {
            if (star_count == 1 && extra_indentation >= 1 &&
                valid_symbols[LIST_MARKER_STAR]) {
                // If we get to this point then the token has to be at least
                // this long. We need to call `mark_end` here in case we decide
                // later that this is a list item.
                mark_end(s, lexer);
            }
            star_count++;
            advance(s, lexer);
        } else if (lexer->lookahead == ' ' || lexer->lookahead == '\t') {
            if (star_count == 1) {
                extra_indentation += advance(s, lexer);
            } else {
                advance(s, lexer);
            }
        } else {
            break;
        }
    }
    bool line_end = lexer->lookahead == '\n' || lexer->lookahead == '\r' || lexer->eof(lexer);
    bool dont_interrupt = false;
    if (star_count == 1 && line_end) {
        extra_indentation = empty_list_marker_allowed(s) ? 1 : 0;
        // line is empty so don't interrupt paragraphs if this is a list marker
        dont_interrupt = s->matched == s->open_blocks.size;
    }
    // If there were at least 3 stars then this could be a thematic break
    bool thematic_break = star_count >= 3 && line_end;
    // If there was a star and at least one space after that star then this
    // could be a list marker.
    bool list_marker_star = star_count >= 1 && extra_indentation >= 1;
    if (valid_symbols[THEMATIC_BREAK] && thematic_break && s->indentation < 4) {
        // If a thematic break is valid then it takes precedence
        lexer->result_symbol = THEMATIC_BREAK;
        mark_end(s, lexer);
        s->indentation = 0;
        return true;
    }
    if ((dont_interrupt ? valid_symbols[LIST_MARKER_STAR_DONT_INTERRUPT]
                        : valid_symbols[LIST_MARKER_STAR]) &&
        list_marker_star) {
        // List markers take precedence over emphasis markers
        // If star_count > 1 then we already called mark_end at the right point.
        // Otherwise the token should go until this point.
        if (star_count == 1) {
            mark_end(s, lexer);
        }
        // Not counting one space...
        extra_indentation--;
        // ... check if the list item begins with an indented code block
        if (extra_indentation <= 3) {
            // If not then calculate the indentation level of the list item
            // content as indentation of list marker + indentation after list
            // marker - 1
            extra_indentation += s->indentation;
            s->indentation = 0;
        } else {
            // Otherwise the indentation level is just the indentation of the
            // list marker. We keep the indentation after the list marker for
            // later blocks.
            uint8_t temp = s->indentation;
            s->indentation = extra_indentation;
            extra_indentation = temp;
        }
        if (!s->simulate)
            if (!push_block(s, (Block)(LIST_ITEM + extra_indentation)))
                return false;
        lexer->result_symbol =
            dont_interrupt ? LIST_MARKER_STAR_DONT_INTERRUPT : LIST_MARKER_STAR;
        return true;
    }
    return false;
}

static bool parse_thematic_break_underscore(Scanner *s, TSLexer *lexer,
                                            const bool *valid_symbols) {
    // Same as above for a run of `_` (only THEMATIC_BREAK is emittable here).
    if (!valid_symbols[THEMATIC_BREAK]) {
        return false;
    }
    advance(s, lexer);
    mark_end(s, lexer);
    size_t underscore_count = 1;
    for (;;) {
        if (lexer->lookahead == '_') {
            underscore_count++;
            advance(s, lexer);
        } else if (lexer->lookahead == ' ' || lexer->lookahead == '\t') {
            advance(s, lexer);
        } else {
            break;
        }
    }
    bool line_end = lexer->lookahead == '\n' || lexer->lookahead == '\r' || lexer->eof(lexer);
    if (underscore_count >= 3 && line_end && valid_symbols[THEMATIC_BREAK]) {
        lexer->result_symbol = THEMATIC_BREAK;
        mark_end(s, lexer);
        s->indentation = 0;
        return true;
    }
    return false;
}

static bool parse_block_quote(Scanner *s, TSLexer *lexer,
                              const bool *valid_symbols) {
    if (valid_symbols[BLOCK_QUOTE_START]) {
        advance(s, lexer);
        s->indentation = 0;
        if (lexer->lookahead == ' ' || lexer->lookahead == '\t') {
            s->indentation += advance(s, lexer) - 1;
        }
        lexer->result_symbol = BLOCK_QUOTE_START;
        if (!s->simulate)
            if (!push_block(s, BLOCK_QUOTE))
                return false;
        return true;
    }
    return false;
}

static bool parse_atx_heading(Scanner *s, TSLexer *lexer,
                              const bool *valid_symbols) {
    if (valid_symbols[ATX_H1_MARKER] && s->indentation <= 3) {
        mark_end(s, lexer);
        uint16_t level = 0;
        while (lexer->lookahead == '#' && level <= 6) {
            advance(s, lexer);
            level++;
        }
        if (level <= 6 &&
            (lexer->lookahead == ' ' || lexer->lookahead == '\t' ||
             lexer->lookahead == '\n' || lexer->lookahead == '\r' || lexer->eof(lexer))) {
            lexer->result_symbol = ATX_H1_MARKER + (level - 1);
            s->indentation = 0;
            mark_end(s, lexer);
            return true;
        }
    }
    return false;
}

static bool parse_setext_underline(Scanner *s, TSLexer *lexer,
                                   const bool *valid_symbols) {
    if (valid_symbols[SETEXT_H1_UNDERLINE] &&
        s->matched == s->open_blocks.size) {
        mark_end(s, lexer);
        while (lexer->lookahead == '=') {
            advance(s, lexer);
        }
        while (lexer->lookahead == ' ' || lexer->lookahead == '\t') {
            advance(s, lexer);
        }
        if (lexer->lookahead == '\n' || lexer->lookahead == '\r' || lexer->eof(lexer)) {
            lexer->result_symbol = SETEXT_H1_UNDERLINE;
            mark_end(s, lexer);
            return true;
        }
    }
    return false;
}

static bool parse_plus(Scanner *s, TSLexer *lexer, const bool *valid_symbols) {
    if (s->indentation <= 3 &&
        (valid_symbols[LIST_MARKER_PLUS] ||
         valid_symbols[LIST_MARKER_PLUS_DONT_INTERRUPT] ||
         valid_symbols[PLUS_METADATA])) {
        advance(s, lexer);
        if (valid_symbols[PLUS_METADATA] && lexer->lookahead == '+') {
            advance(s, lexer);
            if (lexer->lookahead != '+') {
                return false;
            }
            advance(s, lexer);
            while (lexer->lookahead == ' ' || lexer->lookahead == '\t') {
                advance(s, lexer);
            }
            if (lexer->lookahead != '\n' && lexer->lookahead != '\r') {
                return false;
            }
            for (;;) {
                // advance over newline
                if (lexer->lookahead == '\r') {
                    advance(s, lexer);
                    if (lexer->lookahead == '\n') {
                        advance(s, lexer);
                    }
                } else {
                    advance(s, lexer);
                }
                // check for pluses
                size_t plus_count = 0;
                while (lexer->lookahead == '+') {
                    plus_count++;
                    advance(s, lexer);
                }
                if (plus_count == 3) {
                    // if exactly 3 check if next symbol (after eventual
                    // whitespace) is newline
                    while (lexer->lookahead == ' ' ||
                           lexer->lookahead == '\t') {
                        advance(s, lexer);
                    }
                    if (lexer->lookahead == '\r' || lexer->lookahead == '\n') {
                        // if so also consume newline
                        if (lexer->lookahead == '\r') {
                            advance(s, lexer);
                            if (lexer->lookahead == '\n') {
                                advance(s, lexer);
                            }
                        } else {
                            advance(s, lexer);
                        }
                        mark_end(s, lexer);
                        lexer->result_symbol = PLUS_METADATA;
                        return true;
                    }
                }
                // otherwise consume rest of line
                while (lexer->lookahead != '\n' && lexer->lookahead != '\r' &&
                       !lexer->eof(lexer)) {
                    advance(s, lexer);
                }
                // if end of file is reached, then this is not metadata
                if (lexer->eof(lexer)) {
                    break;
                }
            }
        } else {
            uint8_t extra_indentation = 0;
            while (lexer->lookahead == ' ' || lexer->lookahead == '\t') {
                extra_indentation += advance(s, lexer);
            }
            bool dont_interrupt = false;
            if (lexer->lookahead == '\r' || lexer->lookahead == '\n' || lexer->eof(lexer)) {
                extra_indentation = empty_list_marker_allowed(s) ? 1 : 0;
                dont_interrupt = true;
            }
            dont_interrupt =
                dont_interrupt && s->matched == s->open_blocks.size;
            if (extra_indentation >= 1 &&
                (dont_interrupt ? valid_symbols[LIST_MARKER_PLUS_DONT_INTERRUPT]
                                : valid_symbols[LIST_MARKER_PLUS])) {
                lexer->result_symbol = dont_interrupt
                                           ? LIST_MARKER_PLUS_DONT_INTERRUPT
                                           : LIST_MARKER_PLUS;
                extra_indentation--;
                if (extra_indentation <= 3) {
                    extra_indentation += s->indentation;
                    s->indentation = 0;
                } else {
                    uint8_t temp = s->indentation;
                    s->indentation = extra_indentation;
                    extra_indentation = temp;
                }
                if (!s->simulate)
                    if (!push_block(s, (Block)(LIST_ITEM + extra_indentation)))
                        return false;
                return true;
            }
        }
    }
    return false;
}

static bool parse_ordered_list_marker(Scanner *s, TSLexer *lexer,
                                      const bool *valid_symbols) {
    if (s->indentation <= 3 &&
        (valid_symbols[LIST_MARKER_PARENTHESIS] ||
         valid_symbols[LIST_MARKER_DOT] ||
         valid_symbols[LIST_MARKER_PARENTHESIS_DONT_INTERRUPT] ||
         valid_symbols[LIST_MARKER_DOT_DONT_INTERRUPT])) {
        size_t digits = 1;
        bool dont_interrupt = lexer->lookahead != '1';
        advance(s, lexer);
        while (md_isdigit(lexer->lookahead)) {
            dont_interrupt = true;
            digits++;
            advance(s, lexer);
        }
        if (digits >= 1 && digits <= 9) {
            bool dot = false;
            bool parenthesis = false;
            if (lexer->lookahead == '.') {
                advance(s, lexer);
                dot = true;
            } else if (lexer->lookahead == ')') {
                advance(s, lexer);
                parenthesis = true;
            }
            if (dot || parenthesis) {
                uint8_t extra_indentation = 0;
                while (lexer->lookahead == ' ' || lexer->lookahead == '\t') {
                    extra_indentation += advance(s, lexer);
                }
                bool line_end =
                    lexer->lookahead == '\n' || lexer->lookahead == '\r' || lexer->eof(lexer);
                if (line_end) {
                    extra_indentation = empty_list_marker_allowed(s) ? 1 : 0;
                    dont_interrupt = true;
                }
                dont_interrupt =
                    dont_interrupt && s->matched == s->open_blocks.size;
                if (extra_indentation >= 1 &&
                    (dot ? (dont_interrupt
                                ? valid_symbols[LIST_MARKER_DOT_DONT_INTERRUPT]
                                : valid_symbols[LIST_MARKER_DOT])
                         : (dont_interrupt
                                ? valid_symbols
                                      [LIST_MARKER_PARENTHESIS_DONT_INTERRUPT]
                                : valid_symbols[LIST_MARKER_PARENTHESIS]))) {
                    lexer->result_symbol =
                        dot ? LIST_MARKER_DOT : LIST_MARKER_PARENTHESIS;
                    extra_indentation--;
                    if (extra_indentation <= 3) {
                        extra_indentation += s->indentation;
                        s->indentation = 0;
                    } else {
                        uint8_t temp = s->indentation;
                        s->indentation = extra_indentation;
                        extra_indentation = temp;
                    }
                    if (!s->simulate &&
                        !push_block(s, (Block)(LIST_ITEM + extra_indentation + digits)))
                        return false;
                    return true;
                }
            }
        }
    }
    return false;
}

static bool parse_minus(Scanner *s, TSLexer *lexer, const bool *valid_symbols) {
    if (s->indentation <= 3 &&
        (valid_symbols[LIST_MARKER_MINUS] ||
         valid_symbols[LIST_MARKER_MINUS_DONT_INTERRUPT] ||
         valid_symbols[SETEXT_H2_UNDERLINE] || valid_symbols[THEMATIC_BREAK] ||
         valid_symbols[MINUS_METADATA])) {
        mark_end(s, lexer);
        bool whitespace_after_minus = false;
        bool minus_after_whitespace = false;
        size_t minus_count = 0;
        uint8_t extra_indentation = 0;

        for (;;) {
            if (lexer->lookahead == '-') {
                if (minus_count == 1 && extra_indentation >= 1) {
                    mark_end(s, lexer);
                }
                minus_count++;
                advance(s, lexer);
                minus_after_whitespace = whitespace_after_minus;
            } else if (lexer->lookahead == ' ' || lexer->lookahead == '\t') {
                if (minus_count == 1) {
                    extra_indentation += advance(s, lexer);
                } else {
                    advance(s, lexer);
                }
                whitespace_after_minus = true;
            } else {
                break;
            }
        }
        bool line_end = lexer->lookahead == '\n' || lexer->lookahead == '\r' || lexer->eof(lexer);
        bool dont_interrupt = false;
        if (minus_count == 1 && line_end) {
            extra_indentation = empty_list_marker_allowed(s) ? 1 : 0;
            dont_interrupt = true;
        }
        dont_interrupt = dont_interrupt && s->matched == s->open_blocks.size;
        bool thematic_break = minus_count >= 3 && line_end;
        bool underline =
            minus_count >= 1 && !minus_after_whitespace && line_end &&
            s->matched ==
                s->open_blocks
                    .size; // setext heading can not break lazy continuation
        bool list_marker_minus = minus_count >= 1 && extra_indentation >= 1;
        bool success = false;
        if (valid_symbols[SETEXT_H2_UNDERLINE] && underline) {
            lexer->result_symbol = SETEXT_H2_UNDERLINE;
            mark_end(s, lexer);
            s->indentation = 0;
            success = true;
        } else if (valid_symbols[THEMATIC_BREAK] &&
                   thematic_break) { // underline is false if list_marker_minus
                                     // is true
            lexer->result_symbol = THEMATIC_BREAK;
            mark_end(s, lexer);
            s->indentation = 0;
            success = true;
        } else if ((dont_interrupt
                        ? valid_symbols[LIST_MARKER_MINUS_DONT_INTERRUPT]
                        : valid_symbols[LIST_MARKER_MINUS]) &&
                   list_marker_minus) {
            if (minus_count == 1) {
                mark_end(s, lexer);
            }
            extra_indentation--;
            if (extra_indentation <= 3) {
                extra_indentation += s->indentation;
                s->indentation = 0;
            } else {
                uint8_t temp = s->indentation;
                s->indentation = extra_indentation;
                extra_indentation = temp;
            }
            if (!s->simulate)
                if (!push_block(s, (Block)(LIST_ITEM + extra_indentation)))
                    return false;
            lexer->result_symbol = dont_interrupt
                                       ? LIST_MARKER_MINUS_DONT_INTERRUPT
                                       : LIST_MARKER_MINUS;
            return true;
        }
        if (minus_count == 3 && (!minus_after_whitespace) && line_end &&
            valid_symbols[MINUS_METADATA]) {
            for (;;) {
                // advance over newline
                if (lexer->lookahead == '\r') {
                    advance(s, lexer);
                    if (lexer->lookahead == '\n') {
                        advance(s, lexer);
                    }
                } else {
                    advance(s, lexer);
                }
                // check for minuses
                minus_count = 0;
                while (lexer->lookahead == '-') {
                    minus_count++;
                    advance(s, lexer);
                }
                if (minus_count == 3) {
                    // if exactly 3 check if next symbol (after eventual
                    // whitespace) is newline
                    while (lexer->lookahead == ' ' ||
                           lexer->lookahead == '\t') {
                        advance(s, lexer);
                    }
                    if (lexer->lookahead == '\r' || lexer->lookahead == '\n') {
                        // if so also consume newline
                        if (lexer->lookahead == '\r') {
                            advance(s, lexer);
                            if (lexer->lookahead == '\n') {
                                advance(s, lexer);
                            }
                        } else {
                            advance(s, lexer);
                        }
                        mark_end(s, lexer);
                        lexer->result_symbol = MINUS_METADATA;
                        return true;
                    }
                }
                // otherwise consume rest of line
                while (lexer->lookahead != '\n' && lexer->lookahead != '\r' &&
                       !lexer->eof(lexer)) {
                    advance(s, lexer);
                }
                // if end of file is reached, then this is not metadata
                if (lexer->eof(lexer)) {
                    break;
                }
            }
        }
        if (success) {
            return true;
        }
        if (!s->disable_tables && s->simulate && s->matched == s->open_blocks.size &&
            valid_symbols[PIPE_TABLE_START] && !minus_after_whitespace)
            reject_table_delimiter_tail(s, lexer, whitespace_after_minus ? TABLE_CELL_END : TABLE_CELL_DASHES);
    }
    return false;
}

static bool parse_html_block(Scanner *s, TSLexer *lexer,
                             const bool *valid_symbols) {
    if (!(valid_symbols[HTML_BLOCK_1_START] ||
          valid_symbols[HTML_BLOCK_1_END] ||
          valid_symbols[HTML_BLOCK_2_START] ||
          valid_symbols[HTML_BLOCK_3_START] ||
          valid_symbols[HTML_BLOCK_4_START] ||
          valid_symbols[HTML_BLOCK_5_START] ||
          valid_symbols[HTML_BLOCK_6_START] ||
          valid_symbols[HTML_BLOCK_7_START])) {
        return false;
    }
    advance(s, lexer);
    if (lexer->lookahead == '?' && valid_symbols[HTML_BLOCK_3_START]) {
        advance(s, lexer);
        lexer->result_symbol = HTML_BLOCK_3_START;
        if (!s->simulate)
            if (!push_block(s, ANONYMOUS))
                return false;
        return true;
    }
    if (lexer->lookahead == '!') {
        // could be block 2
        advance(s, lexer);
        if (lexer->lookahead == '-') {
            // Block 2 ends at the first `-->`, which may overlap the opening
            // `<!--` as in `<!-->` and `<!--->`. For those, end the token
            // after `<!` so that the closing `-->` is left for the block.
            mark_end(s, lexer);
            uint8_t column = s->column;
            advance(s, lexer);
            if (lexer->lookahead != '-' || !valid_symbols[HTML_BLOCK_2_START]) {
                return false;
            }
            advance(s, lexer);
            if (lexer->lookahead == '>' || lexer->lookahead == '-') {
                s->column = column;
            } else {
                mark_end(s, lexer);
            }
            lexer->result_symbol = HTML_BLOCK_2_START;
            if (!s->simulate)
                if (!push_block(s, ANONYMOUS))
                    return false;
            return true;
        } else if ('A' <= lexer->lookahead && lexer->lookahead <= 'Z' &&
                   valid_symbols[HTML_BLOCK_4_START]) {
            advance(s, lexer);
            lexer->result_symbol = HTML_BLOCK_4_START;
            if (!s->simulate)
                if (!push_block(s, ANONYMOUS))
                    return false;
            return true;
        } else if (lexer->lookahead == '[') {
            advance(s, lexer);
            if (lexer->lookahead == 'C') {
                advance(s, lexer);
                if (lexer->lookahead == 'D') {
                    advance(s, lexer);
                    if (lexer->lookahead == 'A') {
                        advance(s, lexer);
                        if (lexer->lookahead == 'T') {
                            advance(s, lexer);
                            if (lexer->lookahead == 'A') {
                                advance(s, lexer);
                                if (lexer->lookahead == '[' &&
                                    valid_symbols[HTML_BLOCK_5_START]) {
                                    advance(s, lexer);
                                    lexer->result_symbol = HTML_BLOCK_5_START;
                                    if (!s->simulate)
                                        if (!push_block(s, ANONYMOUS))
                                            return false;
                                    return true;
                                }
                            }
                        }
                    }
                }
            }
        }
    }
    bool starting_slash = lexer->lookahead == '/';
    if (starting_slash) {
        advance(s, lexer);
    }
    char name[11];
    size_t name_length = 0;
    while (md_isalpha(lexer->lookahead)) {
        if (name_length < 10) {
            name[name_length++] = (char)md_tolower(lexer->lookahead);
        } else {
            name_length = 12;
        }
        advance(s, lexer);
    }
    if (name_length == 0) {
        return false;
    }
    bool tag_closed = false;
    if (name_length < 11) {
        name[name_length] = 0;
        bool next_symbol_valid =
            lexer->lookahead == ' ' || lexer->lookahead == '\t' ||
            lexer->lookahead == '\n' || lexer->lookahead == '\r' ||
            lexer->lookahead == '>';
        if (next_symbol_valid) {
            // try block 1 names
            for (size_t i = 0; i < NUM_HTML_TAG_NAMES_RULE_1; i++) {
                if (strcmp(name, HTML_TAG_NAMES_RULE_1[i]) == 0) {
                    if (starting_slash) {
                        if (valid_symbols[HTML_BLOCK_1_END]) {
                            lexer->result_symbol = HTML_BLOCK_1_END;
                            return true;
                        }
                    } else if (valid_symbols[HTML_BLOCK_1_START]) {
                        lexer->result_symbol = HTML_BLOCK_1_START;
                        if (!s->simulate)
                            if (!push_block(s, ANONYMOUS))
                                return false;
                        return true;
                    }
                }
            }
        }
        if (!next_symbol_valid && lexer->lookahead == '/') {
            advance(s, lexer);
            if (lexer->lookahead == '>') {
                advance(s, lexer);
                tag_closed = true;
            }
        }
        if (next_symbol_valid || tag_closed) {
            // try block 2 names
            for (size_t i = 0; i < NUM_HTML_TAG_NAMES_RULE_7; i++) {
                if (strcmp(name, HTML_TAG_NAMES_RULE_7[i]) == 0 &&
                    valid_symbols[HTML_BLOCK_6_START]) {
                    lexer->result_symbol = HTML_BLOCK_6_START;
                    if (!s->simulate)
                        if (!push_block(s, ANONYMOUS))
                            return false;
                    return true;
                }
            }
        }
    }

    if (!valid_symbols[HTML_BLOCK_7_START]) {
        return false;
    }

    if (!tag_closed) {
        // tag name (continued)
        while (md_isalnum(lexer->lookahead) || lexer->lookahead == '-') {
            advance(s, lexer);
        }
        if (!starting_slash) {
            // attributes
            bool had_whitespace = false;
            for (;;) {
                // whitespace
                while (lexer->lookahead == ' ' || lexer->lookahead == '\t') {
                    had_whitespace = true;
                    advance(s, lexer);
                }
                if (lexer->lookahead == '/') {
                    advance(s, lexer);
                    break;
                }
                if (lexer->lookahead == '>') {
                    break;
                }
                // attribute name
                if (!had_whitespace) {
                    return false;
                }
                if (!md_isalpha(lexer->lookahead) &&
                    lexer->lookahead != '_' && lexer->lookahead != ':') {
                    return false;
                }
                had_whitespace = false;
                advance(s, lexer);
                while (md_isalnum(lexer->lookahead) ||
                       lexer->lookahead == '_' || lexer->lookahead == '.' ||
                       lexer->lookahead == ':' || lexer->lookahead == '-') {
                    advance(s, lexer);
                }
                // attribute value specification
                // optional whitespace
                while (lexer->lookahead == ' ' || lexer->lookahead == '\t') {
                    had_whitespace = true;
                    advance(s, lexer);
                }
                // =
                if (lexer->lookahead == '=') {
                    advance(s, lexer);
                    had_whitespace = false;
                    // optional whitespace
                    while (lexer->lookahead == ' ' ||
                           lexer->lookahead == '\t') {
                        advance(s, lexer);
                    }
                    // attribute value
                    if (lexer->lookahead == '\'' || lexer->lookahead == '"') {
                        char delimiter = (char)lexer->lookahead;
                        advance(s, lexer);
                        while (lexer->lookahead != delimiter &&
                               lexer->lookahead != '\n' &&
                               lexer->lookahead != '\r' && !lexer->eof(lexer)) {
                            advance(s, lexer);
                        }
                        if (lexer->lookahead != delimiter) {
                            return false;
                        }
                        advance(s, lexer);
                    } else {
                        // unquoted attribute value
                        bool had_one = false;
                        while (lexer->lookahead != ' ' &&
                               lexer->lookahead != '\t' &&
                               lexer->lookahead != '"' &&
                               lexer->lookahead != '\'' &&
                               lexer->lookahead != '=' &&
                               lexer->lookahead != '<' &&
                               lexer->lookahead != '>' &&
                               lexer->lookahead != '`' &&
                               lexer->lookahead != '\n' &&
                               lexer->lookahead != '\r' && !lexer->eof(lexer)) {
                            advance(s, lexer);
                            had_one = true;
                        }
                        if (!had_one) {
                            return false;
                        }
                    }
                }
            }
        } else {
            while (lexer->lookahead == ' ' || lexer->lookahead == '\t') {
                advance(s, lexer);
            }
        }
        if (lexer->lookahead != '>') {
            return false;
        }
        advance(s, lexer);
    }
    while (lexer->lookahead == ' ' || lexer->lookahead == '\t') {
        advance(s, lexer);
    }
    if (lexer->lookahead == '\r' || lexer->lookahead == '\n' || lexer->eof(lexer)) {
        lexer->result_symbol = HTML_BLOCK_7_START;
        if (!s->simulate)
            if (!push_block(s, ANONYMOUS))
                return false;
        return true;
    }
    return false;
}

static bool parse_pipe_table_delimiter(Scanner *s, TSLexer *lexer, size_t expected_cells) {
    bool pipe = lexer->lookahead == '|';
    if (pipe) advance(s, lexer);
    size_t cells = 0;
    TableDelimiterState state = TABLE_CELL_START;
    while (lexer->lookahead != '\r' && lexer->lookahead != '\n' && !lexer->eof(lexer)) {
        int32_t c = lexer->lookahead;
        state = table_delimiter_step(state, c);
        if (state == TABLE_CELL_INVALID) return false;
        if (c == '|') {
            pipe = true;
            cells++;
        }
        advance(s, lexer);
    }
    if (state == TABLE_CELL_DASHES || state == TABLE_CELL_END) cells++;
    return pipe && cells == expected_cells && state != TABLE_CELL_COLON;
}

static bool parse_pipe_table(Scanner *s, TSLexer *lexer, bool header_prefix) {
    if (s->disable_tables || (s->state & STATE_TABLE_REJECTED)) return false;
    // count number of cells
    size_t cell_count = 0;
    // also remember if we see starting and ending pipes, as empty headers have
    // to have both
    bool starting_pipe = false;
    bool ending_pipe = false;
    bool empty = !header_prefix;
    TableDelimiterState delimiter = header_prefix ? TABLE_CELL_INVALID : TABLE_CELL_START;
    if (!header_prefix && lexer->lookahead == '|') {
        starting_pipe = true;
        advance(s, lexer);
    }
    while (lexer->lookahead != '\r' && lexer->lookahead != '\n' &&
           !lexer->eof(lexer)) {
        delimiter = table_delimiter_step(delimiter, lexer->lookahead);
        if (lexer->lookahead == '|') {
            cell_count++;
            ending_pipe = true;
            advance(s, lexer);
            continue;
        }
        if (lexer->lookahead != ' ' && lexer->lookahead != '\t') {
            empty = false;
            ending_pipe = false;
        }
        bool escaped = lexer->lookahead == '\\';
        advance(s, lexer);
        if (escaped && is_punctuation((char)lexer->lookahead)) {
            advance(s, lexer);
        }
    }
    if (empty && cell_count == 0 && !(starting_pipe && ending_pipe)) {
        return false;
    }
    bool delimiter_header = delimiter != TABLE_CELL_INVALID &&
        (delimiter >= TABLE_CELL_DASHES || (delimiter == TABLE_CELL_START && ending_pipe)) &&
        (starting_pipe || cell_count > 0);
    if (s->simulate && s->matched == s->open_blocks.size && delimiter_header) {
        // A failed delimiter candidate disables table conversion for this paragraph.
        s->state |= STATE_TABLE_REJECTED;
        return false;
    }
    if (!ending_pipe) {
        cell_count++;
    }

    // check the following line for a delimiter row
    // parse a newline
    if (lexer->lookahead == '\n') {
        advance(s, lexer);
    } else if (lexer->lookahead == '\r') {
        advance(s, lexer);
        if (lexer->lookahead == '\n') {
            advance(s, lexer);
        }
    } else {
        return false;
    }
    s->indentation = 0;
    s->column = 0;
    for (;;) {
        if (lexer->lookahead == ' ' || lexer->lookahead == '\t') {
            s->indentation += advance(s, lexer);
        } else {
            break;
        }
    }
    s->simulate = true;
    uint8_t matched_temp = 0;
    while (matched_temp < (uint8_t)s->open_blocks.size) {
        if (match(s, lexer, s->open_blocks.items[matched_temp])) {
            matched_temp++;
        } else {
            return false;
        }
    }

    while (lexer->lookahead == ' ' || lexer->lookahead == '\t') {
        s->indentation += advance(s, lexer);
    }
    if (s->indentation >= 4) return false;
    if (!parse_pipe_table_delimiter(s, lexer, cell_count)) return false;

    lexer->result_symbol = PIPE_TABLE_START;
    return true;
}

static bool scan_continuation_interrupt(Scanner *s, TSLexer *lexer, bool table) {
    if (!table) {
        bool symbols[sizeof(paragraph_interrupt_symbols) / sizeof(bool)];
        const bool *interrupt_symbols = paragraph_interrupt_symbols;
        if (s->disable_tables) {
            memcpy(symbols, paragraph_interrupt_symbols, sizeof(symbols));
            symbols[PIPE_TABLE_START] = false;
            interrupt_symbols = symbols;
        }
        bool interrupted = scan(s, lexer, interrupt_symbols);
        // A line that closes the paragraph's container ends the paragraph instead,
        // so its new list may still nest an empty item.
        if (interrupted && lexer->result_symbol >= LIST_MARKER_MINUS &&
            lexer->result_symbol <= LIST_MARKER_DOT && s->matched == s->open_blocks.size)
            s->state |= STATE_LIST_INTERRUPTS_PARAGRAPH;
        return interrupted;
    }
    bool symbols[sizeof(paragraph_interrupt_symbols) / sizeof(bool)];
    memcpy(symbols, paragraph_interrupt_symbols, sizeof(symbols));
    symbols[PIPE_TABLE_START] = false;
    symbols[INDENTED_CHUNK_START] = true;
    symbols[LIST_MARKER_MINUS_DONT_INTERRUPT] = true;
    symbols[LIST_MARKER_PLUS_DONT_INTERRUPT] = true;
    symbols[LIST_MARKER_STAR_DONT_INTERRUPT] = true;
    symbols[LIST_MARKER_DOT_DONT_INTERRUPT] = true;
    symbols[LIST_MARKER_PARENTHESIS_DONT_INTERRUPT] = true;
    symbols[HTML_BLOCK_7_START] = true;
    return scan(s, lexer, symbols);
}

typedef struct {
    TSLexer lexer;
    TSLexer *source;
} ContinuationLexer;

static void continuation_advance(TSLexer *lexer, bool skip) {
    ContinuationLexer *probe = (ContinuationLexer *)lexer;
    probe->source->advance(probe->source, skip);
    lexer->lookahead = probe->source->lookahead;
}

static bool continuation_eof(const TSLexer *lexer) {
    const ContinuationLexer *probe = (const ContinuationLexer *)lexer;
    return probe->source->eof(probe->source);
}

static void mark_definition_end(Scanner *s, TSLexer *lexer) {
    if (s->state & STATE_AFTER_DEFINITION)
        lexer->mark_end(lexer);
}

static bool definition_continues(Scanner *s, TSLexer *lexer) {
    if (!(s->state & STATE_AFTER_DEFINITION) || s->matched == s->open_blocks.size)
        return false;
    bool symbols[sizeof(paragraph_interrupt_symbols) / sizeof(bool)];
    memcpy(symbols, paragraph_interrupt_symbols, sizeof(symbols));
    // Unmatched containers allow new lists, while indented code and type-7
    // HTML still cannot interrupt the definition's unfinished paragraph.
    symbols[LIST_MARKER_MINUS_DONT_INTERRUPT] = true;
    symbols[LIST_MARKER_PLUS_DONT_INTERRUPT] = true;
    symbols[LIST_MARKER_STAR_DONT_INTERRUPT] = true;
    symbols[LIST_MARKER_DOT_DONT_INTERRUPT] = true;
    symbols[LIST_MARKER_PARENTHESIS_DONT_INTERRUPT] = true;
    symbols[SETEXT_H1_UNDERLINE] = false;
    symbols[SETEXT_H2_UNDERLINE] = false;
    Scanner probe = *s;
    probe.state = 0;
    probe.simulate = true;
    ContinuationLexer input = {.source = lexer};
    input.lexer = (TSLexer){.lookahead = lexer->lookahead, .advance = continuation_advance,
                           .mark_end = reference_mark, .eof = continuation_eof};
    return !scan(&probe, &input.lexer, symbols);
}

static bool scan(Scanner *s, TSLexer *lexer, const bool *valid_symbols) {
    bool after_definition[sizeof(paragraph_interrupt_symbols) / sizeof(bool)];
    if (s->reference_lines && !(s->state & STATE_MATCHING) &&
        (valid_symbols[REFERENCE_LINE] || valid_symbols[REFERENCE_LAST_LINE])) {
        while (!lexer->eof(lexer) && lexer->lookahead != '\n' && lexer->lookahead != '\r')
            advance(s, lexer);
        lexer->result_symbol = --s->reference_lines ? REFERENCE_LINE : REFERENCE_LAST_LINE;
        if (!s->reference_lines)
            s->state |= STATE_AFTER_DEFINITION;
        return true;
    }
    // A normal tree-sitter rule decided that the current branch is invalid and
    // now "requests" an error to stop the branch
    if (valid_symbols[TRIGGER_ERROR]) {
        return error(lexer);
    }

    // Close the inner most block after the next line break as requested. See
    // `$._close_block` in grammar.js
    if (valid_symbols[CLOSE_BLOCK]) {
        s->state |= STATE_CLOSE_BLOCK;
        lexer->result_symbol = CLOSE_BLOCK;
        return true;
    }

    // if we are at the end of the file and there are still open blocks close
    // them all
    if (lexer->eof(lexer)) {
        if (valid_symbols[TOKEN_EOF]) {
            lexer->result_symbol = TOKEN_EOF;
            return true;
        }
        if (s->open_blocks.size > 0) {
            lexer->result_symbol = BLOCK_CLOSE;
            if (!s->simulate)
                pop_block(s);
            return true;
        }
        return false;
    }

    if (!(s->state & STATE_MATCHING)) {
        // Parse any preceeding whitespace and remember its length. This makes a
        // lot of parsing quite a bit easier.
        for (;;) {
            if (lexer->lookahead == ' ' || lexer->lookahead == '\t') {
                s->indentation += advance(s, lexer);
            } else {
                break;
            }
        }
        // We are not matching. This is where the parsing logic for most
        // "normal" token is. Most importantly parsing logic for the start of
        // new blocks.
        if (s->state & STATE_AFTER_DEFINITION) {
            memcpy(after_definition, valid_symbols, sizeof(after_definition));
            after_definition[INDENTED_CHUNK_START] = false;
            after_definition[LIST_MARKER_MINUS_DONT_INTERRUPT] = false;
            after_definition[LIST_MARKER_PLUS_DONT_INTERRUPT] = false;
            after_definition[LIST_MARKER_STAR_DONT_INTERRUPT] = false;
            after_definition[LIST_MARKER_DOT_DONT_INTERRUPT] = false;
            after_definition[LIST_MARKER_PARENTHESIS_DONT_INTERRUPT] = false;
            after_definition[HTML_BLOCK_7_START] = false;
            bool definition_start = s->matched == s->open_blocks.size || !s->indentation;
            after_definition[REFERENCE_START] &= definition_start;
            after_definition[STANDALONE_REFERENCE_START] &= definition_start;
            valid_symbols = after_definition;
            if (lexer->lookahead != '\n' && lexer->lookahead != '\r')
                s->state &= ~STATE_AFTER_DEFINITION;
        }
        if (valid_symbols[INDENTED_CHUNK_START] &&
            !valid_symbols[NO_INDENTED_CHUNK]) {
            if (s->indentation >= 4 && lexer->lookahead != '\n' &&
                lexer->lookahead != '\r') {
                lexer->result_symbol = INDENTED_CHUNK_START;
                if (!s->simulate)
                    if (!push_block(s, INDENTED_CODE_BLOCK))
                        return false;
                s->indentation -= 4;
                return true;
            }
        }
        // Decide which tokens to consider based on the first non-whitespace
        // character
        if (lexer->lookahead == '[' && (valid_symbols[REFERENCE_START] || valid_symbols[STANDALONE_REFERENCE_START]))
            return parse_reference(s, lexer);
        switch (lexer->lookahead) {
#ifdef TSMD_MATH
            case '$':
                return parse_math_flow(s, lexer, valid_symbols);
#endif
            case '\r':
            case '\n':
                if (valid_symbols[BLANK_LINE_START]) {
                    // A blank line token is actually just 0 width, so do not
                    // consume the characters
                    s->state &= ~STATE_AFTER_DEFINITION;
                    lexer->result_symbol = BLANK_LINE_START;
                    return true;
                }
                break;
            case '`':
                // A backtick could mark the beginning or ending of a fenced
                // code block.
                return parse_fenced_code_block(s, '`', lexer, valid_symbols);
            case '~':
                // A tilde could mark the beginning or ending of a fenced code
                // block.
                return parse_fenced_code_block(s, '~', lexer, valid_symbols);
            case '*':
                // A star could either mark  a list item or a thematic break.
                // This code is similar to the code for '_' and '+'.
                return parse_star(s, lexer, valid_symbols);
            case '_':
                return parse_thematic_break_underscore(s, lexer, valid_symbols);
            case '>':
                // A '>' could mark the beginning of a block quote
                return parse_block_quote(s, lexer, valid_symbols);
            case '#':
                // A '#' could mark a atx heading
                return parse_atx_heading(s, lexer, valid_symbols);
            case '=':
                // A '=' could mark a setext underline
                return parse_setext_underline(s, lexer, valid_symbols);
            case '+':
                // A '+' could be a list marker
                return parse_plus(s, lexer, valid_symbols);
            case '0':
            case '1':
            case '2':
            case '3':
            case '4':
            case '5':
            case '6':
            case '7':
            case '8':
            case '9':
                // A number could be a list marker (if followed by a dot or a
                // parenthesis)
                return parse_ordered_list_marker(s, lexer, valid_symbols);
            case '-':
                // A minus could mark a list marker, a thematic break or a
                // setext underline
                return parse_minus(s, lexer, valid_symbols);
            case '<':
                // A < could mark the beginning of a html block
                return parse_html_block(s, lexer, valid_symbols);
        }
        if (!s->disable_tables && lexer->lookahead != '\r' && lexer->lookahead != '\n' &&
            valid_symbols[PIPE_TABLE_START]) {
            mark_end(s, lexer);
            return parse_pipe_table(s, lexer, false);
        }
    } else { // we are in the state of trying to match all currently open blocks
        bool partial_success = false;
        Scanner before_match = *s;
        while (s->matched < (uint8_t)s->open_blocks.size) {
            if (s->matched == (uint8_t)s->open_blocks.size - 1 &&
                (s->state & STATE_CLOSE_BLOCK)) {
                if (!partial_success)
                    s->state &= ~STATE_CLOSE_BLOCK;
                break;
            }
            before_match = *s;
            mark_definition_end(s, lexer);
            if (match(s, lexer, s->open_blocks.items[s->matched])) {
                partial_success = true;
                s->matched++;
                mark_definition_end(s, lexer);
            } else {
                if (s->state & STATE_WAS_SOFT_LINE_BREAK) {
                    s->state &= (~STATE_MATCHING);
                }
                break;
            }
        }
        if (definition_continues(s, lexer)) {
            s->indentation = before_match.indentation;
            s->column = before_match.column;
            s->state &= ~STATE_MATCHING;
            s->state |= STATE_WAS_SOFT_LINE_BREAK;
            lexer->result_symbol = BLOCK_CONTINUATION;
            return true;
        }

        // The close token ends before the failed match, so its indentation is unconsumed.
        if ((s->state & STATE_AFTER_DEFINITION) && s->matched < s->open_blocks.size) {
            s->indentation = before_match.indentation;
            s->column = before_match.column;
        }

        if (partial_success) {
            if (s->matched == s->open_blocks.size) {
                s->state &= (~STATE_MATCHING);
            }
            lexer->result_symbol = BLOCK_CONTINUATION;
            return true;
        }

        if (!(s->state & STATE_WAS_SOFT_LINE_BREAK)) {
            lexer->result_symbol = BLOCK_CLOSE;
            pop_block(s);
            if (s->matched == s->open_blocks.size) {
                s->state &= (~STATE_MATCHING);
            }
            return true;
        }
    }

    // The parser just encountered a line break. Setup the state correspondingly
    if ((valid_symbols[LINE_ENDING] || valid_symbols[SOFT_LINE_ENDING] ||
         valid_symbols[PIPE_TABLE_LINE_ENDING]) &&
        (lexer->lookahead == '\n' || lexer->lookahead == '\r')) {
        if (lexer->lookahead == '\r') {
            advance(s, lexer);
            if (lexer->lookahead == '\n') {
                advance(s, lexer);
            }
        } else {
            advance(s, lexer);
        }
        s->indentation = 0;
        s->column = 0;
        if (valid_symbols[SOFT_LINE_ENDING])
            s->state &= ~STATE_AFTER_DEFINITION;
        if (!(s->state & STATE_CLOSE_BLOCK) &&
            (valid_symbols[SOFT_LINE_ENDING] ||
             valid_symbols[PIPE_TABLE_LINE_ENDING])) {
            lexer->mark_end(lexer);
            for (;;) {
                if (lexer->lookahead == ' ' || lexer->lookahead == '\t') {
                    s->indentation += advance(s, lexer);
                } else {
                    break;
                }
            }
            s->simulate = true;
            uint8_t matched_temp = s->matched;
            s->matched = 0;
            bool one_will_be_matched = false;
            while (s->matched < (uint8_t)s->open_blocks.size) {
                if (match(s, lexer, s->open_blocks.items[s->matched])) {
                    s->matched++;
                    one_will_be_matched = true;
                } else {
                    break;
                }
            }
            bool all_will_be_matched = s->matched == s->open_blocks.size;
            if (!lexer->eof(lexer) &&
                !scan_continuation_interrupt(s, lexer, valid_symbols[PIPE_TABLE_LINE_ENDING])) {
                s->matched = matched_temp;
                // If the last line break ended a paragraph and no new block
                // opened, the last line break should have been a soft line
                // break Reset the counter for matched blocks
                s->matched = 0;
                s->indentation = 0;
                s->column = 0;
                // If there is at least one open block, we should be in the
                // matching state. Also set the matching flag if a
                // `$._soft_line_break_marker` can be emitted so it does get
                // emitted.
                if (one_will_be_matched) {
                    s->state |= STATE_MATCHING;
                } else {
                    s->state &= (~STATE_MATCHING);
                }
                if (valid_symbols[PIPE_TABLE_LINE_ENDING]) {
                    if (all_will_be_matched) {
                        lexer->result_symbol = PIPE_TABLE_LINE_ENDING;
                        return true;
                    }
                } else {
                    lexer->result_symbol = SOFT_LINE_ENDING;
                    // reset some state variables
                    s->state |= STATE_WAS_SOFT_LINE_BREAK;
                    return true;
                }
            } else {
                s->matched = matched_temp;
            }
            s->indentation = 0;
            s->column = 0;
        }
        if (valid_symbols[LINE_ENDING]) {
            // If the last line break ended a paragraph and no new block opened,
            // the last line break should have been a soft line break Reset the
            // counter for matched blocks
            s->matched = 0;
            // If there is at least one open block, we should be in the matching
            // state. Also set the matching flag if a
            // `$._soft_line_break_marker` can be emitted so it does get
            // emitted.
            if (s->open_blocks.size > 0) {
                s->state |= STATE_MATCHING;
            } else {
                s->state &= (~STATE_MATCHING);
            }
            // reset some state variables
            s->state &= ~(STATE_WAS_SOFT_LINE_BREAK | STATE_TABLE_REJECTED);
            lexer->result_symbol = LINE_ENDING;
            return true;
        }
    }
    return false;
}

void *tree_sitter_markdown_external_scanner_create(void) {
    Scanner *s = (Scanner *)malloc(sizeof(Scanner));
    s->open_blocks.items = (Block *)calloc(1, sizeof(Block));
    s->disable_tables = false;
#if defined(__STDC_VERSION__) && (__STDC_VERSION__ >= 201112L)
    _Static_assert(ATX_H6_MARKER == ATX_H1_MARKER + 5, "");
#else
    assert(ATX_H6_MARKER == ATX_H1_MARKER + 5);
#endif
    deserialize(s, NULL, 0);

    return s;
}

bool tree_sitter_markdown_external_scanner_scan(void *payload, TSLexer *lexer,
                                                const bool *valid_symbols) {
    Scanner *scanner = (Scanner *)payload;
    scanner->simulate = false;
    return scan(scanner, lexer, valid_symbols);
}

unsigned tree_sitter_markdown_external_scanner_serialize(void *payload,
                                                         char *buffer) {
    Scanner *scanner = (Scanner *)payload;
    return serialize(scanner, buffer);
}

void tree_sitter_markdown_external_scanner_deserialize(void *payload,
                                                       const char *buffer,
                                                       unsigned length) {
    Scanner *scanner = (Scanner *)payload;
    deserialize(scanner, buffer, length);
}

void tree_sitter_markdown_external_scanner_destroy(void *payload) {
    Scanner *scanner = (Scanner *)payload;
    free(scanner->open_blocks.items);
    free(scanner);
}
