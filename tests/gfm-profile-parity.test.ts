import assert from 'node:assert/strict'
import { execFileSync } from 'node:child_process'
import { test } from 'node:test'
import { init, Kind, MarkdownDocument } from '../js/index.js'

await init({ math: true })

type RecordItem = {
  readonly start: number
  readonly end: number
  readonly kind: number
  readonly extra: number
}

function readRecordsRange(doc: MarkdownDocument, from: number, to: number): RecordItem[] {
  const data = doc.decorations(from, to)
  const out: RecordItem[] = []
  for (let i = 0; i < data.length; i += 4) {
    out.push({
      start: data[i],
      end: data[i + 1],
      kind: data[i + 2],
      extra: data[i + 3],
    })
  }
  return out
}

function readRecords(doc: MarkdownDocument, length: number): RecordItem[] {
  return readRecordsRange(doc, 0, length)
}

function readFolds(doc: MarkdownDocument, length: number): Array<[number, number]> {
  const data = doc.folds(0, length)
  const out: Array<[number, number]> = []
  for (let i = 0; i < data.length; i += 2) out.push([data[i], data[i + 1]])
  return out
}

function readAll(doc: MarkdownDocument, source: string) {
  const { revision: _s, ...semantics } = doc.semantics()
  const { revision: _o, ...open } = doc.presentation({ input: 'open' })
  const { revision: _e, ...ended } = doc.presentation({ input: 'ended' })
  return {
    records: readRecords(doc, source.length),
    folds: readFolds(doc, source.length),
    semantics,
    open,
    ended,
  }
}

function walkSemantic(node: unknown): Array<Record<string, unknown>> {
  if (!node || typeof node !== 'object' || Array.isArray(node)) return []
  const record = node as Record<string, unknown>
  const children = ['children', 'items', 'rows', 'cells'].flatMap((key) =>
    Array.isArray(record[key]) ? record[key] : [],
  )
  return [record].concat(children.flatMap(walkSemantic))
}

function textValues(node: unknown): string {
  return walkSemantic(node)
    .filter((entry) => entry.type === 'text' && typeof entry.value === 'string')
    .map((entry) => entry.value as string)
    .join('')
}

function slicesOfKind(raw: Uint32Array, source: string, kind: number): string[] {
  const out: string[] = []
  for (let i = 0; i < raw.length; i += 4) {
    if (raw[i + 2] === kind) out.push(source.slice(raw[i], raw[i + 1]))
  }
  return out
}

function assertPipeTableDegradation(source: string): void {
  const gfmDoc = new MarkdownDocument({ gfm: true })
  const cmDoc = new MarkdownDocument({ gfm: false })
  try {
    gfmDoc.setText(source)
    cmDoc.setText(source)
    const gfm = readAll(gfmDoc, source)
    const cm = readAll(cmDoc, source)

    assert.equal(gfm.records.filter((r) => r.kind === Kind.Table).length, 1)
    assert.equal(gfm.records.filter((r) => r.kind === Kind.TableDelimiterRow).length, 1)
    // Root section + pipe_table fold under GFM; only root section fold when GFM is disabled.
    assert.equal(gfm.folds.length, 2)
    assert.deepEqual(
      gfm.semantics.root.children.map((c) => c.type),
      ['table'],
    )

    assert.equal(cm.records.filter((r) => r.kind === Kind.Table).length, 0)
    assert.equal(cm.records.filter((r) => r.kind === Kind.TableDelimiterRow).length, 0)
    assert.equal(cm.folds.length, 1)
    assert.equal(cm.records.filter((r) => r.kind === Kind.Paragraph).length, 1)
    assert.deepEqual(
      cm.semantics.root.children.map((c) => c.type),
      ['paragraph'],
    )
    assert.deepEqual(cm.open.root, cm.semantics.root)
    assert.deepEqual(cm.ended.root, cm.semantics.root)

    if (!source.includes('*b*')) return
    assert.deepEqual(
      cm.records.filter((r) => r.kind === Kind.Emphasis).map((r) => source.slice(r.start, r.end)),
      ['*b*', '*extra*'],
    )
    assert.deepEqual(
      cm.records.filter((r) => r.kind === Kind.Link).map((r) => source.slice(r.start, r.end)),
      ['[c](/u)', '[d](/v)'],
    )
    // Under GFM, editor records decorate every authored cell (matching mdast), while
    // semantic table rows normalize to the 3 delimiter columns.
    assert.deepEqual(
      gfm.records.filter((r) => r.kind === Kind.Emphasis).map((r) => source.slice(r.start, r.end)),
      ['*b*', '*extra*'],
    )
    assert.equal(
      walkSemantic(gfm.semantics.root).filter((n) => n.type === 'emphasis').length,
      1,
    )
  } finally {
    gfmDoc.dispose()
    cmDoc.dispose()
  }
}

