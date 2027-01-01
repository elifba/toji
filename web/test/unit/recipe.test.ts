import assert from "node:assert/strict"
import test from "node:test"
import { recipe, identities, encodeRecipe } from "../../src/model/recipe.ts"
import type { Part, Source } from "../../src/model/workspace.ts"
import type { Description, Entry } from "../../src/model/styles.ts"
import { applyEdits, applyProfile, editStyle, resetStyles } from "../../src/model/styles.ts"

function source(): Source {
  const width: Entry = {
    parameter: {
      family: "fixture",
      key: "guides.width",
      schema: { type: "number" },
      binding: { property: "stroke-width", targets: ["guides"] },
    },
    baseline: { kind: "uniform", value: 0.2 },
    pages: [0],
  }
  const description: Description = {
    version: 1,
    publication: { id: "fixture/book", compat: 1 },
    pageCount: 1,
    pages: [{}],
    parameters: {
      width,
      opacity: {
        ...width,
        parameter: {
          ...width.parameter,
          key: "guides.opacity",
          binding: { property: "stroke-opacity", targets: ["guides"] },
        },
      },
    },
    profileSets: [
      {
        id: "print",
        family: "fixture",
        name: "Print",
        parameters: ["width", "opacity"],
        profiles: [
          { id: "original", name: "Original", overrides: {} },
          { id: "fine", name: "Fine", overrides: { width: 0.04, opacity: 0.5 } },
        ],
      },
    ],
  }
  return {
    id: "source",
    number: 1,
    input: {
      id: "book",
      name: "book.pdf",
      bytes: new Uint8Array([1, 2]),
      reference: { sha256: "a".repeat(64), pageCount: 1, publication: { id: "fixture/book", compat: 1 } },
      sizes: [{ width: 210, height: 297 }],
      labels: ["1"],
      description,
      pdf: null!,
    },
    overrides: {},
    drafts: {},
    modified: false,
    preview: null!,
  }
}
const parts: Part[] = [
  {
    id: "part",
    copies: 2,
    front: true,
    pages: [
      { id: "page", content: { source: "source", page: 0 } },
      { id: "blank", content: { blank: { width: 80, height: 100 } } },
    ],
  },
]

test("Recipe carries document outline titles independently of Input matching titles", () => {
  const first = source()
  first.input.title = "Authored title"
  const second = { ...source(), id: "second", input: { ...source().input, id: "other", name: "Other book.pdf" } }
  const chunks: Part[] = [
    {
      id: "books",
      copies: 1,
      front: false,
      pages: [
        { id: "a", content: { source: first.id, page: 0 } },
        { id: "b", content: { source: second.id, page: 0 } },
      ],
    },
  ]
  const saved = recipe(chunks, [first, second])
  assert.equal(saved.sources.source.title, "Authored title")
  assert.equal(saved.sources.second.title, "Other book")
  first.title = "Saved heading"
  assert.equal(recipe(chunks, [first, second]).sources.source.title, "Saved heading")
  assert.equal(recipe(chunks, [first, second]).inputs.book.title, "Authored title")
})

test("Recipe retains explicit profile intent, equal-valued manual edits, and baseline resets", () => {
  const original = source()
  original.profiles = { print: "fine" }
  original.overrides = { width: 0.04 }
  original.edits = ["width", "opacity"]
  const saved = recipe(parts, [original])
  assert.deepEqual(saved.sources.source, {
    input: "book",
    profiles: [{ family: "fixture", name: "Fine" }],
    overrides: [
      { family: "fixture", key: "guides.width", value: 0.04 },
      { family: "fixture", key: "guides.opacity", value: null },
    ],
  })
  assert.deepEqual(saved.inputs.book, {
    sha256: "a".repeat(64),
    pageCount: 1,
    publication: { id: "fixture/book", compat: 1 },
  })
  assert.deepEqual(saved.parts, [
    { pages: [{ source: "source", page: 0 }, { blank: { width: 80, height: 100 } }], copies: 2, front: true },
  ])
  assert.deepEqual(original.overrides, { width: 0.04 })
})

test("Style transitions preserve explicit Recipe intent through drafts, resets, and profiles", () => {
  let original = source()
  const set = original.input.description.profileSets![0]
  original = { ...original, ...applyProfile(set, set.profiles[1], original) }
  assert.deepEqual(recipe(parts, [original]).sources.source, {
    input: "book",
    profiles: [{ family: "fixture", name: "Fine" }],
    overrides: [],
  })
  const rejected = editStyle(original.input.description.parameters.width, "width", "invalid", original)
  assert.ok(rejected.error)
  assert.deepEqual(rejected.state.edits, [])
  assert.deepEqual(rejected.state.overrides, { width: 0.04, opacity: 0.5 })
  const accepted = editStyle(original.input.description.parameters.width, "width", "0.04", original)
  assert.equal(accepted.error, undefined)
  original = { ...original, ...accepted.state }
  assert.deepEqual(recipe(parts, [original]).sources.source.overrides, [
    { family: "fixture", key: "guides.width", value: 0.04 },
  ])
  const invalid = editStyle(original.input.description.parameters.width, "width", "invalid", original)
  assert.ok(invalid.error)
  assert.deepEqual(invalid.state.overrides, original.overrides)
  assert.deepEqual(invalid.state.edits, ["width"])
  assert.deepEqual(invalid.state.drafts, { width: "invalid" })
  original = { ...original, ...resetStyles(invalid.state, "width") }
  assert.deepEqual(original.drafts, {})
  assert.deepEqual(recipe(parts, [original]).sources.source, {
    input: "book",
    profiles: [{ family: "fixture", name: "Fine" }],
    overrides: [{ family: "fixture", key: "guides.width", value: null }],
  })
  original = { ...original, ...applyEdits(original, { width: 0.06, opacity: 0.5 }, ["width"]) }
  assert.deepEqual(original.edits, ["width"])
  original = { ...original, ...applyProfile(set, set.profiles[1], original) }
  assert.deepEqual(original.edits, [])
  assert.deepEqual(recipe(parts, [original]).sources.source.overrides, [])
  original = { ...original, ...resetStyles(original) }
  assert.deepEqual(recipe(parts, [original]).sources.source, { input: "book", profiles: [], overrides: [] })
  assert.deepEqual(original.drafts, {})
})

