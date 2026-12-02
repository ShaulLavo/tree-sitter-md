import assert from 'node:assert/strict'
import type { MarkdownDocument } from '../../js/index.js'
import type { SemanticBlock, SemanticListItem } from '../../js/semantic.js'

function cleanItem(item: SemanticListItem): SemanticListItem {
  return { ...item, children: cleanDefinitions(item.children) }
}

function cleanBlock(block: SemanticBlock): SemanticBlock {
  if (block.type === 'quote') return { ...block, children: cleanDefinitions(block.children) }
  if (block.type === 'list') return { ...block, items: block.items.map(cleanItem) }
  return block
}

export function cleanDefinitions(blocks: readonly SemanticBlock[]): SemanticBlock[] {
  return blocks.filter(block => block.type !== 'definition').map(cleanBlock)
}

export function documentState(document: MarkdownDocument, source: string) {
  const { revision: _semanticRevision, ...semantics } = document.semantics()
  const { revision: _openRevision, ...open } = document.presentation({ input: 'open' })
  const { revision: _endedRevision, ...ended } = document.presentation({ input: 'ended' })
  assert.equal(open.source, source)
  assert.equal(ended.source, source)
  return {
    semantics,
    open,
    ended,
    decorations: Array.from(document.decorations(0, source.length)),
    highlights: Array.from(document.highlights(0, source.length)),
    folds: Array.from(document.folds(0, source.length)),
    injections: Array.from(document.injections(0, source.length)),
  }
}
