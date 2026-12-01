import assert from 'node:assert/strict'
import { spawnSync } from 'node:child_process'
import { test } from 'node:test'
import { init, initMath, Kind, MarkdownDocument } from '../js/index.js'

await init({ math: true })

function snapshotAll(doc: MarkdownDocument, text: string) {
  const { revision: _s, ...semantics } = doc.semantics()
  const { revision: _o, ...open } = doc.presentation({ input: 'open' })
  const { revision: _e, ...ended } = doc.presentation({ input: 'ended' })
  return {
    decorations: Array.from(doc.decorations(0, text.length)),
    folds: Array.from(doc.folds(0, text.length)),
    highlights: Array.from(doc.highlights(0, text.length)),
    injections: Array.from(doc.injections(0, text.length)),
    lineCount: doc.lineCount,
    source: doc.sourceSlice(0, text.length),
    semantics,
    open,
    ended,
  }
}

function assertMatchesFresh(
  doc: MarkdownDocument,
  text: string,
  options: { gfm?: boolean; frontmatter?: boolean; cjk?: boolean; math?: boolean },
) {
  const fresh = new MarkdownDocument(options)
  try {
    fresh.setText(text)
    assert.deepEqual(snapshotAll(doc, text), snapshotAll(fresh, text))
    for (let row = 0; row < Math.min(doc.lineCount, 40); row++) {
      assert.equal(doc.rowStart(row), fresh.rowStart(row), `rowStart(${row})`)
    }
    assert.equal(doc.rowStart(doc.lineCount - 1), fresh.rowStart(fresh.lineCount - 1))
  } finally {
    fresh.dispose()
  }
}

test('differential incremental edits and editBatch match fresh parse across CRLF, surrogates, NUL, refs, and frontmatter', () => {
  const options = { gfm: true, frontmatter: true }
  const doc = new MarkdownDocument(options)
  let text =
    '---\r\ntitle: demo\r\n---\r\n\r\n' +
    'Lead \0 \ud83d\ude00 \ud83d [a] and [b]\r\n\r\n' +
    'Paragraph '.repeat(600) +
    '\n\n[a]: /first\n[a]: /second\n[b]: /orig\n'
  try {
    doc.setText(text)
    assertMatchesFresh(doc, text, options)

    // Multi-cursor batch edit (unsorted input order) touching frontmatter, NUL, surrogate, and defs.
    const aPos = text.indexOf('[a]: /first')
    const bPos = text.indexOf('[b]: /orig')
    const edits = [
      { start: bPos, oldEnd: bPos + '[b]: /orig'.length, inserted: '[b]: /updated' },
      { start: 30, oldEnd: 31, inserted: '\0\ud83d\ude00\r\n' },
      { start: aPos, oldEnd: aPos + '[a]: /first'.length, inserted: '' },
    ]
    doc.editBatch(edits)
    for (const e of edits.toSorted((x, y) => y.start - x.start)) {
      text = text.slice(0, e.start) + e.inserted + text.slice(e.oldEnd)
    }
    assertMatchesFresh(doc, text, options)

    // Delete closing frontmatter delimiter -> frontmatter becomes unclosed.
    const closeAt = text.indexOf('---\r\n', 4)
    doc.edit(closeAt, closeAt + 3, 'xxx')
    text = text.slice(0, closeAt) + 'xxx' + text.slice(closeAt + 3)
    assertMatchesFresh(doc, text, options)

    // Re-close frontmatter by inserting --- on a later line.
    const bodyLine = text.indexOf('Lead')
    doc.edit(bodyLine, bodyLine, '---\n')
    text = text.slice(0, bodyLine) + '---\n' + text.slice(bodyLine)
    assertMatchesFresh(doc, text, options)

    // Multi-chunk splice (> 8 KiB insert) followed by multi-chunk deletion.
    const bigInsert = '## Chunked heading\n\n' + 'alpha beta gamma\n'.repeat(600)
    doc.edit(bodyLine + 4, bodyLine + 4, bigInsert)
    text = text.slice(0, bodyLine + 4) + bigInsert + text.slice(bodyLine + 4)
    assertMatchesFresh(doc, text, options)

    doc.edit(bodyLine + 4, bodyLine + 4 + bigInsert.length - 10, '')
    text = text.slice(0, bodyLine + 4) + text.slice(bodyLine + 4 + bigInsert.length - 10)
    assertMatchesFresh(doc, text, options)

    // Reject overlapping batch edits cleanly without mutating state.
    assert.throws(
      () =>
        doc.editBatch([
          { start: 5, oldEnd: 10, inserted: 'x' },
          { start: 8, oldEnd: 12, inserted: 'y' },
        ]),
      TypeError,
    )
    assertMatchesFresh(doc, text, options)
  } finally {
    doc.dispose()
  }
})

