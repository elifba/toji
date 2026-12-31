#!/usr/bin/env node
// Checks the existing web Plan serializer against native Recipe execution and the shared WASM interpreter.

import assert from "node:assert/strict"
import { execFileSync } from "node:child_process"
import { createHash } from "node:crypto"
import { readFile, writeFile } from "node:fs/promises"
import { basename, join, resolve } from "node:path"
import { pathToFileURL } from "node:url"
import { plan } from "../../web/src/model.ts"
import { recipe as record } from "../../web/src/recipe.ts"

const [cli, modulePath, input, directory] = process.argv.slice(2).map((value) => resolve(value))
const invoke = (...args) => JSON.parse(execFileSync(cli, args, { encoding: "utf8" }))
const save = async (name, value) => {
  const path = join(directory, name)
  await writeFile(path, JSON.stringify(value))
  return path
}
const original = new Uint8Array(await readFile(input))
const description = invoke("describe", input)
const sizes = Array.from({ length: description.pageCount }, () => ({ width: 210, height: 297 }))
const sources = [
  { id: "original", input: { id: "book", name: basename(input), sizes }, overrides: {} },
  { id: "fine", input: { id: "book", name: basename(input), sizes }, overrides: { width: 0.2, color: "#112233" } },
  { id: "other", input: { id: "second", name: basename(input), sizes }, overrides: { width: 0.15 } },
]
const parts = [
  {
    id: "sequence",
    copies: 2,
    front: true,
    pages: [
      { id: "a", content: { source: "fine", page: 0 } },
      { id: "b", content: { source: "original", page: 1 } },
      { id: "c", content: { source: "other", page: 0 } },
      { id: "d", content: { blank: { width: 80, height: 100 } } },
    ],
  },
]
const direct = plan(parts, sources)
direct.metadata = { title: "Recipe & <Pages>\rPractice", coverPage: 2 }
const recipe = record(
  parts,
  sources.map((source) => ({
    ...source,
    input: {
      ...source.input,
      name: basename(input),
      bytes: original,
      reference: { sha256: createHash("sha256").update(original).digest("hex"), pageCount: description.pageCount },
      description,
    },
  })),
  direct.metadata,
)
const recordPath = await save("recipe-web.json", recipe)
const planPath = await save("recipe-direct.json", direct)
const bindings = await save("recipe-inputs.json", { book: input, second: input })
const native = join(directory, "recipe-native.pdf")
const expected = join(directory, "recipe-direct.pdf")
const provenance = invoke("apply", recordPath, "--inputs", bindings, "--output", native)
assert.deepEqual(invoke("compose", planPath, "--inputs", bindings, "--output", expected), provenance)
assert.deepEqual(await readFile(native), await readFile(expected))

const { default: createProcessor, ProcessorError } = await import(pathToFileURL(modulePath))
const processor = await createProcessor()
const decoder = new TextDecoder()
const decodeJson = (bytes) => JSON.parse(decoder.decode(bytes))
function expectFailure(action, status = 1) {
  let caught
  try {
    action()
  } catch (error) {
    caught = error
  }
  assert.ok(caught instanceof ProcessorError, `Expected ProcessorError, got ${caught}`)
  assert.equal(caught.status, status)
  assert.equal(caught.failure.kind, "processor")
  return caught.failure.record
}
const handle = processor.read(original)
assert.equal(decoder.decode(processor.fingerprint(handle)), createHash("sha256").update(original).digest("hex"))
const expectedReference = {
  sha256: createHash("sha256").update(original).digest("hex"),
  pageCount: description.pageCount,
}
if (description.publication !== undefined) expectedReference.publication = description.publication
assert.deepEqual(decodeJson(processor.reference(handle)), expectedReference)
assert.deepEqual(decodeJson(processor.recipeInputs(JSON.stringify(recipe))), recipe.inputs)
processor.input("book", original)
processor.input("second", original)
const resolved = decodeJson(processor.resolveRecipe(JSON.stringify(recipe), false))
assert.deepEqual(resolved.plan, direct)
assert.equal(resolved.checks.state, "ready")
assert.deepEqual(resolved.intent, {
  fine: { profiles: {}, edits: ["color", "width"] },
  original: { profiles: {}, edits: [] },
  other: { profiles: {}, edits: ["width"] },
})
const composed = processor.compose(JSON.stringify(resolved.plan))
await writeFile(join(directory, "recipe-wasm.pdf"), composed.bytes)
assert.deepEqual(decodeJson(composed.provenance), provenance)
const invalid = structuredClone(recipe)
invalid.parts[0].pages[0].page = 999
const error = expectFailure(() => processor.resolveRecipe(JSON.stringify(invalid), false))
assert.equal(error.code, "invalid-request")
assert.equal(error.location, "/parts/0/pages/0")
assert.deepEqual(
  decodeJson(processor.describe(handle)),
  description,
  "Recipe operations retain the active styling document",
)
assert.deepEqual(
  decodeJson(processor.resolveRecipe(JSON.stringify(recipe), false)),
  resolved,
  "Failure leaves registered Inputs available for recovery",
)
processor.close(handle)
processor.clearInputs()

