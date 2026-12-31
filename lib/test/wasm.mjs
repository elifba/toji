#!/usr/bin/env node
import { readFile, writeFile } from "node:fs/promises"
import assert from "node:assert/strict"
import { createHash } from "node:crypto"
import { dirname, join, resolve } from "node:path"
import { pathToFileURL } from "node:url"

const [modulePath, input, nativeDescription, output] = process.argv.slice(2)
const { default: createProcessor, ProcessorError } = await import(pathToFileURL(resolve(modulePath)))
const processor = await createProcessor()
const pdf = new Uint8Array(await readFile(input))
const encoder = new TextEncoder()
const decoder = new TextDecoder()
const decodeJson = (bytes) => JSON.parse(decoder.decode(bytes))

function expectFailure(action, status = 1, code = undefined) {
  let caught
  try {
    action()
  } catch (error) {
    caught = error
  }
  assert.ok(caught instanceof ProcessorError, `Expected ProcessorError, got ${caught}`)
  assert.equal(caught.status, status)
  if (status === 1) {
    assert.equal(caught.failure.kind, "processor")
    if (code !== undefined) assert.equal(caught.failure.record.code, code)
    return caught.failure.record
  }
  return caught.failure
}

const style = (handle, apply, reset) => processor.style(handle, JSON.stringify(apply), JSON.stringify(reset))
const patch = (handle, overrides) => processor.style(handle, overrides, "[]")