test('operation counters record 0 ref rebuilds, 0 frontmatter rescans, 0 line shifts, and bounded payload moves on 500 KB byte-0 edits', () => {
  const parts: string[] = ['---\ntitle: unclosed\n', '# Top\n\nBody paragraph with [ref0].\n\n']
  const block = '## Section\n\nLorem ipsum dolor sit amet, **bold** and *em*.\n\n'
  let len = parts[0].length + parts[1].length
  while (len < 500_000) {
    parts.push(block)
    len += block.length
  }
  for (let i = 0; i < 200; i++) parts.push(`[ref${i}]: https://example.com/${i}\n`)
  const text = parts.join('')

  const doc = new MarkdownDocument({ gfm: true, frontmatter: true })
  try {
    doc.setText(text)
    const before = doc.stats()

    // Plain body edit near byte 0 (after unclosed frontmatter opener on row 0).
    const pos = text.indexOf('Body paragraph')
    doc.edit(pos, pos, 'X')
    const afterPlain = doc.stats()
    assert.equal(afterPlain.refRebuilds - before.refRebuilds, 0, 'body edit must not rebuild refs')
    assert.equal(afterPlain.fmScans - before.fmScans, 0, 'body edit must not rescan frontmatter')
    assert.equal(afterPlain.linesShifted - before.linesShifted, 0, 'chunked sequence shifts 0 lines')
    assert.ok(
      afterPlain.unitsMoved - before.unitsMoved <= 4096,
      `expected sub-linear unitsMoved <= 4096, got ${afterPlain.unitsMoved - before.unitsMoved}`,
    )

    // 20-cursor batch edit across the 500 KB body: still 0 ref rebuilds and 0 frontmatter scans.
    const batchPositions = Array.from({ length: 20 }, (_, i) => pos + 100 + i * 5000)
    doc.editBatch(batchPositions.map((p) => ({ start: p, oldEnd: p, inserted: 'Z' })))
    const afterBatch = doc.stats()
    assert.equal(afterBatch.refRebuilds - afterPlain.refRebuilds, 0)
    assert.equal(afterBatch.fmScans - afterPlain.fmScans, 0)
    assert.equal(afterBatch.linesShifted - afterPlain.linesShifted, 0)

    // Editing an actual reference definition triggers exactly 1 ref rebuild and updates link resolution.
    const refPos = text.indexOf('[ref0]:') + 21 // shifted by 1 + 20 = 21
    doc.edit(refPos + '[ref0]: https://example.com/'.length, refPos + '[ref0]: https://example.com/0'.length, '99')
    const afterRef = doc.stats()
    assert.equal(afterRef.refRebuilds - afterBatch.refRebuilds, 1)
  } finally {
    doc.dispose()
  }
})