test("Recipe never infers profiles or all-pages intent from concrete values", () => {
  const original = source()
  original.overrides = { width: 0.04, opacity: 0.5 }
  const saved = recipe(parts, [original, { ...source(), id: "unused" }])
  assert.deepEqual(Object.keys(saved.sources), ["source"])
  assert.deepEqual(saved.sources.source.profiles, [])
  assert.deepEqual(saved.sources.source.overrides, [
    { family: "fixture", key: "guides.width", value: 0.04 },
    { family: "fixture", key: "guides.opacity", value: 0.5 },
  ])
  assert.deepEqual(saved.parts[0].pages[0], { source: "source", page: 0 })
  assert.equal(saved.inputs.book.pageCount, 1)
  const blanks = recipe([{ ...parts[0], pages: [parts[0].pages[1]] }], [original])
  assert.deepEqual(blanks.inputs, {})
  assert.deepEqual(blanks.sources, {})
})

test("Recipe uses exact local selectors when semantic targets repeat", () => {
  const original = source()
  const description = original.input.description
  description.parameters.repeated = description.parameters.width
  description.profileSets!.push({
    ...description.profileSets![0],
    id: "other",
    parameters: ["repeated"],
    profiles: [
      { id: "original", name: "Original", overrides: {} },
      { id: "fine", name: "Fine", overrides: { repeated: 0.04 } },
    ],
  })
  original.profiles = { print: "fine" }
  original.overrides = { width: 0.06, opacity: 0.5 }
  original.edits = ["width"]
  const saved = recipe(parts, [original])
  assert.deepEqual(saved.sources.source.profiles, [{ set: "print", id: "fine" }])
  assert.deepEqual(saved.sources.source.overrides, [{ id: "width", value: 0.06 }])
})

test("Recipe Input IDs are unique labels independent of file locations", () => {
  assert.equal(Object.keys(identities({ first: "book", second: "book" })).length, 2)
  assert.equal(Object.keys(identities({ first: "book", second: "book.pdf" })).length, 2)
  assert.equal(Object.keys(identities({ first: "book.PDF", second: "book" })).length, 2)
  assert.deepEqual(identities({ first: "book", second: "other" }), {})
  assert.deepEqual(identities({ first: "Book", second: "book" }), {})
  assert.deepEqual(identities({ first: "arbitrary/id: label" }), {})
  for (const id of ["", " ", ".pdf", "a\u0000b", "a".repeat(4097), "\ud800"]) assert.ok(identities({ book: id }).book)
})

test("Recipe compares color overrides against profile defaults case-insensitively", () => {
  const original = source()
  original.input.description.parameters.color = {
    parameter: {
      family: "fixture",
      key: "guides.color",
      schema: { type: "string" },
      binding: { property: "stroke-color", targets: ["guides"] },
    },
    baseline: { kind: "uniform", value: "#000000" },
    pages: [0],
  }
  original.input.description.profileSets![0].parameters.push("color")
  original.input.description.profileSets![0].profiles[1].overrides.color = "#AABBCC"
  original.profiles = { print: "fine" }
  original.overrides = { width: 0.04, opacity: 0.5, color: "#aabbcc" }
  original.edits = []
  assert.deepEqual(recipe(parts, [original]).sources.source.overrides, [])
})

test("encodeRecipe normalizes trailing PDF suffixes consistently with identities", () => {
  assert.deepEqual(identities({ source: "Book.pdf" }), {})
  assert.equal(Object.keys(identities({ first: "Book.pdf", second: "Book" })).length, 2)
  const record = {
    version: 1 as const,
    inputs: { source: { sha256: "0".repeat(64), pageCount: 1 } },
    sources: { source: { input: "source" } },
    parts: [{ pages: [{ source: "source", page: 0 }], copies: 1, front: false }],
  }
  const encoded = JSON.parse(
    new TextDecoder().decode(
      encodeRecipe(record, [{ id: "source", description: { version: 1, pageCount: 1, pages: [{}], parameters: {} } }], {
        source: "Book.pdf",
      }),
    ),
  )
  assert.equal(Object.hasOwn(encoded.inputs, "Book"), true)
  assert.equal(Object.hasOwn(encoded.inputs, "Book.pdf"), false)
  assert.equal(encoded.sources.source.input, "Book")
})