test('gfm: false degrades pipe tables to paragraphs across decorations, folds, semantics, and presentation', () => {
  const cases = [
    'a|b\n-|-\n',
    'a | *b* | [c](/u)\n---|---|---\n1 \\| 2 | **x** | [d](/v) | *extra*\nshort',
  ]
  for (const source of cases) assertPipeTableDegradation(source)
})

test('pipe table cell splitting handles escaped pipes and trailing pipes consistently in records and semantics', () => {
  const source = '| `a\\|b` | *c\\|d* |\n| --- | ---: |\n| x \\| y | **z** | *ignored* |\n| solo |'
  const doc = new MarkdownDocument({ gfm: true })
  try {
    doc.setText(source)
    const state = readAll(doc, source)
    const tableRecord = state.records.find((r) => r.kind === Kind.Table)
    assert.ok(tableRecord)
    assert.equal(tableRecord.extra & 255, 2)
    assert.equal((tableRecord.extra >>> 8) & 3, 0)
    assert.equal((tableRecord.extra >>> 10) & 3, 3)

    assert.deepEqual(
      state.records.filter((r) => r.kind === Kind.CodeSpan).map((r) => source.slice(r.start, r.end)),
      ['`a\\|b`'],
    )
    assert.deepEqual(
      state.records.filter((r) => r.kind === Kind.Emphasis).map((r) => source.slice(r.start, r.end)),
      ['*c\\|d*', '*ignored*'],
    )
    assert.deepEqual(
      state.records.filter((r) => r.kind === Kind.Strong).map((r) => source.slice(r.start, r.end)),
      ['**z**'],
    )
    const semTable = state.semantics.root.children[0]
    assert.equal(semTable.type, 'table')
    assert.deepEqual(semTable.align, [null, 'right'])
    assert.equal(semTable.rows.length, 3)
    assert.equal(walkSemantic(semTable).filter((n) => n.type === 'code').length, 1)
    assert.equal(walkSemantic(semTable).filter((n) => n.type === 'emphasis').length, 1)
  } finally {
    doc.dispose()
  }
})

test('disabled GFM pipe table inside blockquote strips continuation prefixes cleanly in records and semantics', () => {
  const source = '> a | *b*\n> --- | ---\n> c | [link](/u)'
  const gfmDoc = new MarkdownDocument({ gfm: true })
  const cmDoc = new MarkdownDocument({ gfm: false })
  try {
    gfmDoc.setText(source)
    cmDoc.setText(source)
    const gfm = readAll(gfmDoc, source)
    const cm = readAll(cmDoc, source)

    assert.equal(gfm.records.filter((r) => r.kind === Kind.Table).length, 1)
    assert.equal(gfm.folds.length, 3) // section + blockquote + table

    assert.equal(cm.records.filter((r) => r.kind === Kind.Table).length, 0)
    assert.equal(cm.records.filter((r) => r.kind === Kind.TableDelimiterRow).length, 0)
    assert.equal(cm.records.filter((r) => r.kind === Kind.Paragraph).length, 1)
    assert.equal(cm.records.filter((r) => r.kind === Kind.QuoteMark).length, 3)
    assert.deepEqual(
      cm.records.filter((r) => r.kind === Kind.Emphasis).map((r) => source.slice(r.start, r.end)),
      ['*b*'],
    )
    assert.deepEqual(
      cm.records.filter((r) => r.kind === Kind.Link).map((r) => source.slice(r.start, r.end)),
      ['[link](/u)'],
    )
    assert.equal(cm.folds.length, 2) // section + blockquote only, no table fold
    assert.equal(cm.semantics.root.children[0].type, 'quote')
    const para = cm.semantics.root.children[0].children[0]
    assert.equal(para.type, 'paragraph')
    assert.ok(!textValues(para).includes('>'), `unexpected quote continuation in ${textValues(para)}`)

    // Single-dash delimiter `- | -` starts a CommonMark bullet list when GFM tables are disabled
    const bulletSource = '> a | *b*\n> - | -\n> c | [link](/u)'
    gfmDoc.setText(bulletSource)
    cmDoc.setText(bulletSource)
    assert.equal(readAll(gfmDoc, bulletSource).semantics.root.children[0].children[0].type, 'table')
    assert.deepEqual(
      readAll(cmDoc, bulletSource).semantics.root.children[0].children.map((c) => c.type),
      ['paragraph', 'list'],
    )
  } finally {
    gfmDoc.dispose()
    cmDoc.dispose()
  }
})

