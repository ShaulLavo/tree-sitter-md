import assert from 'node:assert/strict';
import { test } from 'node:test';
import { init, MarkdownDocument } from '../js/index.js';
import { fixtures, methods } from './helpers/incremental-fixtures.mjs';

await init();

function compare(incremental, fresh, text, context) {
  fresh.setText(text);
  const from = Math.floor(text.length / 3);
  for (const [a, b] of [[0, text.length], [from, Math.min(text.length, from + 500)]]) {
    for (const method of methods) {
      assert.deepEqual(incremental[method](a, b), fresh[method](a, b), `${context}: ${method} ${a}-${b}`);
    }
  }
  assert.equal(incremental.lineCount, fresh.lineCount);
  for (const row of [0, 1, Math.floor(fresh.lineCount / 2), fresh.lineCount]) {
    assert.equal(incremental.rowStart(row), fresh.rowStart(row));
  }
}

function exercise(text, fi, gfm) {
  const incremental = new MarkdownDocument({ gfm });
  const fresh = new MarkdownDocument({ gfm });
  let seed = 4567 + fi;
  try {
    incremental.setText(text);
    compare(incremental, fresh, text, 'initial');
    incremental.reparse();
    for (let i = 0; i < 160; i++) {
      seed = (Math.imul(seed, 1664525) + 1013904223) >>> 0;
      const at = seed % (text.length + 1), stop = Math.min(text.length, at + (i % 3));
      const ins = ['x', '\n', '>', '[missing]: /now\n\n', '|', '*', '😀', '\ud800', '\0', '\\|', '\t'][i % 11];
      const next = text.slice(0, at) + ins + text.slice(stop);
      incremental.edit(at, stop, ins);
      compare(incremental, fresh, next, `edit ${i}`);
      incremental.edit(at, at + ins.length, text.slice(at, stop));
      compare(incremental, fresh, text, `undo ${i}`);
    }
  } finally {
    incremental.dispose();
    fresh.dispose();
  }
}

for (const gfm of [false, true]) {
  fixtures.forEach((text, fi) => {
    test(`incremental/fresh fixture ${fi}, gfm=${gfm}`, () => exercise(text, fi, gfm));
  });
}

test('comparison detects a deliberately stale document', () => {
  const stale = new MarkdownDocument(), fresh = new MarkdownDocument();
  try {
    stale.setText('[ref]\n');
    assert.throws(() => compare(stale, fresh, '[ref]\n\n[ref]: /target\n', 'negative control'), assert.AssertionError);
  } finally {
    stale.dispose();
    fresh.dispose();
  }
});