let handle = processor.read(pdf)
assert.ok(handle)
const description = decodeJson(processor.describe(handle))
assert.deepEqual(description, JSON.parse(await readFile(nativeDescription, "utf8")))
const request = JSON.stringify({
  width: 0.2,
  color: "#123456",
  opacity: 0.65,
  "guide-display": "inline",
  "guide-fill": 0.4,
  "guide-color": "#FF0000",
  "fill-opacity": 0.2,
  "fill-color": "#00FF00",
})
const editedBytes = patch(handle, request)
await writeFile(output, editedBytes)
processor.close(handle)
const editedHandle = processor.read(editedBytes)
assert.ok(editedHandle > handle)
const editedDescription = decodeJson(processor.describe(editedHandle))
assert.equal(editedDescription.parameters.color.parameter.value, "#123456")
assert.equal(editedDescription.parameters.opacity.parameter.value, 0.65)
processor.close(editedHandle)
const styleHandle = processor.read(editedBytes)
assert.ok(styleHandle)
const styledBytes = style(styleHandle, { color: "#ABCDEF", opacity: 0.5 }, ["width", "color"])
await writeFile(join(dirname(output), "wasm-styled.pdf"), styledBytes)
// Applying the existing value wins over its reset and preserves exact bytes.
assert.deepEqual(style(styleHandle, { color: "#123456" }, ["color"]), editedBytes)
for (const [apply, reset] of [
  [{ color: "#ABCDEF" }, ["width", "width"]],
  [{ color: "#ABCDEF" }, ["unknown"]],
  [{ opacity: 2 }, ["color"]],
  [{}, {}],
  [[], []],
]) {
  expectFailure(() => style(styleHandle, apply, reset), 1, "invalid-request")
}
assert.deepEqual(decodeJson(processor.describe(styleHandle)), editedDescription)
processor.close(styleHandle)
handle = processor.read(pdf)
assert.deepEqual(processor.reset(handle, "[]"), pdf)
assert.deepEqual(processor.reset(handle, '["color","width"]'), pdf)
// style() and reset() leave the validated Input immutable across repeated operations.
assert.deepEqual(patch(handle, request), new Uint8Array(await readFile(output)))
expectFailure(() => processor.reset(handle, '["opacity","opacity"]'), 1, "invalid-request")
for (const [name, pages] of [
  ["pristine", [0]],
  ["ordinary", [1]],
  ["reverse", [1, 0]],
]) {
  await writeFile(join(dirname(output), `wasm-extracted-${name}.pdf`), processor.extract(handle, JSON.stringify(pages)))
}
assert.deepEqual(processor.extract(handle, "[0,1]"), pdf)
const selectionError = expectFailure(() => processor.extract(handle, "[0,0]"), 1, "invalid-request")
assert.equal(selectionError.location, "/1")
expectFailure(() => patch(handle, '{"opacity":2}'), 1, "invalid-request")
processor.close(handle)
expectFailure(() => processor.describe(handle), 2)
const second = processor.read(pdf)
assert.ok(second > handle)
assert.deepEqual(patch(second, request), editedBytes)
processor.close(second)
// An earlier Input can reopen after a changed result without sharing its selected styles.
const originalAgain = processor.read(pdf)
assert.ok(originalAgain > second)
assert.deepEqual(decodeJson(processor.describe(originalAgain)), description)
processor.close(originalAgain)
const corruptInput = pdf.slice()
corruptInput[0] = 0
expectFailure(() => processor.read(corruptInput), 1)
// A same-sized mutation must never reuse the validated result's description.
const tampered = editedBytes.slice()
tampered[0] = 0
expectFailure(() => processor.read(tampered), 1, "pdf-syntax")
const reopened = processor.read(editedBytes)
assert.ok(reopened > second)
assert.deepEqual(decodeJson(processor.describe(reopened)), editedDescription)
processor.close(reopened)
const sharedPdf = new Uint8Array(await readFile(join(dirname(nativeDescription), "shared.pdf")))
const sharedHandle = processor.read(sharedPdf)
assert.ok(sharedHandle)
const sharedEdited = patch(sharedHandle, '{"color":"#123456"}')
await writeFile(join(dirname(output), "wasm-shared-edited.pdf"), sharedEdited)
processor.close(sharedHandle)
// Reopened results keep each occurrence's style and resources independent.
const sharedChanged = processor.read(sharedEdited)
assert.ok(sharedChanged)
const sharedChangedBytes = patch(sharedChanged, '{"other-opacity":0.4}')
processor.close(sharedChanged)
const sharedReset = processor.read(sharedChangedBytes)
assert.ok(sharedReset)
const sharedDescription = decodeJson(processor.describe(sharedReset))
assert.equal(sharedDescription.parameters.color.parameter.value, "#123456")
assert.equal(sharedDescription.parameters["other-opacity"].parameter.value, 0.4)
await writeFile(join(dirname(output), "wasm-shared-chained.pdf"), processor.reset(sharedReset, '["color"]'))
processor.close(sharedReset)
const densePdf = new Uint8Array(await readFile(join(dirname(nativeDescription), "dense-manifest.pdf")))
const denseHandle = processor.read(densePdf)
assert.ok(denseHandle)
const denseEdited = patch(denseHandle, '{"opacity":0.65}')
processor.close(denseHandle)
const denseReopened = processor.read(denseEdited)
assert.ok(denseReopened)
const denseDescription = decodeJson(processor.describe(denseReopened))
assert.equal(denseDescription.groups.length, 17_000)
assert.equal(denseDescription.parameters.opacity.parameter.value, 0.65)
processor.close(denseReopened)
const precisePdf = new Uint8Array(await readFile(join(dirname(nativeDescription), "precise-baselines.pdf")))
const preciseHandle = processor.read(precisePdf)
assert.ok(preciseHandle)
const preciseDescription = decodeJson(processor.describe(preciseHandle))
assert.deepEqual(preciseDescription.parameters.opacity.baseline, { kind: "uniform", value: 0.123456789 })
assert.equal(preciseDescription.parameters["guide-width"].baseline.kind, "uniform")
assert.ok(preciseDescription.parameters["guide-width"].baseline.value > 0)
processor.close(preciseHandle)
const opaquePdf = new Uint8Array(await readFile(join(dirname(nativeDescription), "opaque-identities.pdf")))
const opaqueOpacity = 'opacity"\\雪/~'
const opaqueHandle = processor.read(opaquePdf)
assert.ok(opaqueHandle)
const opaqueEdited = patch(opaqueHandle, JSON.stringify({ [opaqueOpacity]: 0.65 }))
processor.close(opaqueHandle)
const opaqueReopened = processor.read(opaqueEdited)
assert.ok(opaqueReopened)
const opaqueDescription = decodeJson(processor.describe(opaqueReopened))
assert.equal(opaqueDescription.parameters[opaqueOpacity].parameter.value, 0.65)
processor.close(opaqueReopened)
for (const name of [
  "different-alpha.pdf",
  "scope-alpha.pdf",
  "ineligible-targets.pdf",
  "duplicate-fill-spelling.pdf",
  "invalid-resources.pdf",
]) {
  const invalid = new Uint8Array(await readFile(join(dirname(nativeDescription), name)))
  expectFailure(() => processor.read(invalid), 1, "invalid-contract")
}
const expandedLimit = new Uint8Array(await readFile(join(dirname(nativeDescription), "expanded-limit.pdf")))
expectFailure(() => processor.read(expandedLimit), 1, "limit-exceeded")
const expandedText = new Uint8Array(await readFile(join(dirname(nativeDescription), "expanded-text-limit.pdf")))
expectFailure(() => processor.read(expandedText), 1, "limit-exceeded")
const labelsPdf = new Uint8Array(await readFile(join(dirname(nativeDescription), "extraction-pages.pdf")))
const labelsHandle = processor.read(labelsPdf)
assert.ok(labelsHandle)
assert.equal(decodeJson(processor.describe(labelsHandle)).pages[0].label, "Practice-i")
processor.close(labelsHandle)
const ordinary = new Uint8Array(await readFile(join(dirname(nativeDescription), "ordinary.pdf")))
const plain = processor.read(ordinary)
assert.ok(plain)
assert.deepEqual(decodeJson(processor.describe(plain)), {
  version: 1,
  pageCount: 2,
  pages: [{}, {}],
  parameters: {},
})
await writeFile(join(dirname(output), "wasm-ordinary-reverse.pdf"), processor.extract(plain, "[1,0]"))
expectFailure(() => patch(plain, "{}"), 1, "missing-contract")
processor.close(plain)
const previewPdf = new Uint8Array(await readFile(join(dirname(nativeDescription), "preview.pdf")))
const previewHandle = processor.read(previewPdf)
assert.ok(previewHandle)
const previewDescription = decodeJson(processor.describe(previewHandle))
assert.deepEqual(previewDescription.pages[0].preview, { file: "page.png", width: 1, height: 1 })
const previewBytes = processor.preview(previewHandle, 0)
assert.equal(
  Buffer.from(previewBytes).toString("base64"),
  "iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAIAAACQd1PeAAAADElEQVR4nGNgYGAAAAAEAAH2FzhVAAAAAElFTkSuQmCC",
)
assert.deepEqual(processor.preview(previewHandle, 1), previewBytes)
for (const page of [-1, 0.5, NaN, Infinity, 2]) {
  expectFailure(() => processor.preview(previewHandle, page), 1)
}
assert.deepEqual(processor.preview(previewHandle, 0), previewBytes)
const changedPreviewBytes = patch(previewHandle, '{"opacity":0.4}')
processor.close(previewHandle)
const previewChanged = processor.read(changedPreviewBytes)
assert.ok(previewChanged)
assert.equal(processor.preview(previewChanged, 0).length, 0)
assert.deepEqual(processor.preview(previewChanged, 1), previewBytes)
processor.close(previewChanged)
const scopedPreviewPdf = new Uint8Array(await readFile(join(dirname(nativeDescription), "preview-scope.pdf")))
const scopedPreviewHandle = processor.read(scopedPreviewPdf)
assert.ok(scopedPreviewHandle)
const scopedPreviewBytes = patch(scopedPreviewHandle, '{"opacity":0.4}')
processor.close(scopedPreviewHandle)
const scopedPreviewChanged = processor.read(scopedPreviewBytes)
assert.ok(scopedPreviewChanged)
assert.equal(processor.preview(scopedPreviewChanged, 0).length, 0)
assert.deepEqual(processor.preview(scopedPreviewChanged, 1), previewBytes)
processor.close(scopedPreviewChanged)
const densePreviewPdf = new Uint8Array(await readFile(join(dirname(nativeDescription), "preview-dense-changed.pdf")))
const densePreviewHandle = processor.read(densePreviewPdf)
assert.ok(densePreviewHandle)
const densePreviewExtracted = processor.extract(densePreviewHandle, "[0]")
await writeFile(join(dirname(output), "wasm-preview-dense-extracted.pdf"), densePreviewExtracted)
processor.close(densePreviewHandle)
const densePreviewChanged = processor.read(densePreviewExtracted)
assert.ok(densePreviewChanged)
assert.equal(processor.preview(densePreviewChanged, 0).length, 0)
processor.close(densePreviewChanged)
const fanoutPdf = new Uint8Array(await readFile(join(dirname(nativeDescription), "preview-fanout.pdf")))
const fanoutOriginal = fanoutPdf.slice()
expectFailure(() => processor.read(fanoutPdf), 1, "limit-exceeded")
assert.deepEqual(fanoutPdf, fanoutOriginal)
const recovered = processor.read(densePreviewPdf)
assert.ok(recovered)
assert.deepEqual(processor.extract(recovered, "[0,1]"), densePreviewPdf)
processor.close(recovered)

