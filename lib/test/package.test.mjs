// Check provenance and replacement of installed files without building the processor.
import assert from "node:assert/strict"
import { createHash } from "node:crypto"
import { mkdirSync, mkdtempSync, readFileSync, readdirSync, rmSync, writeFileSync } from "node:fs"
import { join } from "node:path"
import { test } from "node:test"
import { install } from "../../tools/install.mjs"
import { wasmFiles } from "../../tools/package.mjs"

test("WASM installation requires matching build provenance and preserves the last good package", (t) => {
  mkdirSync(".local/tmp/test", { recursive: true })
  const root = mkdtempSync(".local/tmp/test/package-")
  t.after(() => rmSync(root, { recursive: true, force: true }))
  const destination = join(root, "wasm")
  const publish = () => install(destination, (stage) => wasmFiles(root, stage, "1.0.0"))
  const files = {}
  for (const [name, data] of Object.entries({ "processor.mjs": "WASM loader", "processor.wasm": "\0asm" })) {
    writeFileSync(join(root, name), data)
    files[name] = createHash("sha256").update(data).digest("hex")
  }
  assert.throws(publish, /provenance is missing/)
  const record = (blood) => writeFileSync(join(root, "processor-provenance.json"), JSON.stringify({ blood, files }))
  record("2.0.0")
  assert.throws(publish, /different Blood version/)
  record("1.0.0")
  mkdirSync(destination)
  writeFileSync(join(destination, "obsolete.txt"), "Old package")
  publish()
  assert.deepEqual(readdirSync(destination).toSorted(), Object.keys(files))
  writeFileSync(join(root, "processor.wasm"), "Different WASM module")
  assert.throws(publish, /files differ from their build provenance/)
  assert.equal(readFileSync(join(destination, "processor.wasm"), "utf8"), "\0asm")
  assert.deepEqual(readdirSync(destination).toSorted(), Object.keys(files))
})
