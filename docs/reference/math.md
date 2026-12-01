# Math

`math: true` turns on `$$` math. It does this by parsing blocks with a second block grammar, `tree-sitter-markdown-math.wasm`, loaded on demand via `init({ math: true })`, `init({ mathGrammar })`, or `initMath()`. `math: false` keeps the base grammar and its ordinary lazy paragraph continuations. The choice belongs to each document, and scanner state is not shared between documents.

The second grammar is the base grammar plus `$$` flow math blocks, and nothing else.

`semantics().profile` is `'gfm-extended'` when `gfm` is true and `cjk` or `math` is true. The `cjk` option alone does not change the grammar. It changes emphasis flanking and autolink trimming. See [Supported syntax](syntax.md#options).

### The `profile` label

`profile` is a label, not a feature switch. Nothing in the parser reads the string. `semantics()` returns it so a consumer can tell which option combination produced a tree. `capabilities` reports each option on its own. The three possible values are `'commonmark'`, `'gfm'` and `'gfm-extended'`. Compare with the exact string. The option combinations are in the table below.

| `gfm` | `cjk` | `math` | `profile` |
| --- | --- | --- | --- |
| `false` | any | any | `'commonmark'` |
| `true` | `false` | `false` | `'gfm'` |
| `true` | `true` | any | `'gfm-extended'` |
| `true` | any | `true` | `'gfm-extended'` |

### Renamed from "chat"

The math grammar used to be called the chat grammar. These names changed:

| Before | Now |
| --- | --- |
| `tree-sitter-markdown-chat.wasm` | `tree-sitter-markdown-math.wasm` |
| `init({ chatGrammar })` | `init({ mathGrammar })` |
| `grammar/chat/`, `tree_sitter_markdown_chat` | `grammar/math/`, `tree_sitter_markdown_math` |
| `profile: 'fregat-chat'` | `profile: 'gfm-extended'` |

The package still exports `tree-sitter-md/tree-sitter-markdown-chat.wasm`, which resolves to the math file, and `init()` still accepts `chatGrammar` when `mathGrammar` is absent. Both are deprecated and go away in the next release. The `profile` value has no alias: change any comparison against `'fregat-chat'`.

## Dollar policy

Inline math uses double dollars: `p $$x$$ q`. Single-dollar text such as `$x$` or `Costs $5 today` stays literal. Streamdown [documents this choice to avoid currency conflicts](https://github.com/vercel/streamdown/blob/4c55fad1bb739fba788b1f55bbe878983243edf0/apps/website/content/docs/plugins/math.mdx#currency-vs-math), and its [math plugin](https://github.com/vercel/streamdown/blob/4c55fad1bb739fba788b1f55bbe878983243edf0/packages/streamdown-math/index.ts) defaults `singleDollarTextMath` to false. tree-sitter-md has no option for single-dollar math.

The flow contract follows remark-math 6.0.0, micromark-extension-math 3.1.0 and mdast-util-math 3.0.0 with `singleDollarTextMath: false`. These are behavioral references. None is a dependency.

## Flow blocks

A line-start run of at least two dollars opens flow math when the rest of the opening line contains no dollar. Up to three spaces may precede the run after container prefixes.

- The text after the opening run is `meta`: nullable, with string escapes and entities decoded. Later lines are `value`, which is opaque. `$$tex\nx\n$$` has `meta` `'tex'` and `value` `'x'`. Block nodes always have `meta`. Inline math nodes have only `value`.
- A closing line has at least the opening run's width and only whitespace after it.
- A missing quote or list prefix ends the block before that line. The line is parsed under the container that survives, not kept as lazy math.
- Headings, links, lists and definitions inside the body stay raw math text.

Ranges use original UTF-16 offsets. A full container prefix received at the end of the source belongs to the container and is not part of the math range.

An unfinished block at eligible end of source becomes `pendingMath` in an `'open'` presentation. Leaving a container does not make a block pending. An `'ended'` presentation keeps exact `math`.

The grammar nodes are `math_flow`, `math_flow_delimiter`, `math_flow_meta` and `math_flow_content`. See [Node types](node-types.md#added-by-the-math-grammar). The source of the grammar changes is listed in [Source provenance](provenance.md).