test('presentation().source stays immutable across subsequent edits and dispose for both default and caller-supplied paths', () => {
  const doc = new MarkdownDocument({ gfm: true })
  const v1 = 'Hello **world**\0\ud83d'
  const v2 = 'Changed *text*'
  let snapDefault: ReturnType<MarkdownDocument['presentation']>
  let snapCaller: ReturnType<MarkdownDocument['presentation']>
  try {
    doc.setText(v1)
    snapDefault = doc.presentation({ input: 'open' })
    snapCaller = doc.presentation({ input: 'ended', source: v1 })

    // Reject wrong-length caller source.
    assert.throws(() => doc.presentation({ input: 'open', source: 'short' }), TypeError)
    assert.throws(() => doc.presentation({ input: 'open', source: 123 as unknown as string }), TypeError)

    // Mutate document BEFORE reading snapshot.source for the first time.
    doc.edit(0, v1.length, v2)
    assert.equal(doc.sourceSlice(0, v2.length), v2)
  } finally {
    doc.dispose()
  }

  // First read of .source occurs after both edit() AND dispose().
  assert.equal(snapDefault.source, v1)
  assert.equal(snapCaller.source, v1)
  assert.equal(snapDefault.revision, 1)
  assert.equal(snapCaller.revision, 1)
  assert.equal(snapDefault.root.children.length, 1)
  assert.equal(snapCaller.root.children.length, 1)
})

test('default init skips math WASM and allows later init({ math: true }) or initMath() without swallowing', () => {
  const script = `
    import assert from 'node:assert/strict'
    import { init, initMath, MarkdownDocument } from './js/index.js'

    const mode = process.env.TEST_MODE
    await init()
    // Base document works synchronously without math grammar loaded.
    const base = new MarkdownDocument({ gfm: true })
    base.setText('**ok**')
    assert.equal(base.semantics().root.children[0].type, 'paragraph')
    base.dispose()

    // Math document throws a clear error before math is initialized.
    assert.throws(() => new MarkdownDocument({ math: true }), /init\\(\\{ math: true \\}\\) or initMath/)

    // Follow-up math init must NOT be swallowed by the earlier default init().
    if (mode === 'init-option') await init({ math: true })
    else await initMath()

    // Synchronous construction now succeeds and parses display math.
    const mathDoc = new MarkdownDocument({ gfm: true, math: true })
    mathDoc.setText('$$\\nx\\n$$\\n')
    assert.equal(mathDoc.semantics().root.children[0].type, 'math')
    mathDoc.dispose()
  `
  for (const mode of ['init-option', 'init-math']) {
    const run = spawnSync(process.execPath, ['--input-type=module', '-e', script], {
      cwd: new URL('../', import.meta.url),
      env: { ...process.env, TEST_MODE: mode },
      encoding: 'utf8',
    })
    assert.equal(run.status, 0, `${mode} failed:\n${run.stdout}\n${run.stderr}`)
  }
})

test('UTF-16 surrogate pair straddling a TextSeq chunk boundary preserves exact block parse', async () => {
  await init()

  // 999-code-point label (max CommonMark label length) whose final emoji splits across
  // UTF-16 code units 2047 (high surrogate) and 2048 (low surrogate).
  const label = 'a'.repeat(998) + '😀'
  const prefix = 'x'.repeat(1046) + '\n\n'
  const docText = `${prefix}[${label}]: /url\n---\n`
  assert.equal(docText.charCodeAt(2047), 0xd83d)
  assert.equal(docText.charCodeAt(2048), 0xde00)

  const fresh = new MarkdownDocument({ gfm: true })
  const edited = new MarkdownDocument({ gfm: true })
  const withNul = new MarkdownDocument({ gfm: true })
  const withNulEdited = new MarkdownDocument({ gfm: true })
  try {
    fresh.setText(docText)
    edited.setText(`y${docText}`)
    edited.edit(0, 1, '')

    const freshTypes = fresh.semantics().root.children.map((node) => node.type)
    const editedTypes = edited.semantics().root.children.map((node) => node.type)
    assert.deepEqual(freshTypes, ['paragraph', 'definition', 'thematicBreak'])
    assert.deepEqual(editedTypes, freshTypes)
    assert.deepEqual(fresh.decorations(0, docText.length), edited.decorations(0, docText.length))

    // Also test with a NUL unit in the same chunk (exercising the ts_read_buf path)
    const nulDoc = `x\0${'x'.repeat(1044)}\n\n[${label}]: /url\n---\n`
    assert.equal(nulDoc.charCodeAt(2047), 0xd83d)
    assert.equal(nulDoc.charCodeAt(2048), 0xde00)
    withNul.setText(nulDoc)
    withNulEdited.setText(`y${nulDoc}`)
    withNulEdited.edit(0, 1, '')
    assert.deepEqual(
      withNul.semantics().root.children.map((node) => node.type),
      ['paragraph', 'definition', 'thematicBreak'],
    )
    assert.deepEqual(
      withNul.semantics().root.children.map((node) => node.type),
      withNulEdited.semantics().root.children.map((node) => node.type),
    )
  } finally {
    fresh.dispose()
    edited.dispose()
    withNul.dispose()
    withNulEdited.dispose()
  }
})