// Shared fixtures exercise the same policy through native and WASM entrypoints.
const fixtures = join(directory, "recipe-checks")
execFileSync(resolve("lib/test/fixtures/build.mjs"), [cli, fixtures], { encoding: "utf8" })
const cases = JSON.parse(await readFile(join(fixtures, "cases.json"), "utf8"))
for (const entry of cases) {
  const candidate = JSON.parse(await readFile(join(fixtures, `${entry.id}.json`), "utf8"))
  const bytes = new Uint8Array(await readFile(join(fixtures, entry.pdf)))
  processor.clearInputs()
  processor.input("book", bytes)
  for (const force of [false, true]) {
    const expectedStatus = entry.state === "error" || (entry.state === "review" && !force) ? 1 : 0
    const checked = expectedStatus
      ? expectFailure(() => processor.resolveRecipe(JSON.stringify(candidate), force), expectedStatus)
      : decodeJson(processor.resolveRecipe(JSON.stringify(candidate), force))
    let native
    try {
      native = execFileSync(
        cli,
        ["resolve", join(fixtures, `${entry.id}.json`), "--inputs", "-", "--jsonl", ...(force ? ["--force"] : [])],
        {
          input: JSON.stringify({ book: join(fixtures, entry.pdf) }),
          encoding: "utf8",
          stdio: ["pipe", "pipe", "pipe"],
        },
      )
    } catch (error) {
      assert.equal(error.status, expectedStatus)
      native = error.stdout
    }
    assert.equal(checked.checks?.state ?? checked.details?.state, entry.state)
    const events = native
      .trim()
      .split("\n")
      .map((line) => JSON.parse(line))
    if (expectedStatus) assert.equal(events.at(-1).code, checked.code)
    else {
      assert.deepEqual(events.at(-1).result, checked.plan)
      const aligned = structuredClone(checked.aligned)
      assert.deepEqual(aligned.parts, candidate.parts)
      assert.deepEqual(aligned.sources, candidate.sources)
      assert.equal(aligned.inputs.book.sha256, createHash("sha256").update(bytes).digest("hex"))
      if (force) {
        await writeFile(
          join(directory, `recipe-${entry.id}-wasm.pdf`),
          processor.compose(JSON.stringify(checked.plan)).bytes,
        )
        execFileSync(
          cli,
          [
            "apply",
            join(fixtures, `${entry.id}.json`),
            "--inputs",
            "-",
            "--force",
            "--output",
            join(directory, `recipe-${entry.id}-native.pdf`),
          ],
          {
            input: JSON.stringify({ book: join(fixtures, entry.pdf) }),
            stdio: ["pipe", "pipe", "pipe"],
          },
        )
      }
    }
  }
  if (entry.id === "ready") {
    const reset = structuredClone(candidate)
    reset.sources.source.overrides = [{ family: "checks", key: "opacity", value: null, all: true }]
    const resolved = decodeJson(processor.resolveRecipe(JSON.stringify(reset), false))
    assert.deepEqual(resolved.plan.sources.source.overrides, {})
    assert.deepEqual(Object.values(resolved.intent.source.profiles), ["fine", "fine", "fine"])
    assert.equal(resolved.intent.source.edits.length, 3)
    assert.deepEqual(resolved.aligned.sources, reset.sources)
  }
  if (entry.id === "review") {
    const named = structuredClone(candidate)
    named.parts[0].pages = [{ source: "source", page: "Practice" }]
    const reordered = processor.read(bytes)
    assert.equal(decodeJson(processor.checkRecipeInput(reordered, "book", JSON.stringify(named))).state, "review")
    processor.close(reordered)
    assert.equal(expectFailure(() => processor.resolveRecipe(JSON.stringify(named), false)).code, "review-required")
    const resolved = decodeJson(processor.resolveRecipe(JSON.stringify(named), true))
    assert.deepEqual(resolved.plan.parts[0].pages, [{ source: "source", page: 1 }])
    assert.deepEqual(resolved.aligned.parts, named.parts)
  }
}
processor.clearInputs()
processor.destroy()
console.log(
  JSON.stringify({ pages: provenance.pages.length, independentSources: sources.length, checks: cases.length }),
)
