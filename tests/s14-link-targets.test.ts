import assert from 'node:assert/strict'
import { test } from 'node:test'
import { CAPTURES, init, Kind, MarkdownDocument, type LinkTarget } from '../js/index.js'
import type { SemanticBlock, SemanticInline } from '../js/semantic.js'

await init()

type SemanticLinkRecord = {
  readonly start: number
  readonly end: number
  readonly url: string
  readonly sourceUrl?: string
}

type SemanticTableRow = { readonly cells: readonly { readonly children: readonly SemanticInline[] }[] }

function visitSemanticInlines(inlines: readonly SemanticInline[], found: SemanticLinkRecord[]): void {
  for (const node of inlines) {
    if (node.type === 'link') {
      found.push({
        start: node.range.start,
        end: node.range.end,
        url: node.url,
        sourceUrl: 'sourceUrl' in node ? node.sourceUrl : undefined,
      })
    }
    if ('children' in node && Array.isArray(node.children)) {
      visitSemanticInlines(node.children as readonly SemanticInline[], found)
    }
  }
}

function visitSemanticTable(rows: readonly SemanticTableRow[], found: SemanticLinkRecord[]): void {
  for (const row of rows) {
    for (const cell of row.cells) visitSemanticInlines(cell.children, found)
  }
}

function visitSemanticBlocks(list: readonly SemanticBlock[], found: SemanticLinkRecord[]): void {
  for (const block of list) {
    if (block.type === 'paragraph' || block.type === 'heading') {
      visitSemanticInlines(block.children, found)
    } else if (block.type === 'quote' || block.type === 'footnoteDefinition') {
      visitSemanticBlocks(block.children, found)
    } else if (block.type === 'list') {
      for (const item of block.items) visitSemanticBlocks(item.children, found)
    } else if (block.type === 'table') {
      visitSemanticTable(block.rows, found)
    }
  }
}

function collectSemanticLinks(blocks: readonly SemanticBlock[]): SemanticLinkRecord[] {
  const found: SemanticLinkRecord[] = []
  visitSemanticBlocks(blocks, found)
  return found
}

function hasHighlightCapture(hl: Uint32Array, start: number, end: number, captureId: number): boolean {
  for (let i = 0; i < hl.length; i += 3) {
    if (hl[i] === start && hl[i + 1] === end && hl[i + 2] === captureId) return true
  }
  return false
}

function decorationsByKind(records: Uint32Array, kind: number): { start: number; end: number }[] {
  const out: { start: number; end: number }[] = []
  for (let i = 0; i < records.length; i += 4) {
    if (records[i + 2] === kind) out.push({ start: records[i], end: records[i + 1] })
  }
  return out
}

function assertLinksMatchSemantics(doc: MarkdownDocument, text: string): LinkTarget[] {
  const targets = doc.linkTargets(0, text.length)
  const expected = collectSemanticLinks(doc.semantics().root.children)
  assert.deepEqual(
    targets.map(({ start, end, url }) => ({ start, end, url })),
    expected.map(({ start, end, url }) => ({ start, end, url })),
  )
  return targets
}

