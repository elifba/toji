// Resolves Output selections and destinations, and edits pages while retaining identities and Blank dimensions.

import { move, sizeOf, uid } from "./workspace.ts"
import type { Page, Part, Source } from "./workspace.ts"

export function positions(pages: readonly Page[], ids: Iterable<string>) {
  const selected = new Set(ids)
  return pages.flatMap((page, index) => (selected.has(page.id) ? [index] : []))
}

export function select(pages: readonly Page[], selected: ReadonlySet<string>, id: string, anchor?: string) {
  const index = pages.findIndex((page) => page.id === id)
  const from = anchor === undefined ? index : pages.findIndex((page) => page.id === anchor)
  const first = Math.min(index, from < 0 ? index : from),
    last = Math.max(index, from < 0 ? index : from)
  const ids = pages.slice(first, last + 1).map((page) => page.id)
  const range = new Set(ids)
  const adding = !selected.has(id)
  return {
    selected: adding ? new Set([...selected, ...ids]) : new Set([...selected].filter((item) => !range.has(item))),
    ids,
    index,
    adding,
  }
}

export function destinations(pages: readonly Page[], source?: string) {
  const mapping = new Map<number, number[]>()
  for (const [index, page] of pages.entries())
    if ("source" in page.content && page.content.source === source) {
      const indices = mapping.get(page.content.page) ?? []
      indices.push(index)
      mapping.set(page.content.page, indices)
    }
  return mapping
}

export function part(pages: readonly Page[], copies = 1, front = false): Part {
  return { id: uid(), pages: pages.map(({ id, content }) => ({ id, content })), copies, front }
}

export function materialize(pages: readonly Page[]): Part[] {
  return pages.length ? [part(pages)] : []
}

export function insert(
  parts: readonly Part[],
  pages: readonly Page[],
  addition: Part,
  from?: number,
  to = from,
): Part[] {
  if (from === undefined) return [...parts, addition]
  return [...materialize(pages.slice(0, from)), addition, ...materialize(pages.slice(to))]
}

export function order(pages: readonly Page[], ids: readonly string[], offset: number) {
  const indices = positions(pages, ids)
  if (!indices.length || (offset < 0 ? indices[0] === 0 : indices.at(-1) === pages.length - 1)) return
  return { pages: move(pages, indices, offset), count: indices.length }
}

export function duplicate(pages: readonly Page[], ids: readonly string[]) {
  const indices = positions(pages, ids)
  if (!indices.length) return
  const copies = indices.map((index) => ({ id: uid(), content: pages[index].content }))
  const at = indices.at(-1)! + 1
  return { pages: pages.toSpliced(at, 0, ...copies), ids: copies.map((page) => page.id), at }
}

export function remove(pages: readonly Page[], ids: readonly string[]) {
  const removed = new Set(ids)
  const remaining = pages.filter((page) => !removed.has(page.id))
  const count = pages.length - remaining.length
  if (count) return { pages: remaining, count }
}

export function blank(pages: readonly Page[], at: number, sources: readonly Source[]) {
  const neighbor = pages[at - 1] ?? pages[at]
  if (!neighbor) return
  const page = { id: uid(), content: { blank: { ...sizeOf(neighbor.content, sources) } } }
  return { pages: pages.toSpliced(at, 0, page), id: page.id }
}

export function transfer(pages: readonly Page[], ids: readonly string[], at: number) {
  const selected = new Set(ids)
  const moving = pages.filter((page) => selected.has(page.id))
  const remaining = pages.filter((page) => !selected.has(page.id))
  const position = at - pages.slice(0, at).filter((page) => selected.has(page.id)).length
  return { pages: remaining.toSpliced(position, 0, ...moving), position, count: moving.length }
}
