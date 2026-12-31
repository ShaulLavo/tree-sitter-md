// JS binding for tree-sitter-md: a tree-sitter-x extension, one document per MarkdownDocument.
// The resolver runs inside tree-sitter-x's runtime and walks trees in C.
import { Language, Parser, heap, loadExtension } from 'web-tree-sitter'
import { decodePresentation, decodeSemanticRoot } from './semantic.js'
// Offsets are UTF-16 code units, the same units as JS strings.

export { Kind, CAPTURES } from './constants.js'

const utf8Decoder = new TextDecoder('utf-8', { fatal: true })
const urlDecoder = new TextDecoder('utf-8', { fatal: true, ignoreBOM: true })

let wasm = null
let language = null
let mathLanguage = null
let baseInit = null
let mathInit = null

async function bytes(pending, fallback) {
  const source = await pending
  if (source instanceof WebAssembly.Module) return source
  if (source instanceof ArrayBuffer) return new Uint8Array(source)
  if (ArrayBuffer.isView(source)) return new Uint8Array(source.buffer, source.byteOffset, source.byteLength)
  if (typeof Response !== 'undefined' && source instanceof Response) return new Uint8Array(await source.arrayBuffer())
  const url = source ?? new URL(fallback, import.meta.url)
  if (String(url).startsWith('file:')) {
    const { readFile } = await import('node:fs/promises')
    return readFile(new URL(url))
  }
  return new Uint8Array(await (await fetch(url)).arrayBuffer())
}

function isPlainObject(value) {
  return value !== null && typeof value === 'object' &&
    (Object.getPrototypeOf(value) === Object.prototype || Object.getPrototypeOf(value) === null)
}

function checkGrammarVersion(lang, label) {
  const meta = lang.metadata
  if (!meta || (meta.major_version === 0 && meta.minor_version < 2)) {
    throw new Error(`tree-sitter-md: incompatible ${label} version; expected grammar >= 0.2.0`)
  }
}

/**
 * Load the base grammar and resolver once. Pass `{ math: true }` or `{ mathGrammar }` (or call
 * `initMath()` separately) to also load the derived `$$` math grammar.
 */
export async function init(options = {}) {
  if (!isPlainObject(options)) {
    throw new TypeError('tree-sitter-md: init expects { grammar, resolver }')
  }
  baseInit ??= loadBase(options).catch(error => {
    baseInit = null
    throw error
  })
  const wantsMath = options.math === true || options.mathGrammar !== undefined || options.chatGrammar !== undefined
  if (wantsMath) {
    await Promise.all([baseInit, initMath(options.mathGrammar ?? options.chatGrammar)])
    return
  }
  await baseInit
}

/** Load the optional `$$` math block grammar (`tree-sitter-markdown-math.wasm`) once. */
export async function initMath(mathGrammar) {
  mathInit ??= loadMath(mathGrammar).catch(error => {
    mathInit = null
    throw error
  })
  return mathInit
}

async function loadBase({ grammar, resolver }) {
  await Parser.init()
  const base = grammar instanceof Language
    ? grammar
    : await Language.load(await bytes(grammar, '../tree-sitter-markdown.wasm'))
  checkGrammarVersion(base, 'grammar')
  language = base
  wasm = await loadExtension(await bytes(resolver, '../tree-sitter-md.wasm'))
}

