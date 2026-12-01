// JS binding for tree-sitter-md: a tree-sitter-x extension, one document per MarkdownDocument.
// The resolver runs inside tree-sitter-x's runtime and walks trees in C.
import { Language, Parser, heap, loadExtension } from 'web-tree-sitter'
import { decodePresentation, decodeSemanticRoot } from './semantic.js'
// Offsets are UTF-16 code units, the same units as JS strings.

export { Kind, CAPTURES } from './constants.js'

let wasm = null
let language = null
let mathLanguage = null
let initialization = null

async function bytes(pending, fallback) {
  const source = await pending
  if (source instanceof WebAssembly.Module) return source
  if (source instanceof ArrayBuffer) return new Uint8Array(source)
  if (ArrayBuffer.isView(source)) return new Uint8Array(source.buffer, source.byteOffset, source.byteLength)
  if (typeof Response !== 'undefined' && source instanceof Response) return new Uint8Array(await source.arrayBuffer())
  const url = source ?? new URL(fallback, import.meta.url)
  if (String(url).startsWith('file:')) {
    const { readFile } = await import('node:fs/promises')
    return readFile(url)
  }
  return new Uint8Array(await (await fetch(url)).arrayBuffer())
}

/**
 * Load the grammar and the resolver once. `grammar` is tree-sitter-markdown.wasm or a
 * `Language` already loaded; `mathGrammar` is tree-sitter-markdown-math.wasm (or a `Language`),
 * used by documents with `math: true`; `resolver` is tree-sitter-md.wasm, loaded as a tree-sitter-x
 * extension. Each accepts a URL, a Response (or a promise of one), or bytes.
 * The resolver also accepts a compiled module.
 */
export async function init(options = {}) {
  if (options === null || typeof options !== 'object' ||
      ![Object.prototype, null].includes(Object.getPrototypeOf(options))) {
    throw new TypeError('tree-sitter-md: init expects { grammar, resolver }')
  }
  initialization ??= load(options).catch(error => {
    initialization = null
    throw error
  })
  return initialization
}

async function load({ grammar, mathGrammar, chatGrammar, resolver }) {
  await Parser.init()
  const base = grammar instanceof Language ? grammar : await Language.load(await bytes(grammar, '../tree-sitter-markdown.wasm'))
  // `chatGrammar` is the deprecated name of `mathGrammar`; it is read only when `mathGrammar` is absent.
  const math = mathGrammar ?? chatGrammar
  const mathLang = math instanceof Language ? math : await Language.load(await bytes(math, '../tree-sitter-markdown-math.wasm'))
  checkGrammarVersion(base, 'grammar')
  checkGrammarVersion(mathLang, 'mathGrammar')
  language = base
  mathLanguage = mathLang
  wasm = await loadExtension(await bytes(resolver, '../tree-sitter-md.wasm'))
}

function checkGrammarVersion(lang, label) {
  const meta = lang.metadata
  if (!meta || (meta.major_version === 0 && meta.minor_version < 2)) {
    throw new Error(`tree-sitter-md: incompatible ${label} version; expected grammar >= 0.2.0`)
  }
}

function write(handle, text) {
  const ptr = wasm.tsmd_input(handle, text.length) >>> 0
  const view = new Uint16Array(heap().buffer, ptr, text.length)
  for (let i = 0; i < text.length; i++) view[i] = text.charCodeAt(i)
}

function read(handle, count) {
  if (count === 0) return new Uint32Array(0)
  const ptr = wasm.tsmd_out(handle) >>> 0
  return new Uint32Array(heap().buffer, ptr, count).slice()
}

function sourceText(handle, length) {
  if (length === 0) return ''
  const ptr = wasm.tsmd_source(handle) >>> 0
  const memory = heap().buffer
  if (ptr === 0 || ptr % 2 !== 0 || ptr > memory.byteLength - length * 2)
    throw new TypeError('tree-sitter-md: invalid source buffer')
  const units = new Uint16Array(memory, ptr, length)
  let value = ''
  // Bound argument counts while preserving lone UTF-16 units without decoding.
  for (let offset = 0; offset < length; offset += 0x8000) {
    value += String.fromCharCode(...units.subarray(offset, Math.min(length, offset + 0x8000)))
  }
  return value
}

function semanticText(handle, count) {
  const ptr = wasm.tsmd_semantic_out(handle) >>> 0
  const memory = heap().buffer
  if (!Number.isSafeInteger(count) || count <= 0 || ptr > memory.byteLength - count)
    throw new TypeError('tree-sitter-md: invalid semantic buffer')
  return new TextDecoder('utf-8', { fatal: true }).decode(new Uint8Array(memory, ptr, count).slice())
}