test('linkTargets resolves all native link producers, label spans, Kind.LinkText, and preserves URL highlights', () => {
  const text = [
    'Inline [hello](https://example.com/a?x=1&amp;y=2) and [](https://example.com/empty).',
    'Escaped [esc](<https://example.com/a b/c\\(d\\)>).',
    'Refs: [full][r1], [r1][], [dup], ![img](https://img.example/a.png), [![alt](img.png)](https://wrap.example).',
    'Angles: <https://angle.example/p> and <user@angle.example>.',
    'GFM tokenizer: https://tok.example/?a=1&amp;b=2 and www.tok.example/path.',
    'GFM fallback: alice@example.com, (www.fallback.example/a), and **https://example.test/a\\*b**.',
    '> > Nested [quote][r1] and www.quote.example',
    '- List [item](https://item.example)',
    '| Header |',
    '| --- |',
    '| [cell][r1] and bob@table.example |',
    '# Heading [hd][r1]',
    '',
    '[r1]: https://ref.example/one',
    '[dup]: https://ref.example/first',
    '[dup]: https://ref.example/second',
    '',
  ].join('\n')

  const doc = new MarkdownDocument({ gfm: true })
  try {
    doc.setText(text)
    const targets = assertLinksMatchSemantics(doc, text)

    const byLabel = (snippet: string) => {
      const hit = targets.find((t) => text.slice(t.start, t.end) === snippet)
      assert.ok(hit, `expected link target for ${snippet}`)
      return hit
    }

    // Inline link with entity decoding
    const inlineHit = byLabel('[hello](https://example.com/a?x=1&amp;y=2)')
    assert.equal(text.slice(inlineHit.labelStart, inlineHit.labelEnd), 'hello')
    assert.equal(inlineHit.url, 'https://example.com/a?x=1&y=2')

    // Empty-label link
    const emptyHit = byLabel('[](https://example.com/empty)')
    assert.equal(emptyHit.labelStart, emptyHit.labelEnd)
    assert.equal(emptyHit.url, 'https://example.com/empty')

    // Angle-bracket destination with spaces & escaped parens (matches semantics() url)
    const escHit = byLabel('[esc](<https://example.com/a b/c\\(d\\)>)')
    assert.equal(text.slice(escHit.labelStart, escHit.labelEnd), 'esc')
    assert.equal(escHit.url, 'https://example.com/a b/c(d)')

    // Reference links & first-definition precedence
    assert.equal(byLabel('[full][r1]').url, 'https://ref.example/one')
    assert.equal(byLabel('[r1][]').url, 'https://ref.example/one')
    assert.equal(byLabel('[dup]').url, 'https://ref.example/first')

    // Plain image is excluded; link wrapping an image is included with image source as label
    assert.equal(targets.some((t) => t.url === 'https://img.example/a.png'), false)
    const wrapHit = byLabel('[![alt](img.png)](https://wrap.example)')
    assert.equal(text.slice(wrapHit.labelStart, wrapHit.labelEnd), '![alt](img.png)')
    assert.equal(wrapHit.url, 'https://wrap.example')

    // Angle-bracket autolinks: inner label excludes '<' and '>'
    const angleUrl = byLabel('<https://angle.example/p>')
    assert.equal(text.slice(angleUrl.labelStart, angleUrl.labelEnd), 'https://angle.example/p')
    assert.equal(angleUrl.url, 'https://angle.example/p')
    const angleMail = byLabel('<user@angle.example>')
    assert.equal(text.slice(angleMail.labelStart, angleMail.labelEnd), 'user@angle.example')
    assert.equal(angleMail.url, 'mailto:user@angle.example')

    // Tokenizer GFM autolinks: whole-span label + canonical http:// + entity decoding
    const tokUrl = byLabel('https://tok.example/?a=1&amp;b=2')
    assert.equal(tokUrl.labelStart, tokUrl.start)
    assert.equal(tokUrl.labelEnd, tokUrl.end)
    assert.equal(tokUrl.url, 'https://tok.example/?a=1&b=2')
    const tokWww = byLabel('www.tok.example/path')
    assert.equal(tokWww.labelStart, tokWww.start)
    assert.equal(tokWww.labelEnd, tokWww.end)
    assert.equal(tokWww.url, 'http://www.tok.example/path')

    // Text-fallback GFM autolinks: email mailto:, www. http://, escaped punctuation inside emphasis
    const mailHit = byLabel('alice@example.com')
    assert.equal(mailHit.labelStart, mailHit.start)
    assert.equal(mailHit.labelEnd, mailHit.end)
    assert.equal(mailHit.url, 'mailto:alice@example.com')
    const fbWww = byLabel('www.fallback.example/a')
    assert.equal(fbWww.labelStart, fbWww.start)
    assert.equal(fbWww.labelEnd, fbWww.end)
    assert.equal(fbWww.url, 'http://www.fallback.example/a')
    const fbEsc = byLabel('https://example.test/a\\*b')
    assert.equal(fbEsc.url, 'https://example.test/a\\*b')

    // Nested blockquote, list, pipe table, heading
    assert.equal(byLabel('[quote][r1]').url, 'https://ref.example/one')
    assert.equal(byLabel('www.quote.example').url, 'http://www.quote.example')
    assert.equal(byLabel('[item](https://item.example)').url, 'https://item.example')
    assert.equal(byLabel('[cell][r1]').url, 'https://ref.example/one')
    assert.equal(byLabel('bob@table.example').url, 'mailto:bob@table.example')
    assert.equal(byLabel('[hd][r1]').url, 'https://ref.example/one')

    // Both tokenizer and text-fallback GFM autolinks emit whole-span Kind.LinkText decorations
    const decs = doc.decorations(0, text.length)
    const linkTexts = decorationsByKind(decs, Kind.LinkText)
    for (const hit of [tokUrl, tokWww, mailHit, fbWww, angleUrl, angleMail]) {
      assert.ok(
        linkTexts.some((span) => span.start === hit.labelStart && span.end === hit.labelEnd),
        `expected Kind.LinkText for ${text.slice(hit.start, hit.end)}`,
      )
    }

    // Bare GFM and angle-bracket autolinks keep their URL highlight capture (text.uri)
    const hl = doc.highlights(0, text.length)
    const urlCaptureId = CAPTURES.indexOf('text.uri')
    for (const hit of [tokUrl, tokWww, mailHit, fbWww, angleUrl, angleMail]) {
      assert.ok(
        hasHighlightCapture(hl, hit.start, hit.end, urlCaptureId),
        `expected text.uri capture for ${text.slice(hit.start, hit.end)}`,
      )
    }
  } finally {
    doc.dispose()
  }
})