async function loadMath(math) {
  await Parser.init()
  const mathLang = math instanceof Language
    ? math
    : await Language.load(await bytes(math, '../tree-sitter-markdown-math.wasm'))
  checkGrammarVersion(mathLang, 'mathGrammar')
  mathLanguage = mathLang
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

function readUtf16(ptr, length) {
  if (length === 0) return ''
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

function sourceText(handle, length) {
  if (length === 0) return ''
  return readUtf16(wasm.tsmd_source(handle) >>> 0, length)
}

function semanticText(handle, count) {
  const ptr = wasm.tsmd_semantic_out(handle) >>> 0
  const memory = heap().buffer
  if (!Number.isSafeInteger(count) || count <= 0 || ptr > memory.byteLength - count)
    throw new TypeError('tree-sitter-md: invalid semantic buffer')
  const view = new Uint8Array(memory, ptr, count)
  const mustCopy =
    memory.resizable ||
    (typeof SharedArrayBuffer !== 'undefined' && memory instanceof SharedArrayBuffer)
  return utf8Decoder.decode(mustCopy ? view.slice() : view)
}

function validateEditRange(start, oldEnd, inserted, length) {
  if (!Number.isSafeInteger(start) || !Number.isSafeInteger(oldEnd) ||
      start < 0 || oldEnd < start || oldEnd > length || typeof inserted !== 'string') {
    throw new TypeError('tree-sitter-md: edit requires a valid UTF-16 range and string')
  }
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
    if (math && !mathLanguage) {
      throw new Error('tree-sitter-md: call init({ math: true }) or initMath() before constructing a math document')
    }
    this.#handle = wasm.tsmd_new(
      (gfm ? 1 : 0) | (frontmatter ? 2 : 0) | (cjk ? 4 : 0) | (math ? 8 : 0),
      (math ? mathLanguage : language)[0],
    )
    if (!this.#handle) {
      throw new Error('tree-sitter-md: incompatible grammar version; expected grammar >= 0.2.0')
    }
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
    validateEditRange(start, oldEnd, inserted, this.#length)
    write(this.#handle, inserted)
    wasm.tsmd_edit(this.#handle, start, oldEnd)
    this.#length += inserted.length - (oldEnd - start)
    this.#revision++
  }
  /** Apply a batch of non-overlapping pre-edit splices in one native parse transaction. */
  editBatch(edits) {
    this.#active()
    if (!Array.isArray(edits)) throw new TypeError('tree-sitter-md: editBatch expects an array of edits')
    const count = edits.length
    if (count === 0) return
    // Read each caller-owned entry once so accessors cannot mutate values between validation and Wasm writes.
    const owned = new Array(count)
    for (let i = 0; i < count; i++) {
      const item = edits[i]
      if (!item || typeof item !== 'object') {
        throw new TypeError('tree-sitter-md: editBatch requires { start, oldEnd, inserted } entries')
      }
      owned[i] = { start: item.start, oldEnd: item.oldEnd, inserted: item.inserted }
    }
    const handle = this.#active()
    const length = this.#length
    for (let i = 0; i < count; i++) {
      const { start, oldEnd, inserted } = owned[i]
      validateEditRange(start, oldEnd, inserted, length)
    }
    owned.sort((a, b) => a.start - b.start || a.oldEnd - b.oldEnd)
    let totalInserted = 0
    let delta = 0
    let prevEnd = 0
    for (let i = 0; i < count; i++) {
      const { start, oldEnd, inserted } = owned[i]
      if (start < prevEnd) {
        throw new TypeError('tree-sitter-md: editBatch ranges must not overlap')
      }
      prevEnd = oldEnd
      totalInserted += inserted.length
      delta += inserted.length - (oldEnd - start)
    }
    const inputPtr = wasm.tsmd_input(handle, totalInserted) >>> 0
    const metaPtr = wasm.tsmd_batch_meta(handle, count) >>> 0
    const buffer = heap().buffer
    const inputView = new Uint16Array(buffer, inputPtr, totalInserted)
    const metaView = new Uint32Array(buffer, metaPtr, count * 3)
    let offset = 0
    for (let i = 0; i < count; i++) {
      const { start, oldEnd, inserted } = owned[i]
      metaView[i * 3] = start
      metaView[i * 3 + 1] = oldEnd
      metaView[i * 3 + 2] = inserted.length
      for (let j = 0; j < inserted.length; j++) inputView[offset++] = inserted.charCodeAt(j)
    }
    wasm.tsmd_edit_batch(handle, count)
    this.#length += delta
    this.#revision++
  }
  /** Read raw UTF-16 text slice `[from, to)` without materializing the full document. */
  sourceSlice(from, to) {
    const handle = this.#active()
    if (!Number.isSafeInteger(from) || !Number.isSafeInteger(to) || from < 0 || to < from || to > this.#length) {
      throw new TypeError('tree-sitter-md: sourceSlice requires a valid UTF-16 range')
    }
    if (from === to) return ''
    const ptr = wasm.tsmd_source_slice(handle, from, to) >>> 0
    return readUtf16(ptr, to - from)
  }
  /** An unchanged reparse, for idle time after `setText` (keeps it off the first keystroke). */
  reparse() {
    wasm.tsmd_reparse(this.#active())
  }
  /** Owned renderer semantics for the complete document, with UTF-16 source ranges. */
  semantics() {
    return this.#snapshot()
  }
  #snapshot(input, callerSource) {
    const handle = this.#active()
    const count = input === undefined ? wasm.tsmd_semantics(handle) : wasm.tsmd_presentation(handle, Number(input === 'ended'))
    try {
      const text = semanticText(handle, count)
      const result = input === undefined
        ? { root: decodeSemanticRoot(text) }
        : { ...decodePresentation(text), source: callerSource ?? sourceText(handle, this.#length) }
      let profile = 'commonmark'
      if (this.#gfm) profile = this.#cjk || this.#math ? 'gfm-extended' : 'gfm'
      return { ...result, revision: this.#revision, profile,
        capabilities: { commonmark: true, gfm: this.#gfm, math: this.#math, cjk: this.#cjk, footnotes: this.#gfm },
      }
    } finally { wasm.tsmd_semantic_release(handle) }
  }
  /** Owned presentation metadata and original source around the native tree. */
  presentation(options) {
    if (!isPlainObject(options))
      throw new TypeError('tree-sitter-md: presentation expects { input: open | ended }')
    const { input, source } = options
    if (input !== 'open' && input !== 'ended')
      throw new TypeError('tree-sitter-md: presentation expects { input: open | ended }')
    if (source !== undefined && (typeof source !== 'string' || source.length !== this.#length))
      throw new TypeError('tree-sitter-md: presentation source must match the current document length')
    return this.#snapshot(input, source)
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
  /** Resolved link targets intersecting `[from, to)` without scanning outside the requested range. */
  linkTargets(from, to) {
    const handle = this.#active()
    if (!Number.isSafeInteger(from) || !Number.isSafeInteger(to) || from < 0 || to < 0) {
      throw new TypeError('tree-sitter-md: linkTargets requires non-negative UTF-16 integer bounds')
    }
    const end = Math.min(to, this.#length)
    if (from >= end) return []
    const count = wasm.tsmd_link_targets(handle, from, end) >>> 0
    if (count === 0) return []
    const spansPtr = wasm.tsmd_link_spans(handle) >>> 0
    const urlsPtr = wasm.tsmd_link_urls(handle) >>> 0
    const urlsLen = wasm.tsmd_link_urls_len(handle) >>> 0
    const memory = heap().buffer
    const spansBytes = count * 24
    if (spansPtr > memory.byteLength - spansBytes || urlsPtr > memory.byteLength - urlsLen) {
      throw new TypeError('tree-sitter-md: invalid link target buffer')
    }
    const spans = new Uint32Array(memory, spansPtr, count * 6)
    const mustCopy =
      memory.resizable ||
      (typeof SharedArrayBuffer !== 'undefined' && memory instanceof SharedArrayBuffer)
    let urlBytes = urlsLen ? new Uint8Array(memory, urlsPtr, urlsLen) : null
    if (urlBytes && mustCopy) urlBytes = urlBytes.slice()
    const result = new Array(count)
    for (let i = 0; i < count; i++) {
      const base = i * 6
      const urlOff = spans[base + 4]
      const urlLen = spans[base + 5]
      if (urlOff > urlsLen || urlLen > urlsLen - urlOff) {
        throw new TypeError('tree-sitter-md: invalid link target URL span')
      }
      const url = urlLen && urlBytes ? urlDecoder.decode(urlBytes.subarray(urlOff, urlOff + urlLen)) : ''
      result[i] = {
        start: spans[base],
        end: spans[base + 1],
        labelStart: spans[base + 2],
        labelEnd: spans[base + 3],
        url,
      }
    }
    return result
  }
  rowStart(row) {
    return wasm.tsmd_row_start(this.#active(), row)
  }
  get lineCount() {
    return wasm.tsmd_line_count(this.#active())
  }
  /** Cumulative native incremental-maintenance counters for diagnostics and tests. */
  stats() {
    const data = read(this.#active(), wasm.tsmd_stats(this.#handle))
    return {
      unitsMoved: data[0] ?? 0,
      linesShifted: data[1] ?? 0,
      refRebuilds: data[2] ?? 0,
      fmScans: data[3] ?? 0,
      defsVisited: data[4] ?? 0,
    }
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