test('task items with content honor gfm flag and avoid leaf cache collisions under gfm: false', () => {
  const source = '- [x] same\n- [ ] same\n- same\n\n[x]: /u'
  const gfmDoc = new MarkdownDocument({ gfm: true })
  const cmDoc = new MarkdownDocument({ gfm: false })
  try {
    gfmDoc.setText(source)
    cmDoc.setText(source)
    const gfm = readAll(gfmDoc, source)
    const cm = readAll(cmDoc, source)

    assert.deepEqual(
      gfm.records
        .filter((r) => r.kind === Kind.Task)
        .map((r) => [source.slice(r.start, r.end), r.extra]),
      [
        ['[x]', 1],
        ['[ ]', 0],
      ],
    )
    assert.equal(gfm.records.filter((r) => r.kind === Kind.Link).length, 0)

    assert.equal(cm.records.filter((r) => r.kind === Kind.Task).length, 0)
    assert.deepEqual(
      cm.records
        .filter((r) => r.kind === Kind.Paragraph)
        .map((r) => source.slice(r.start, r.end)),
      ['[x] same', '[ ] same', 'same'],
    )
    assert.deepEqual(
      cm.records.filter((r) => r.kind === Kind.Link).map((r) => source.slice(r.start, r.end)),
      ['[x]'],
    )
    assert.deepEqual(
      walkSemantic(cm.semantics.root)
        .filter((n) => n.type === 'listItem')
        .map((n) => n.checked),
      [null, null, null],
    )
    assert.deepEqual(
      walkSemantic(cm.semantics.root)
        .filter((n) => n.type === 'link')
        .map((n) => n.url),
      ['/u'],
    )
  } finally {
    gfmDoc.dispose()
    cmDoc.dispose()
  }
})

function assertStandaloneTaskItem(gfm: boolean, source: string): void {
  const doc = new MarkdownDocument({ gfm })
  try {
    doc.setText(source)
    const state = readAll(doc, source)
    assert.equal(state.records.filter((r) => r.kind === Kind.Task).length, 0, `${gfm}:${source}`)
    const paragraphs = state.records.filter((r) => r.kind === Kind.Paragraph)
    assert.ok(paragraphs.length >= 1, `${gfm}:${source}`)
    assert.deepEqual([paragraphs[0].start, paragraphs[0].end], [2, 5])
    const listItems = walkSemantic(state.semantics.root).filter((n) => n.type === 'listItem')
    assert.deepEqual(
      listItems.map((n) => n.checked),
      [null],
    )
    const expectedLinks = source.includes('[x]: /u') ? ['[x]'] : []
    assert.deepEqual(
      state.records.filter((r) => r.kind === Kind.Link).map((r) => source.slice(r.start, r.end)),
      expectedLinks,
    )
    assert.deepEqual(state.ended.root, state.semantics.root)
    if (!gfm || source.includes('\n')) assert.deepEqual(state.open.root, state.semantics.root)
  } finally {
    doc.dispose()
  }
}

test('standalone marker-only task items emit literal paragraph and zero Task records under both profiles', () => {
  const sources = [
    '- [x]',
    '- [ ]',
    '- [x]\n\n  later',
    '- [x]\r\n\r\n  later',
    '- [x]\r\r  later',
    '- [x]\n\n[x]: /u',
  ]
  for (const gfm of [false, true]) {
    for (const source of sources) assertStandaloneTaskItem(gfm, source)
  }
})

test('empty leading table cell on a fresh document does not crash in decorations or semantics', () => {
  const source = '| | b |\n|---|---|\n| | *c* |'
  const doc = new MarkdownDocument({ gfm: true })
  try {
    doc.setText(source)
    const state = readAll(doc, source)
    assert.equal(state.records.filter((r) => r.kind === Kind.Table).length, 1)
    assert.deepEqual(
      state.records.filter((r) => r.kind === Kind.Emphasis).map((r) => source.slice(r.start, r.end)),
      ['*c*'],
    )
    assert.equal(state.semantics.root.children[0].type, 'table')
  } finally {
    doc.dispose()
  }
})

