export const methods = ['decorations', 'highlights', 'folds', 'injections']

export const fixtures = [
  'text **bold** [unknown] and [known]\n\n[known]: /one\n\n[KNOWN]: /two\n\nTail\n',
  '> [ref]\n>\n> [ref]: /one\n\nTail\n',
  '- [ref]\n\n  [ref]: /one\n\nTail\n',
  '| alpha | beta |\n| :--- | ---: |\n| **bold** | [x](y) |\n| a\\|b | `x|y` |\n',
  '> | alpha | beta |\n> | --- | --- |\n> | **bold** | [x](y) |\n',
  '# Hébrew עברית Русский 中文 😀\n\n**a😀é** [ref]\n\n[ref]: /x\n\nzero\0lone\ud800end\udfff\n',
  'a\r\nb\r\n\r\n>  leading\tspaces\r\n>\t**bold**\r\n',
  '```js\nconst a = 1;\n```\n\n[ref]\n\n[ref]: /x\n',
  'plain '.repeat(2048) + '*em* é😀\0\ud800 end\n',
  '> first **bold**\n' + '>   continuation [ref]\n'.repeat(128) + '\n[ref]: /ok\n',
  '| A | B |\n| - | - |\n' + '| plain **bold** | [x](y) |\n'.repeat(256),
  '[missing] [key] **text**\n\n' + Array.from({ length: 256 }, (_, i) => `[ref${i}]: /path/${i}\n\n`).join('') + '[key]: /one\n\n[key]: /two\n',
]