const plan = new Uint8Array(await readFile(join(dirname(output), "plan.json")))
for (const invalid of ["", "bad\nID", "bad\u007fID", "bad\u0085ID", "bad\u009fID"]) {
  expectFailure(() => processor.input(invalid, pdf), 1, "invalid-request")
}
expectFailure(() => processor.input(new Uint8Array([0xff]), pdf), 1, "invalid-request")
processor.input(encoder.encode("Türkçe"), pdf)
processor.clearInputs()
processor.input("input", pdf)
const composed = processor.compose(plan)
await writeFile(join(dirname(output), "wasm-composed.pdf"), composed.bytes)
assert.deepEqual(
  decodeJson(composed.provenance),
  JSON.parse(await readFile(join(dirname(output), "composition-provenance.json"), "utf8")),
)
// The worker clears registered Inputs before opening the independent composed result.
processor.clearInputs()
const composedHandle = processor.read(composed.bytes)
assert.ok(composedHandle)
const composedDescription = JSON.parse(await readFile(join(dirname(output), "composition-description.json"), "utf8"))
assert.deepEqual(decodeJson(processor.describe(composedHandle)), composedDescription)
await writeFile(join(dirname(output), "wasm-composed-reset.pdf"), processor.reset(composedHandle))
processor.close(composedHandle)
processor.input("input", pdf)
expectFailure(() => processor.compose('{"version":2,"sources":{},"parts":[]}'), 1)
// Failed jobs retain registered Inputs; clearing them releases the binding.
processor.compose(plan)
processor.clearInputs()
const corruptComposition = composed.bytes.slice()
corruptComposition[0] = 0
expectFailure(() => processor.read(corruptComposition), 1, "pdf-syntax")
const recoveredComposition = processor.read(composed.bytes)
assert.ok(recoveredComposition)
assert.deepEqual(decodeJson(processor.describe(recoveredComposition)), composedDescription)
processor.close(recoveredComposition)
expectFailure(() => processor.compose(plan), 1)
const blanksPlan = JSON.stringify({
  version: 1,
  sources: {},
  parts: [{ pages: [{ blank: { width: 210, height: 297 } }], copies: 3, front: true }],
})
const blankBytes = processor.compose(blanksPlan).bytes
processor.clearInputs()
const blankHandle = processor.read(blankBytes)
assert.ok(blankHandle)
assert.deepEqual(decodeJson(processor.describe(blankHandle)), {
  version: 1,
  pageCount: 6,
  pages: Array.from({ length: 6 }, (_, index) => ({ label: String(index + 1) })),
  parameters: {},
})
expectFailure(() => patch(blankHandle, "{}"), 1, "missing-contract")
processor.close(blankHandle)
for (const [file, overrides] of [
  ["empty-moves.pdf", { "guide-fill": 0.6 }],
  ["profiles.pdf", { width: 0.15, "guide-color": "#A9A9A9", "guide-fill": 0.4 }],
  ["fixed-visibility.pdf", { width: 0.2, "guide-fill": 0.4, "fill-color": "#00FF00" }],
]) {
  const bytes = new Uint8Array(await readFile(join(dirname(nativeDescription), file)))
  const document = processor.read(bytes)
  assert.ok(document)
  const original = decodeJson(processor.describe(document))
  if (file === "fixed-visibility.pdf") {
    assert.deepEqual(
      original,
      JSON.parse(await readFile(join(dirname(nativeDescription), "fixed-visibility-description.json"), "utf8")),
    )
  }
  if (file === "profiles.pdf") {
    assert.deepEqual(
      original,
      JSON.parse(await readFile(join(dirname(nativeDescription), "profiles-description.json"), "utf8")),
    )
  }
  const changed = patch(document, JSON.stringify(overrides))
  if (file === "fixed-visibility.pdf")
    await writeFile(join(dirname(output), "wasm-fixed-visibility-edited.pdf"), changed)
  processor.close(document)
  const changedDocument = processor.read(changed)
  assert.ok(changedDocument)
  assert.deepEqual(decodeJson(processor.describe(changedDocument)).profileSets, original.profileSets)
  processor.close(changedDocument)
}
for (const name of ["fill-only", "fill-mixed"]) {
  const bytes = new Uint8Array(await readFile(join(dirname(nativeDescription), `${name}.pdf`)))
  const document = processor.read(bytes)
  assert.ok(document)
  processor.input("input", bytes)
  for (const index of [0, 1]) {
    await writeFile(
      join(dirname(output), `wasm-${name}-extracted-${index}.pdf`),
      processor.extract(document, JSON.stringify([index])),
    )
    const selection = JSON.stringify({
      version: 1,
      sources: { original: { input: "input", overrides: {} } },
      parts: [{ pages: [{ source: "original", page: index }] }],
    })
    await writeFile(join(dirname(output), `wasm-${name}-composed-${index}.pdf`), processor.compose(selection).bytes)
  }
  processor.close(document)
  processor.clearInputs()
}
console.log(
  JSON.stringify({ wasm: true, description: true, extraction: true, profiles: true, emptyReset: true, lifetime: true }),
)