export class MarkdownDocument {
  #handle
  #length = 0
  #revision = 0
  #gfm
  #cjk
  #math
  constructor({ gfm = true, frontmatter = false, cjk = false, math = false } = {}) {
    if (!wasm) throw new Error('tree-sitter-md: call init() first')
    this.#handle = wasm.tsmd_new((gfm ? 1 : 0) | (frontmatter ? 2 : 0) | (cjk ? 4 : 0) | (math ? 8 : 0), (math ? mathLanguage : language)[0])
    if (!this.#handle) throw new Error('tree-sitter-md: incompatible grammar version; expected grammar >= 0.2.0')
    this.#gfm = gfm
    this.#cjk = cjk
    this.#math = math
  }
  #active() {
    if (!this.#handle) throw new TypeError('tree-sitter-md: document is disposed')
    return this.#handle
  }
  /** Replace the whole text and parse it. */
  setText(text) {
    if (typeof text !== 'string') throw new TypeError('tree-sitter-md: text must be a string')
    write(this.#active(), text)
    wasm.tsmd_set_text(this.#handle)
    this.#length = text.length
    this.#revision++
  }
  /** Replace `[start, oldEnd)` with `inserted`. */
  edit(start, oldEnd, inserted) {
    this.#active()
    if (!Number.isSafeInteger(start) || !Number.isSafeInteger(oldEnd) || start < 0 || oldEnd < start || oldEnd > this.#length || typeof inserted !== 'string')
      throw new TypeError('tree-sitter-md: edit requires a valid UTF-16 range and string')
    write(this.#active(), inserted)
    wasm.tsmd_edit(this.#handle, start, oldEnd)
    this.#length += inserted.length - (oldEnd - start)
    this.#revision++
  }
  /** An unchanged reparse, for idle time after `setText` (keeps it off the first keystroke). */
  reparse() {
    wasm.tsmd_reparse(this.#active())
  }
  /** Owned renderer semantics for the complete document, with UTF-16 source ranges. */
  semantics() {
    return this.#snapshot()
  }
  #snapshot(input) {
    const handle = this.#active()
    const count = input === undefined ? wasm.tsmd_semantics(handle) : wasm.tsmd_presentation(handle, Number(input === 'ended'))
    try {
      const text = semanticText(handle, count)
      const result = input === undefined
        ? { root: decodeSemanticRoot(text, this.#length) }
        : { ...decodePresentation(text, this.#length, input), source: sourceText(handle, this.#length) }
      let profile = 'commonmark'
      if (this.#gfm) profile = this.#cjk || this.#math ? 'gfm-extended' : 'gfm'
      return { ...result, revision: this.#revision, profile,
        capabilities: { commonmark: true, gfm: this.#gfm, math: this.#math, cjk: this.#cjk, footnotes: this.#gfm },
      }
    } finally { wasm.tsmd_semantic_release(handle) }
  }
  /** Owned presentation metadata and original source around the native tree. */
  presentation(options) {
    if (options === null || typeof options !== 'object' ||
        ![Object.prototype, null].includes(Object.getPrototypeOf(options)))
      throw new TypeError('tree-sitter-md: presentation expects { input: open | ended }')
    const input = options.input
    if (!['open', 'ended'].includes(input))
      throw new TypeError('tree-sitter-md: presentation expects { input: open | ended }')
    return this.#snapshot(input)
  }
  /** Records `[start, end, kind, extra]` for constructs intersecting `[from, to)`. */
  decorations(from, to) {
    return read(this.#active(), wasm.tsmd_decorations(this.#handle, from, to))
  }
  /** Decorations for rows `[fromRow, toRow)`. */
  decorationsForRows(fromRow, toRow) {
    this.#active()
    const from = wasm.tsmd_row_start(this.#handle, fromRow)
    const to = wasm.tsmd_row_start(this.#handle, toRow)
    return this.decorations(from, to)
  }
  /** `[start, end]` pairs of foldable multi-line blocks intersecting `[from, to)`. */
  folds(from, to) {
    return read(this.#active(), wasm.tsmd_folds(this.#handle, from, to))
  }
  /** Highlight captures `[start, end, capture]` for `[from, to)`, sorted; names in `CAPTURES`. */
  highlights(from, to) {
    return read(this.#active(), wasm.tsmd_highlights(this.#handle, from, to))
  }
  /** Fenced code injections: `[contentStart, contentEnd, languageStart, languageEnd]`. */
  injections(from, to) {
    return read(this.#active(), wasm.tsmd_injections(this.#handle, from, to))
  }
  rowStart(row) {
    return wasm.tsmd_row_start(this.#active(), row)
  }
  get lineCount() {
    return wasm.tsmd_line_count(this.#active())
  }
  dispose() {
    if (this.#handle) wasm.tsmd_free(this.#handle)
    this.#handle = 0
  }
}

/** Bytes of the shared tree-sitter memory, for memory accounting. */
export function memoryBytes() {
  return wasm ? heap().byteLength : 0
}