test('editBatch reads caller fields once and guards against mutating or reentrant getters', () => {
  const doc = new MarkdownDocument({ gfm: true })
  try {
    doc.setText('hello world')
    const revBefore = doc.semantics().revision

    // Empty batch is a no-op and does not advance revision.
    doc.editBatch([])
    assert.equal(doc.semantics().revision, revBefore)

    // Accessor that returns a valid value on the first read and an out-of-bounds value on any later read.
    let startReads = 0
    let oldEndReads = 0
    let insertedReads = 0
    const mutatingEntry = {
      get start() {
        return ++startReads === 1 ? 0 : 999999
      },
      get oldEnd() {
        return ++oldEndReads === 1 ? 5 : 999999
      },
      get inserted() {
        return ++insertedReads === 1 ? 'hi' : 'X'.repeat(10000)
      },
    }
    doc.editBatch([mutatingEntry])
    assert.equal(startReads, 1)
    assert.equal(oldEndReads, 1)
    assert.equal(insertedReads, 1)
    assert.equal(doc.sourceSlice(0, 8), 'hi world')
    assert.equal(doc.semantics().revision, revBefore + 1)

    // Reentrant getter that shrinks the document before validation must be validated against the new length.
    const reentrantShrink = {
      get start() {
        doc.setText('a')
        return 0
      },
      oldEnd: 5,
      inserted: 'b',
    }
    assert.throws(() => doc.editBatch([reentrantShrink]), /TypeError|valid/)
    assert.equal(doc.sourceSlice(0, 1), 'a')

    // Reentrant getter that disposes the document must throw disposed before touching Wasm.
    const reentrantDispose = {
      get start() {
        doc.dispose()
        return 0
      },
      oldEnd: 1,
      inserted: 'z',
    }
    assert.throws(() => doc.editBatch([reentrantDispose]), /disposed/)
  } finally {
    doc.dispose()
  }
})

test('rescanning duplicate reference labels in one source before a rebuild preserves order without corrupting refs', () => {
  const doc = new MarkdownDocument({ gfm: true })
  try {
    let text = '- [ ] [a]: /1\n  [a]: /2\n  body\n\n[b]: /b1\n\n[a] [b]\n'
    doc.setText(text)
    // Edit inside the paragraph source containing duplicate [a] labels, keeping [a] -> /1.
    const bodyIdx = text.indexOf('body')
    doc.edit(bodyIdx, bodyIdx + 'body'.length, 'bodX')
    text = `${text.slice(0, bodyIdx)}bodX${text.slice(bodyIdx + 'body'.length)}`
    // Now edit the later source [b] to trigger rebuild_defs -> copy_refs over the rescanned source.
    const bIdx = text.indexOf('/b1')
    doc.edit(bIdx, bIdx + '/b1'.length, '/b2')
    text = `${text.slice(0, bIdx)}/b2${text.slice(bIdx + '/b1'.length)}`
    assertMatchesFresh(doc, text, { gfm: true })
  } finally {
    doc.dispose()
  }
})