// Shared Input instances use one byte budget, including Recipe resolution.
const large = new Uint8Array(await readFile(join(dirname(nativeDescription), "large-input.pdf")))
const largePlan = {
  version: 1,
  sources: { a: { input: "book", overrides: {} }, b: { input: "book", overrides: {} } },
  parts: [
    {
      pages: [
        { source: "a", page: 0 },
        { source: "b", page: 1 },
      ],
    },
  ],
}
processor.clearInputs()
processor.input("book", large)
const largeRecipe = {
  ...largePlan,
  inputs: { book: { sha256: createHash("sha256").update(large).digest("hex") } },
  sources: { a: { input: "book" }, b: { input: "book" } },
}
const resolution = decodeJson(processor.resolveRecipe(JSON.stringify(largeRecipe), false))
assert.deepEqual(resolution.plan.sources, largePlan.sources)
await writeFile(
  join(dirname(output), "wasm-large-shared.pdf"),
  processor.compose(JSON.stringify(resolution.plan)).bytes,
)
expectFailure(() => processor.input("other", large), 1, "limit-exceeded")
processor.clearInputs()

const largePreview = new Uint8Array(await readFile(join(dirname(nativeDescription), "large-preview.pdf")))
const largePreviewHandle = processor.read(largePreview)
assert.ok(largePreviewHandle)
assert.deepEqual(
  processor.preview(largePreviewHandle, 0),
  new Uint8Array(await readFile(join(dirname(nativeDescription), "large-preview.png"))),
)
processor.close(largePreviewHandle)

const navigationCases = JSON.parse(await readFile(join(dirname(output), "navigation-cases.json"), "utf8"))
for (const entry of navigationCases) {
  processor.clearInputs()
  const bytes = new Uint8Array(await readFile(join(dirname(output), entry.source)))
  processor.input("book", bytes)
  if (entry.error) {
    const error = expectFailure(() => processor.compose(JSON.stringify(entry.plan)), 1)
    assert.deepEqual(error, entry.error)
  } else {
    await writeFile(
      join(dirname(output), `navigation-${entry.name}-wasm.pdf`),
      processor.compose(JSON.stringify(entry.plan)).bytes,
    )
  }
}
processor.clearInputs()
processor.destroy()