test('linkTargets handles gfm: false disabled task items and remote definition edits via e->deps', () => {
  const body = 'First [target][off] and second [keep](https://keep.example).\n\n'
  const filler = 'Plain filler paragraph with no links at all.\n\n'.repeat(400)
  const defLine = '[off]: https://example.com/v1\n'
  let text = `${body}${filler}${defLine}`

  const doc = new MarkdownDocument({ gfm: true })
  try {
    doc.setText(text)
    const viewportEnd = body.length
    const before = doc.linkTargets(0, viewportEnd)
    assert.deepEqual(
      before.map((t) => t.url),
      ['https://example.com/v1', 'https://keep.example'],
    )

    // Edit an unrelated filler line: 0 ref rebuilds and cached link targets stay valid.
    const statsBefore = doc.stats()
    const mid = body.length + 10
    doc.edit(mid, mid, 'Z')
    text = `${text.slice(0, mid)}Z${text.slice(mid)}`
    assert.equal(doc.stats().refRebuilds, statsBefore.refRebuilds)
    assert.deepEqual(
      doc.linkTargets(0, viewportEnd).map((t) => t.url),
      ['https://example.com/v1', 'https://keep.example'],
    )

    // Edit the off-screen definition at the bottom: e->deps invalidates the top paragraph cache.
    const v1At = text.lastIndexOf('/v1')
    doc.edit(v1At, v1At + 3, '/v2')
    text = `${text.slice(0, v1At)}/v2${text.slice(v1At + 3)}`
    assert.equal(doc.stats().refRebuilds, statsBefore.refRebuilds + 1)
    assert.deepEqual(
      doc.linkTargets(0, viewportEnd).map((t) => t.url),
      ['https://example.com/v2', 'https://keep.example'],
    )
  } finally {
    doc.dispose()
  }

  // Under gfm: false, a task marker [x] resolves as a shortcut reference link.
  const cmDoc = new MarkdownDocument({ gfm: false })
  try {
    const cmText = '- [x] item\n\n[x]: https://cm.example/task\n'
    cmDoc.setText(cmText)
    const cmTargets = assertLinksMatchSemantics(cmDoc, cmText)
    assert.equal(cmTargets.length, 1)
    assert.equal(cmTargets[0].url, 'https://cm.example/task')
    assert.equal(cmText.slice(cmTargets[0].start, cmTargets[0].end), '[x]')
    assert.equal(cmText.slice(cmTargets[0].labelStart, cmTargets[0].labelEnd), 'x')

    // Even a tight range intersecting only the task marker finds it via emit_skipped_task_paragraph.
    const tight = cmDoc.linkTargets(2, 5)
    assert.equal(tight.length, 1)
    assert.equal(tight[0].url, 'https://cm.example/task')
  } finally {
    cmDoc.dispose()
  }
})

test('linkTargets strictly scopes to [from, to), validates bounds, and stays O(viewport) as doc grows 10x', () => {
  const para = 'Alpha [one](https://one.example) beta [two](https://two.example) gamma [three](https://three.example).\n'
  const doc = new MarkdownDocument({ gfm: true })
  try {
    doc.setText(para)
    const twoStart = para.indexOf('[two]')
    const twoEnd = para.indexOf(')', twoStart) + 1

    // Strictly within [twoStart, twoEnd): excludes [one] before and [three] after in the same paragraph.
    const midOnly = doc.linkTargets(twoStart, twoEnd)
    assert.deepEqual(
      midOnly.map((t) => t.url),
      ['https://two.example'],
    )
    assert.deepEqual(doc.linkTargets(twoStart, twoStart), [])
    assert.deepEqual(doc.linkTargets(twoEnd, twoStart), [])
    assert.deepEqual(
      doc.linkTargets(0, para.length + 1000).map((t) => t.url),
      ['https://one.example', 'https://two.example', 'https://three.example'],
    )

    assert.throws(() => doc.linkTargets(-1, 5), TypeError)
    assert.throws(() => doc.linkTargets(0, -1), TypeError)
    assert.throws(() => doc.linkTargets(Number.NaN, 5), TypeError)
    assert.throws(() => doc.linkTargets(0, 1.5), TypeError)

    // O(viewport) scaling: unrelated links far below the viewport are never returned or scanned.
    const top = 'Top [v](https://viewport.example) and [r][far].\n\n'
    const unrelatedChunk = 'Unrelated [off](https://offscreen.example) and www.offscreen.example.\n\n'
    const smallDoc = `${top}${unrelatedChunk.repeat(200)}[far]: https://far.example\n`
    const largeDoc = `${top}${unrelatedChunk.repeat(2000)}[far]: https://far.example\n`

    doc.setText(smallDoc)
    const smallTargets = doc.linkTargets(0, top.length)
    doc.setText(largeDoc)
    const largeTargets = doc.linkTargets(0, top.length)
    assert.deepEqual(largeTargets, smallTargets)
    assert.deepEqual(
      largeTargets.map((t) => t.url),
      ['https://viewport.example', 'https://far.example'],
    )
  } finally {
    doc.dispose()
  }
})

