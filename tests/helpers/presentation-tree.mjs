export const options = { gfm: true, cjk: true, math: true }
export const range = (start, end) => ({ start, end })
export const node = (type, start, end, fields = {}) => ({ type, range: range(start, end), ...fields })
export const text = (value, start, end) => node('text', start, end, { value })

export function descendants(current, type) {
  const children = current.children ?? current.items ?? current.rows ?? current.cells ?? []
  return (current.type === type ? [current] : []).concat(children.flatMap(child => descendants(child, type)))
}

export function observation(result) {
  return { root: result.root, provisional: result.provisional, suppressed: result.suppressed, references: result.references }
}