function assertTaskPrefixQuery(source: string): void {
  const doc = new MarkdownDocument({ gfm: false })
  try {
    doc.setText(source)
    const row0 = doc.decorationsForRows(0, 1)
    assert.deepEqual(slicesOfKind(row0, source, Kind.Link), ['[x]'], source)
    assert.equal(slicesOfKind(row0, source, Kind.Paragraph).length, 1, source)

    // Partial prefix ending right after `[x]` before the paragraph starts.
    const prefix = doc.decorations(0, 5)
    assert.deepEqual(slicesOfKind(prefix, source, Kind.Link), ['[x]'], source)

    // Query wholly inside the whitespace gap between `[x]` and `item`.
    const gapEnd = source.startsWith('- [x] ') ? 6 : 8
    const gap = doc.decorations(5, gapEnd)
    assert.deepEqual(slicesOfKind(gap, source, Kind.Link), ['[x]'], source)
    assert.equal(slicesOfKind(gap, source, Kind.Paragraph).length, 1, source)

    // Full-document query emits each paragraph and link exactly once.
    const full = readRecords(doc, source.length)
    assert.equal(full.filter((r) => r.kind === Kind.Paragraph).length, 1, source)
    assert.equal(full.filter((r) => r.kind === Kind.Link).length, 1, source)
  } finally {
    doc.dispose()
  }
}

test('first-row decoration query under gfm: false preserves literal task marker links without duplicating records', () => {
  for (const source of [
    '- [x]\n  item\n\n[x]: /u',
    '- [x]\r\n  item\r\n\r\n[x]: /u',
    '- [x]\r  item\r\r[x]: /u',
    '- [x] item\n\n[x]: /u',
  ]) {
    assertTaskPrefixQuery(source)
  }
})

test('disabled GFM pipe table merges non-blank indented continuation into one paragraph', () => {
  const source = 'a | b\n--- | ---\n    *continued*\n'
  const gfmDoc = new MarkdownDocument({ gfm: true })
  const cmDoc = new MarkdownDocument({ gfm: false })
  try {
    gfmDoc.setText(source)
    cmDoc.setText(source)
    const gfm = readAll(gfmDoc, source)
    const cm = readAll(cmDoc, source)

    assert.deepEqual(
      gfm.semantics.root.children.map((c) => c.type),
      ['table', 'code'],
    )
    assert.equal(gfm.records.filter((r) => r.kind === Kind.Table).length, 1)
    assert.equal(gfm.records.filter((r) => r.kind === Kind.CodeBlock).length, 1)
    assert.equal(gfm.records.filter((r) => r.kind === Kind.Emphasis).length, 0)

    assert.deepEqual(
      cm.semantics.root.children.map((c) => c.type),
      ['paragraph'],
    )
    assert.equal(
      walkSemantic(cm.semantics.root).filter((n) => n.type === 'emphasis').length,
      1,
    )
    assert.equal(cm.records.filter((r) => r.kind === Kind.CodeBlock).length, 0)
    assert.equal(cm.records.filter((r) => r.kind === Kind.Paragraph).length, 1)
    assert.deepEqual(
      cm.records.filter((r) => r.kind === Kind.Emphasis).map((r) => source.slice(r.start, r.end)),
      ['*continued*'],
    )
    // Partial query landing strictly inside the merged indented line still emits the paragraph.
    const partial = cmDoc.decorations(16, source.length)
    const partialEm: string[] = []
    for (let i = 0; i < partial.length; i += 4) {
      if (partial[i + 2] === Kind.Emphasis) partialEm.push(source.slice(partial[i], partial[i + 1]))
    }
    assert.deepEqual(partialEm, ['*continued*'])
  } finally {
    gfmDoc.dispose()
    cmDoc.dispose()
  }
})