test('linkTargets preserves email vs www classification, explicit schemes, leading U+FEFF, and linear scaling', () => {
  const edgeText = [
    'www.alice@example.com',
    'Contact: www.alice@example.com and #www.alice@example.com and www.a+b@example.com',
    'Escaped www: www.a\\+b@example.com',
    'Explicit: mailto:one@example.org xmpp:two@example.org/resource mailto:www.alice@example.com',
    'User path: (www.example.com/@alice) and www.example.com/@bob and www.alice@localhost',
    'Slash-blocked email: /x_www.a@b.co_www.example.com and [/x_www.a@b.co_www.example.com]',
    'BOM url: [x](<&#xFEFF;abc>)',
  ].join('\n\n')

  const doc = new MarkdownDocument({ gfm: true })
  try {
    doc.setText(edgeText)
    const targets = assertLinksMatchSemantics(doc, edgeText)
    assert.deepEqual(
      targets.map((t) => t.url),
      [
        'mailto:www.alice@example.com',
        'mailto:www.alice@example.com',
        'mailto:www.alice@example.com',
        'mailto:www.a+b@example.com',
        'http://www.a\\+b@example.com',
        'mailto:one@example.org',
        'xmpp:two@example.org/resource',
        'mailto:www.alice@example.com',
        'http://www.example.com/@alice',
        'http://www.example.com/@bob',
        'http://www.alice@localhost',
        'http://www.a@b.co_www.example.com',
        'http://www.a@b.co_www.example.com',
        '\ufeffabc',
      ],
    )
    const semanticLinks = collectSemanticLinks(doc.semantics().root.children)
    assert.deepEqual(
      semanticLinks.slice(0, 13).map((l) => l.sourceUrl),
      [
        'mailto:www.alice@example.com',
        'mailto:www.alice@example.com',
        'mailto:www.alice@example.com',
        'mailto:www.a+b@example.com',
        'http://www.a\\+b@example.com',
        'mailto:one@example.org',
        'xmpp:two@example.org/resource',
        'mailto:www.alice@example.com',
        'http://www.example.com/@alice',
        'http://www.example.com/@bob',
        'http://www.alice@localhost',
        'http://www.a@b.co_www.example.com',
        'http://www.a@b.co_www.example.com',
      ],
    )

    // Dense fallback autolink paragraph with entity splits must stay linear.
    const dense = `[${'www.example.com/a&amp;b '.repeat(4000)}]`
    doc.setText(dense)
    const denseTargets = doc.linkTargets(0, dense.length)
    assert.equal(denseTargets.length, 4000)
    assert.equal(denseTargets[0].url, 'http://www.example.com/a&b')
    assert.equal(denseTargets[3999].url, 'http://www.example.com/a&b')

    // Single cmark text node with 8,000 plain fallback links must also stay linear.
    const singleNodeDense = `[${'www.example.com/path '.repeat(8000)}]`
    doc.setText(singleNodeDense)
    const singleNodeTargets = doc.linkTargets(0, singleNodeDense.length)
    assert.equal(singleNodeTargets.length, 8000)
    assert.equal(singleNodeTargets[0].url, 'http://www.example.com/path')
    assert.equal(singleNodeTargets[7999].url, 'http://www.example.com/path')

    // Overlapping www._ prefixes before an email must stay linear in both tokenizer and fallback.
    const overlapEmail = `${'www._'.repeat(8000)}alice@example.com`
    doc.setText(overlapEmail)
    const overlapTargets = doc.linkTargets(0, overlapEmail.length)
    assert.equal(overlapTargets.length, 1)
    assert.equal(overlapTargets[0].url, `mailto:${overlapEmail}`)

    const overlapBracket = `[${overlapEmail}]`
    doc.setText(overlapBracket)
    const overlapBracketTargets = doc.linkTargets(0, overlapBracket.length)
    assert.equal(overlapBracketTargets.length, 1)
    assert.equal(overlapBracketTargets[0].url, `mailto:${overlapEmail}`)
  } finally {
    doc.dispose()
  }
})
