export { Kind, CAPTURES } from './constants.js'
export type { Alignment, SemanticRange, SemanticInline, SemanticBlock, SemanticListItem,
  SemanticTableCell, SemanticTableRow, SemanticRoot, SemanticSnapshot, SemanticCapabilities,
  PresentationInput, PresentationInline, PresentationBlock, PresentationListItem,
  PresentationTableCell, PresentationTableRow, PresentationRoot, PresentationSnapshot,
  PresentationProvisional, PresentationSuppressed, PresentationReference } from './semantic.js'

import type { Language } from 'web-tree-sitter'
import type { PresentationInput, PresentationSnapshot, SemanticSnapshot } from './semantic.js'

export type WasmSource = URL | string | Response | Promise<Response> | ArrayBuffer | ArrayBufferView | WebAssembly.Module
export type GrammarSource = URL | string | Response | Promise<Response> | ArrayBuffer | ArrayBufferView | Language

export interface TextSplice {
  readonly start: number
  readonly oldEnd: number
  readonly inserted: string
}

export interface LinkTarget {
  readonly start: number
  readonly end: number
  readonly labelStart: number
  readonly labelEnd: number
  readonly url: string
}

export interface DocumentStats {
  readonly unitsMoved: number
  readonly linesShifted: number
  readonly refRebuilds: number
  readonly fmScans: number
  readonly defsVisited: number
}

export declare function init(options?: {
  /** The block grammar, tree-sitter-markdown.wasm, or a Language already loaded by tree-sitter-x (ABI >= 15, version >= 0.2.0). */
  grammar?: GrammarSource
  /** Opt in to loading the derived `$$` math grammar during `init()`. Defaults to false. */
  math?: boolean
  /** The math block grammar, tree-sitter-markdown-math.wasm, selected for math-enabled documents (ABI >= 15, version >= 0.2.0). */
  mathGrammar?: GrammarSource
  /** @deprecated Renamed to `mathGrammar`. Removed in the next release (ABI >= 15, version >= 0.2.0). */
  chatGrammar?: GrammarSource
  /** The resolver, tree-sitter-md.wasm, loaded as a tree-sitter-x extension. */
  resolver?: WasmSource
}): Promise<void>

export declare function initMath(mathGrammar?: GrammarSource): Promise<void>
export declare function memoryBytes(): number

export declare class MarkdownDocument {
  constructor(options?: { gfm?: boolean; frontmatter?: boolean; cjk?: boolean; math?: boolean })
  setText(text: string): void
  edit(start: number, oldEnd: number, inserted: string): void
  editBatch(edits: readonly TextSplice[]): void
  sourceSlice(from: number, to: number): string
  reparse(): void
  semantics(): SemanticSnapshot
  presentation<Input extends PresentationInput>(options: {
    readonly input: Input
    readonly source?: string
  }): PresentationSnapshot<Input>
  decorations(from: number, to: number): Uint32Array
  decorationsForRows(fromRow: number, toRow: number): Uint32Array
  highlights(from: number, to: number): Uint32Array
  folds(from: number, to: number): Uint32Array
  injections(from: number, to: number): Uint32Array
  linkTargets(from: number, to: number): LinkTarget[]
  rowStart(row: number): number
  readonly lineCount: number
  stats(): DocumentStats
  dispose(): void
}