test('disabled GFM pipe table merges indented continuation and splits after a blank line', () => {
  const withMore = 'a | b\n--- | ---\n    *continued*\nmore\n'
  const withBlank = 'a | b\n--- | ---\n    *continued*\n\n    code\n'
  const quoted = '> a | b\n> --- | ---\n>     *continued*\n'

  const doc = new MarkdownDocument({ gfm: false })
  try {
    doc.setText(withMore)
    const more = readAll(doc, withMore)
    assert.deepEqual(
      more.semantics.root.children.map((c) => c.type),
      ['paragraph'],
    )
    assert.equal(more.records.filter((r) => r.kind === Kind.Paragraph).length, 1)
    assert.equal(more.records.filter((r) => r.kind === Kind.CodeBlock).length, 0)
    assert.deepEqual(
      more.records.filter((r) => r.kind === Kind.Emphasis).map((r) => withMore.slice(r.start, r.end)),
      ['*continued*'],
    )

    doc.setText(withBlank)
    const blank = readAll(doc, withBlank)
    assert.deepEqual(
      blank.semantics.root.children.map((c) => c.type),
      ['paragraph', 'code'],
    )
    assert.equal(blank.semantics.root.children[1].type, 'code')
    assert.equal(blank.semantics.root.children[1].value, 'code')
    assert.equal(blank.records.filter((r) => r.kind === Kind.Paragraph).length, 1)
    assert.equal(blank.records.filter((r) => r.kind === Kind.CodeBlock).length, 1)
    assert.deepEqual(
      blank.records.filter((r) => r.kind === Kind.Emphasis).map((r) => withBlank.slice(r.start, r.end)),
      ['*continued*'],
    )

    // Narrow query on the paragraph side of the split must NOT emit the later resumed code block.
    const leftSide = doc.decorations(20, 21)
    const leftKinds: number[] = []
    for (let i = 0; i < leftSide.length; i += 4) leftKinds.push(leftSide[i + 2])
    assert.ok(leftKinds.includes(Kind.Paragraph))
    assert.ok(!leftKinds.includes(Kind.CodeBlock))

    // Narrow query on the resumed code side of the split must NOT emit the earlier paragraph.
    const rightSide = doc.decorations(33, withBlank.length)
    const rightKinds: number[] = []
    for (let i = 0; i < rightSide.length; i += 4) rightKinds.push(rightSide[i + 2])
    assert.ok(rightKinds.includes(Kind.CodeBlock))
    assert.ok(!rightKinds.includes(Kind.Paragraph))

    doc.setText(quoted)
    const q = readAll(doc, quoted)
    assert.equal(q.semantics.root.children[0].type, 'quote')
    assert.deepEqual(
      q.semantics.root.children[0].children.map((c) => c.type),
      ['paragraph'],
    )
    assert.equal(q.records.filter((r) => r.kind === Kind.CodeBlock).length, 0)
    assert.deepEqual(
      q.records.filter((r) => r.kind === Kind.Emphasis).map((r) => quoted.slice(r.start, r.end)),
      ['*continued*'],
    )
  } finally {
    doc.dispose()
  }
})

test('split indented code after disabled GFM pipe table preserves container prefixes and list spread', () => {
  const quotedSplit = '> a | b\n> --- | ---\n>     *continued*\n>\n>     code\n'
  const quotedExtra = '> a | b\n> --- | ---\n>     *continued*\n>\n>       code2\n'
  const listSplit = '- a | b\n  --- | ---\n      *continued*\n\n      code\n'
  const listExtra = '- a | b\n  --- | ---\n      *continued*\n\n        code2\n'

  const doc = new MarkdownDocument({ gfm: false })
  try {
    for (const [src, expectedValue] of [
      [quotedSplit, 'code'],
      [quotedExtra, '  code2'],
    ] as const) {
      doc.setText(src)
      const state = readAll(doc, src)
      const quote = state.semantics.root.children[0]
      assert.equal(quote.type, 'quote')
      assert.deepEqual(
        quote.children.map((c) => c.type),
        ['paragraph', 'code'],
      )
      const code = quote.children[1]
      assert.equal(code.type, 'code')
      assert.equal(code.value, expectedValue)
      assert.equal(src.slice(code.range.start, code.range.start + 4), '    ')
      const codeRecs = state.records.filter((r) => r.kind === Kind.CodeBlock)
      assert.equal(codeRecs.length, 1)
      assert.equal(codeRecs[0].start, code.range.start)
    }

    for (const [src, expectedValue] of [
      [listSplit, 'code'],
      [listExtra, '  code2'],
    ] as const) {
      doc.setText(src)
      const state = readAll(doc, src)
      const list = state.semantics.root.children[0]
      assert.equal(list.type, 'list')
      assert.equal(list.spread, true)
      const item = list.items[0]
      assert.equal(item.spread, true)
      assert.deepEqual(
        item.children.map((c) => c.type),
        ['paragraph', 'code'],
      )
      const code = item.children[1]
      assert.equal(code.type, 'code')
      assert.equal(code.value, expectedValue)
      assert.equal(src.slice(code.range.start, code.range.start + 4), '    ')
      const codeRecs = state.records.filter((r) => r.kind === Kind.CodeBlock)
      assert.equal(codeRecs.length, 1)
      assert.equal(codeRecs[0].start, code.range.start)
    }
  } finally {
    doc.dispose()
  }
})

