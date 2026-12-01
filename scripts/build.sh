#!/bin/sh
# Builds tree-sitter-md.wasm as an extension for tree-sitter-x: a side module, like a
# grammar, that calls tree-sitter's C API and libc from the host runtime it is loaded into.
set -eu
cd "$(dirname "$0")/.."
: "${WASI_SDK:?Set WASI_SDK to the extracted WASI SDK 34 directory}"
: "${OPT:=-O3}"
exports='tsmd_new tsmd_free tsmd_input tsmd_batch_meta tsmd_set_text tsmd_edit tsmd_edit_batch tsmd_reparse tsmd_decorations tsmd_folds tsmd_injections tsmd_link_targets tsmd_link_spans tsmd_link_urls tsmd_link_urls_len tsmd_out tsmd_row_start tsmd_line_count tsmd_source tsmd_source_slice tsmd_stats tsmd_highlights tsmd_semantics tsmd_presentation tsmd_semantic_out tsmd_semantic_release'
flags=''
for name in $exports; do flags="$flags -Wl,--export=$name"; done
"$WASI_SDK/bin/clang" --target=wasm32-wasip1 -fPIC -shared -nostdlib $OPT -fno-exceptions -fvisibility=hidden \
  -ffunction-sections -fdata-sections -DNDEBUG -std=c11 -D_POSIX_C_SOURCE=200809L \
  -Ivendor/tree-sitter/include -Ivendor/cmark -Isrc \
  src/*.c vendor/cmark/*.c \
  -Wl,--allow-undefined -Wl,--no-entry -Wl,--gc-sections -Wl,--strip-all $flags \
  -o tree-sitter-md.wasm
printf 'wasm: %s raw, %s gzip -9\n' "$(wc -c < tree-sitter-md.wasm)" "$(gzip -9nc tree-sitter-md.wasm | wc -c)"
# Build the grammars with only the minimal vendor/cmark subset used by scanner.c.
grammar_cmark='vendor/cmark/allocator.c vendor/cmark/buffer.c vendor/cmark/cmark_ctype.c vendor/cmark/utf8.c vendor/cmark/refdef.c'
"$WASI_SDK/bin/clang" --target=wasm32-wasip1 -fPIC -shared -nostdlib $OPT \
  -ffunction-sections -fdata-sections -DNDEBUG -std=c11 -D_POSIX_C_SOURCE=200809L -Igrammar/src -Ivendor/cmark \
  grammar/src/parser.c grammar/src/scanner.c $grammar_cmark \
  -Wl,--allow-undefined -Wl,--no-entry -Wl,--gc-sections -Wl,--strip-all \
  -Wl,--export=tree_sitter_markdown -o tree-sitter-markdown.wasm
printf 'grammar wasm: %s raw, %s gzip -9\n' "$(wc -c < tree-sitter-markdown.wasm)" "$(gzip -9nc tree-sitter-markdown.wasm | wc -c)"

"$WASI_SDK/bin/clang" --target=wasm32-wasip1 -fPIC -shared -nostdlib $OPT \
  -ffunction-sections -fdata-sections -DNDEBUG -std=c11 -D_POSIX_C_SOURCE=200809L -Igrammar/math/src -Ivendor/cmark \
  grammar/math/src/parser.c grammar/math/scanner.c $grammar_cmark \
  -Wl,--allow-undefined -Wl,--no-entry -Wl,--gc-sections -Wl,--strip-all \
  -Wl,--export=tree_sitter_markdown_math -o tree-sitter-markdown-math.wasm
printf 'Math grammar wasm: %s raw, %s gzip -9\n' "$(wc -c < tree-sitter-markdown-math.wasm)" "$(gzip -9nc tree-sitter-markdown-math.wasm | wc -c)"
