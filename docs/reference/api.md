# API reference

The package exports `init`, `initMath`, `MarkdownDocument`, `memoryBytes`, `Kind` and `CAPTURES`, with types in `js/index.d.ts` and `js/semantic.d.ts`. It is an ES module. Every call except `init` and `initMath` is synchronous.

The package `exports` map also exposes `./tree-sitter-md.wasm`, `./tree-sitter-markdown.wasm`, `./tree-sitter-markdown-math.wasm` and `./package.json`. The deprecated `./tree-sitter-markdown-chat.wasm` resolves to the math file.

All offsets are UTF-16 code units, the units of JavaScript strings. Rows are zero-based.

## `init(options?)` and `initMath(mathGrammar?)`

```ts
function init(options?: {
	grammar?: URL | string | Response | Promise<Response> | ArrayBuffer | ArrayBufferView | Language
	math?: boolean
	mathGrammar?: URL | string | Response | Promise<Response> | ArrayBuffer | ArrayBufferView | Language
	/** @deprecated Renamed to `mathGrammar`. */
	chatGrammar?: URL | string | Response | Promise<Response> | ArrayBuffer | ArrayBufferView | Language
	resolver?: URL | string | Response | Promise<Response> | ArrayBuffer | ArrayBufferView | WebAssembly.Module
}): Promise<void>

function initMath(
	mathGrammar?: URL | string | Response | Promise<Response> | ArrayBuffer | ArrayBufferView | Language,
): Promise<void>
```

Loads the base block grammar and the inline resolver into the host's `web-tree-sitter` runtime. Call `init()` once before any `MarkdownDocument`.

By default `init()` skips `tree-sitter-markdown-math.wasm`. Pass `math: true` or `mathGrammar` to `init()`, or call `initMath()` later, before constructing `new MarkdownDocument({ math: true })`.

| Option | Loads | Default |
| --- | --- | --- |
| `grammar` | The base block grammar (ABI `>= 15`, metadata version `>= 0.2.0`). A `Language` that the host already loaded is used as is. | `../tree-sitter-markdown.wasm`, relative to `js/index.js`. |
| `math` | When `true`, also loads the default math block grammar during `init()`. | `false`. |
| `mathGrammar` | The math block grammar, used by documents with `math: true` (ABI `>= 15`, metadata version `>= 0.2.0`). Accepts the same inputs. Passing it also loads math during `init()`. | `../tree-sitter-markdown-math.wasm` when `math: true` or `initMath()` is called. |
| `chatGrammar` | Deprecated name of `mathGrammar`, read only when `mathGrammar` is absent. Removed in the next release. | |
| `resolver` | The inline resolver, loaded as a tree-sitter-x extension. | `../tree-sitter-md.wasm`. |

- Custom grammars supplied via `grammar`, `mathGrammar`, `chatGrammar`, or `initMath` must report ABI `>= 15` and grammar metadata version `>= 0.2.0` so `gfm: false` can configure the block scanner; older grammars are rejected during `init` / `initMath`.
- A default `file:` URL is read with `node:fs/promises`. Any other URL is fetched.
- Repeated and concurrent `init()` calls share the base load promise; passing `math: true` or `mathGrammar` on a later `init()` call (or calling `initMath()`) still loads the math grammar if it has not loaded yet. A failed load clears its promise, so a retry runs again.
- `options` must be a plain object. Anything else throws `TypeError: tree-sitter-md: init expects { grammar, resolver }`.
- `init` and `initMath` call `Parser.init()` themselves. Calling `Parser.init()` first is safe.

## `new MarkdownDocument(options?)`

```ts
new MarkdownDocument(options?: { gfm?: boolean; frontmatter?: boolean; cjk?: boolean; math?: boolean })
```