test('disabled GFM pipe table reclaims adjacent type 7 HTML and non-interrupting list continuations', () => {
  const cmDoc = new MarkdownDocument({ gfm: false })
  const gfmDoc = new MarkdownDocument({ gfm: true })
  try {
    // Type 7 HTML without blank line continues paragraph under gfm: false
    const htmlAdj = 'a | b\n--- | ---\n<span>\n*continued*\n'
    cmDoc.setText(htmlAdj)
    gfmDoc.setText(htmlAdj)
    const cmHtml = readAll(cmDoc, htmlAdj)
    const gfmHtml = readAll(gfmDoc, htmlAdj)
    assert.deepEqual(
      gfmHtml.semantics.root.children.map((c) => c.type),
      ['table', 'html'],
    )
    assert.deepEqual(
      cmHtml.semantics.root.children.map((c) => c.type),
      ['paragraph'],
    )
    assert.equal(cmHtml.records.filter((r) => r.kind === Kind.HtmlBlock).length, 0)
    assert.deepEqual(
      cmHtml.records.filter((r) => r.kind === Kind.Emphasis).map((r) => htmlAdj.slice(r.start, r.end)),
      ['*continued*'],
    )
    assert.equal(cmHtml.folds.length, 1) // root section only, no HTML fold
    // Narrow query inside the reclaimed type 7 HTML emits the owning paragraph
    const htmlOff = htmlAdj.indexOf('continued')
    const narrowHtml = readRecordsRange(cmDoc, htmlOff, htmlOff + 1)
    assert.equal(narrowHtml.filter((r) => r.kind === Kind.HtmlBlock).length, 0)
    assert.equal(narrowHtml.filter((r) => r.kind === Kind.Paragraph).length, 1)
    assert.equal(narrowHtml.filter((r) => r.kind === Kind.Emphasis).length, 1)

    // Type 7 HTML separated by a blank line stays an HTML block
    const htmlBlank = 'a | b\n--- | ---\n\n<span>\n*not continued*\n'
    cmDoc.setText(htmlBlank)
    const cmBlank = readAll(cmDoc, htmlBlank)
    assert.deepEqual(
      cmBlank.semantics.root.children.map((c) => c.type),
      ['paragraph', 'html'],
    )
    assert.equal(cmBlank.records.filter((r) => r.kind === Kind.HtmlBlock).length, 1)

    // Type 6 HTML (<div>) still interrupts a paragraph under CommonMark
    const htmlType6 = 'a | b\n--- | ---\n<div>\n*block*\n'
    cmDoc.setText(htmlType6)
    const cmType6 = readAll(cmDoc, htmlType6)
    assert.deepEqual(
      cmType6.semantics.root.children.map((c) => c.type),
      ['paragraph', 'html'],
    )
    assert.equal(cmType6.records.filter((r) => r.kind === Kind.HtmlBlock).length, 1)

    // Non-1 ordered list adjacent to disabled pipe table continues the paragraph
    const listAdj = 'a | b\n--- | ---\n2. *continued*\n'
    cmDoc.setText(listAdj)
    const cmList = readAll(cmDoc, listAdj)
    assert.deepEqual(
      cmList.semantics.root.children.map((c) => c.type),
      ['paragraph'],
    )
    assert.equal(cmList.records.filter((r) => r.kind === Kind.List).length, 0)
    assert.equal(cmList.records.filter((r) => r.kind === Kind.ListItem).length, 0)
    assert.deepEqual(
      cmList.records.filter((r) => r.kind === Kind.Emphasis).map((r) => listAdj.slice(r.start, r.end)),
      ['*continued*'],
    )

    // Non-1 ordered item followed by blank line and another item splits cleanly without overlap
    const listSplit = 'a | b\n--- | ---\n2. *continued*\n\n3. separate\n'
    cmDoc.setText(listSplit)
    const cmListSplit = readAll(cmDoc, listSplit)
    assert.deepEqual(
      cmListSplit.semantics.root.children.map((c) => c.type),
      ['paragraph', 'list'],
    )
    const resumedList = cmListSplit.semantics.root.children[1]
    assert.equal(resumedList.type, 'list')
    assert.equal(resumedList.ordered, true)
    assert.equal(resumedList.start, 3)
    assert.equal(resumedList.spread, false)
    assert.equal(resumedList.items.length, 1)
    assert.equal(cmListSplit.records.filter((r) => r.kind === Kind.List).length, 1)
    assert.equal(cmListSplit.records.filter((r) => r.kind === Kind.ListItem).length, 1)
    const threeOff = listSplit.indexOf('3.')
    assert.equal(cmListSplit.records.find((r) => r.kind === Kind.List)?.start, threeOff)
    assert.ok(cmListSplit.semantics.root.children[0].range.end < threeOff)
    assert.ok(cmListSplit.open.root.children[0].range.end < threeOff)

    // Non-1 ordered item followed immediately by `1.` splits into paragraph + ordered list
    const listOne = 'a | b\n--- | ---\n2. *continued*\n1. real\n'
    cmDoc.setText(listOne)
    const cmListOne = readAll(cmDoc, listOne)
    assert.deepEqual(
      cmListOne.semantics.root.children.map((c) => c.type),
      ['paragraph', 'list'],
    )
    assert.equal(cmListOne.semantics.root.children[1].start, 1)
    assert.equal(cmListOne.semantics.root.children[1].items.length, 1)
    assert.ok(cmListOne.semantics.root.children[0].range.end < listOne.indexOf('1.'))

    // Type 7 HTML followed immediately by a heading preserves the heading break
    const htmlHeading = 'a | b\n--- | ---\n<span>\n# heading\n'
    cmDoc.setText(htmlHeading)
    const cmHtmlHeading = readAll(cmDoc, htmlHeading)
    assert.deepEqual(
      cmHtmlHeading.semantics.root.children.map((c) => c.type),
      ['paragraph', 'heading'],
    )
    assert.equal(cmHtmlHeading.records.filter((r) => r.kind === Kind.HtmlBlock).length, 0)
    assert.equal(cmHtmlHeading.records.filter((r) => r.kind === Kind.Heading).length, 1)

    // Non-1 ordered marker followed by quote syntax stays a single CommonMark paragraph
    const listQuote = 'a | b\n--- | ---\n2. > quoted\n'
    cmDoc.setText(listQuote)
    const cmListQuote = readAll(cmDoc, listQuote)
    assert.deepEqual(
      cmListQuote.semantics.root.children.map((c) => c.type),
      ['paragraph'],
    )
    assert.equal(cmListQuote.records.filter((r) => r.kind === Kind.List).length, 0)
    assert.equal(cmListQuote.records.filter((r) => r.kind === Kind.Blockquote).length, 0)

    // Preceding paragraph is not interrupted by a table-shaped suffix under gfm: false
    const leadPara = 'lead\na | b\n--- | ---\n'
    cmDoc.setText(leadPara)
    gfmDoc.setText(leadPara)
    assert.deepEqual(
      readAll(gfmDoc, leadPara).semantics.root.children.map((c) => c.type),
      ['paragraph', 'table'],
    )
    assert.deepEqual(
      readAll(cmDoc, leadPara).semantics.root.children.map((c) => c.type),
      ['paragraph'],
    )

    // Setext underline after disabled pipe table creates a setext heading under CommonMark
    const setextAfter = 'a | b\n--- | ---\n===\n'
    cmDoc.setText(setextAfter)
    assert.deepEqual(
      readAll(cmDoc, setextAfter).semantics.root.children.map((c) => c.type),
      ['heading'],
    )

    // Quoted large indented continuation completes cleanly in linear time
    const quotedMany = '> a | b\n> --- | ---\n' + '>     continued\n'.repeat(1000)
    cmDoc.setText(quotedMany)
    const narrowQuoted = readRecordsRange(cmDoc, quotedMany.length - 12, quotedMany.length - 2)
    assert.equal(narrowQuoted.filter((r) => r.kind === Kind.Paragraph).length, 1)
    assert.equal(narrowQuoted.filter((r) => r.kind === Kind.CodeBlock).length, 0)
  } finally {
    cmDoc.dispose()
    gfmDoc.dispose()
  }
})

