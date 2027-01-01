// Shares WASM processor loading, JSON decoding, and expected-failure helpers for parity scripts.

import assert from "node:assert/strict"
import { resolve } from "node:path"
import { pathToFileURL } from "node:url"

const decoder = new TextDecoder()

export const decodeJson = (bytes) => JSON.parse(decoder.decode(bytes))

export const decodeText = (bytes) => decoder.decode(bytes)

export async function loadProcessor(modulePath) {
  const { default: createProcessor, ProcessorError } = await import(pathToFileURL(resolve(modulePath)))
  const processor = await createProcessor()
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
  return { processor, expectFailure }
}