Defaults are `gfm: true`, `frontmatter: false`, `cjk: false`, `math: false`. See [Supported syntax](syntax.md#options). The options are fixed for the life of the document. A document with `math: true` parses with the math grammar. Documents do not share parser state.

The constructor throws `Error: tree-sitter-md: call init() first` before `init` has resolved, and `Error: tree-sitter-md: call init({ math: true }) or initMath() before constructing a math document` when `math: true` is requested before the math grammar is loaded.

### Text

| Member | Behavior |
| --- | --- |
| `setText(text)` | Replaces the whole text and parses it. Throws `TypeError` if `text` is not a string. |
| `edit(start, oldEnd, inserted)` | Replaces `[start, oldEnd)` with `inserted`, then reparses incrementally. Throws `TypeError` unless both offsets are safe integers with `0 <= start <= oldEnd <= length` and `inserted` is a string. The first `edit` on a new empty document needs no `setText`. |
| `editBatch(edits)` | Applies an array of non-overlapping `{ start, oldEnd, inserted }` pre-edit UTF-16 splices in one native parse transaction and advances `revision` by one. Passing an empty array `[]` is a no-op and does not advance `revision`. |
| `sourceSlice(from, to)` | Returns the raw UTF-16 substring `[from, to)` without materializing the full document buffer. |
| `reparse()` | Reparses unchanged text. Call it once in idle time after `setText` so the first `edit` stays cheap. |
| `lineCount` | Number of rows. |
| `rowStart(row)` | Offset of the first code unit of `row`. |
| `stats()` | Returns cumulative native incremental-maintenance counters (`unitsMoved`, `linesShifted`, `refRebuilds`, `fmScans`, `defsVisited`). |

`setText`, `edit`, and non-empty `editBatch` calls each advance the document `revision` by one (`editBatch([])` leaves `revision` unchanged). Received text keeps NUL, BOM, CRLF and lone surrogate units. They are separate from the normalization the parser applies internally.

### Records for editors

All four return a new `Uint32Array` that the caller owns. The layout of each record is in [Node types and record kinds](node-types.md).

| Member | Returns |
| --- | --- |
| `decorations(from, to)` | `[start, end, kind, extra]` records for constructs that intersect `[from, to)`. |
| `decorationsForRows(fromRow, toRow)` | The same, for rows `[fromRow, toRow)`. |
| `highlights(from, to)` | `[start, end, capture]` triples, sorted. |
| `folds(from, to)` | `[start, end]` pairs. |
| `injections(from, to)` | `[contentStart, contentEnd, languageStart, languageEnd]` quads. |
| `linkTargets(from, to)` | Resolved `{ start, end, labelStart, labelEnd, url }` entries for links intersecting `[from, to)` (inline links, reference links resolved against document definitions, angle-bracket autolinks, and GFM autolinks). |

Inline constructs resolve lazily, only for the leaf blocks that intersect the requested range. Results for unchanged leaves come from a cache.

### Snapshots for renderers

| Member | Returns |
| --- | --- |
| `semantics()` | A `SemanticSnapshot`: the exact tree of the complete document. |
| `presentation({ input, source? })` | A `PresentationSnapshot`. `input` is `'open'` (more text may follow) or `'ended'`. Passing an optional `source` string lets hosts skip reading back the native UTF-16 source buffer; callers must pass the exact current document text because the binding checks only its type and length. Any other value throws `TypeError`. |

Both materialize the whole document, so they cost more than a viewport read. A snapshot is owned. It stays valid after later edits, memory growth and `dispose()`. The types and field meanings are in [Snapshots](snapshots.md).

### Lifetime

`dispose()` frees the native document. It is idempotent. Any other member throws `TypeError: tree-sitter-md: document is disposed` afterwards.

## `memoryBytes()`

Returns the byte length of the shared tree-sitter memory, or 0 before `init`. WebAssembly memory only grows. Disposing documents makes their allocations reusable but does not shrink it.

## `Kind` and `CAPTURES`

Plain data, documented in [Node types and record kinds](node-types.md). Both are frozen.