test('init rejects an incompatible older grammar version before calling its scanner', () => {
  const script = `
    import { Language } from 'web-tree-sitter';
    import { init } from './js/index.js';
    const stale = Object.create(Language.prototype);
    Object.defineProperty(stale, 'metadata', { value: { major_version: 0, minor_version: 1, patch_version: 0 } });
    try {
      await init({ grammar: stale });
      process.exit(2);
    } catch (err) {
      if (!String(err?.message).includes('incompatible grammar version')) process.exit(3);
    }
  `
  execFileSync(process.execPath, ['--input-type=module', '-e', script], {
    cwd: new URL('..', import.meta.url),
    stdio: 'pipe',
  })
})

test('CommonMark list item with many blank-separated paragraphs stays fast for unmarked and marked items', () => {
  const cmDoc = new MarkdownDocument({ gfm: false })
  try {
    const paragraphs = Array.from({ length: 500 }, (_, i) => `  para ${i}`).join('\n\n')
    const unmarked = `- first\n\n${paragraphs}\n`
    cmDoc.setText(unmarked)
    const unmarkedAll = readRecords(cmDoc, unmarked.length)
    assert.equal(unmarkedAll.filter((r) => r.kind === Kind.Paragraph).length, 501)
    assert.equal(unmarkedAll.filter((r) => r.kind === Kind.Task).length, 0)
    const unmarkedTail = readRecordsRange(cmDoc, unmarked.length - 12, unmarked.length - 1)
    assert.equal(unmarkedTail.filter((r) => r.kind === Kind.Paragraph).length, 1)

    const gap = ' '.repeat(2000)
    const marked = `- [x]${gap}first\n\n${paragraphs}\n`
    cmDoc.setText(marked)
    const markedAll = readRecords(cmDoc, marked.length)
    const markedParas = markedAll.filter((r) => r.kind === Kind.Paragraph)
    assert.equal(markedParas.length, 501)
    assert.equal(markedParas[0].start, 2)
    assert.equal(markedAll.filter((r) => r.kind === Kind.Task).length, 0)
    const markedGap = readRecordsRange(cmDoc, 10, 20)
    assert.equal(markedGap.filter((r) => r.kind === Kind.Paragraph).length, 1)
    const markedTail = readRecordsRange(cmDoc, marked.length - 12, marked.length - 1)
    assert.equal(markedTail.filter((r) => r.kind === Kind.Paragraph).length, 1)

    const quotedBlanks = `> - [x]\n${'> \n'.repeat(1024)}>   later\n`
    cmDoc.setText(quotedBlanks)
    const quotedHead = readRecordsRange(cmDoc, 0, 8)
    assert.equal(quotedHead.filter((r) => r.kind === Kind.Paragraph).length, 1)
    assert.equal(quotedHead.filter((r) => r.kind === Kind.Task).length, 0)
    const quotedTail = readRecordsRange(cmDoc, quotedBlanks.length - 8, quotedBlanks.length - 1)
    assert.equal(quotedTail.filter((r) => r.kind === Kind.Paragraph).length, 1)
  } finally {
    cmDoc.dispose()
  }
})

function assertIncrementalEditsAgree(gfm: boolean, math: boolean): void {
  const doc = new MarkdownDocument({ gfm, math })
  const fresh = new MarkdownDocument({ gfm, math })
  let text = '- [x]\n\n> a | *b*\n> - | -\n'
  const edits: Array<[number, number, string]> = [
    [5, 5, ' item'],
    [5, 10, ''],
    [text.length, text.length, '> c | d\n'],
    [0, 0, '[x]: /u\n\n'],
    [0, 9, ''],
  ]
  try {
    doc.setText(text)
    for (const [from, to, insert] of edits) {
      doc.edit(from, to, insert)
      text = text.slice(0, from) + insert + text.slice(to)
      fresh.setText(text)
      assert.deepEqual(readAll(doc, text), readAll(fresh, text))
    }
  } finally {
    doc.dispose()
    fresh.dispose()
  }
}

for (const [gfm, math] of [
  [false, false],
  [false, true],
  [true, false],
  [true, true],
] as const) {
  test(`incremental edits toggling task content and pipe tables agree with fresh parse (gfm=${gfm}, math=${math})`, () => {
    assertIncrementalEditsAgree(gfm, math)
  })
}
