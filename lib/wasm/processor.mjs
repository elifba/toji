// Own one Blood WASM session and stream inputs and results without duplicating full outputs.

const SCRATCH_LIMIT = 2 * 1024 * 1024
const encoder = new TextEncoder()
const decoder = new TextDecoder("utf-8", { fatal: true })

export class ProcessorError extends Error {
  constructor(status, failure) {
    super(failure.kind === "processor" ? failure.record.message : failure.message)
    this.name = "ProcessorError"
    this.status = status
    this.failure = failure
  }
}

function asBytes(value) {
  if (value instanceof Uint8Array) return value
  if (value instanceof ArrayBuffer) return new Uint8Array(value)
  if (typeof value === "string") return encoder.encode(value)
  throw new TypeError("Expected bytes or a UTF-8 string.")
}

async function instantiate(url) {
  if (url.protocol === "file:" && globalThis.process?.versions?.node) {
    const { readFile } = await import("node:fs/promises")
    return WebAssembly.instantiate(await readFile(url))
  }
  const response = await fetch(url)
  if (!response.ok) throw new Error(`Failed to fetch processor.wasm (HTTP ${response.status}).`)
  try {
    return await WebAssembly.instantiateStreaming(response.clone())
  } catch {
    return WebAssembly.instantiate(await response.arrayBuffer())
  }
}

export default async function createProcessor({ locateFile } = {}) {
  const url = new URL(locateFile?.("processor.wasm") ?? "processor.wasm", import.meta.url)
  const { instance } = await instantiate(url)
  const wasm = instance.exports
  // oxlint-disable-next-line no-underscore-dangle -- Emitted by LLVM/WASM runtime.
  if (typeof wasm.__wasm_call_ctors === "function") wasm.__wasm_call_ctors()
  const session = wasm.toji_create()
  if (!session) throw new Error("Cannot allocate the processor session.")
  let destroyed = false

  function ensureAlive() {
    if (destroyed) throw new Error("The processor session has been destroyed.")
  }

  function withInput(value, call) {
    const bytes = asBytes(value)
    if (!bytes.length) return call(0, 0)
    const pointer = wasm.blood_alloc(bytes.length, 16) >>> 0
    if (!pointer) throw new Error("Cannot allocate a processor input buffer.")
    let failed = false
    try {
      new Uint8Array(wasm.memory.buffer, pointer, bytes.length).set(bytes)
      return call(pointer, bytes.length)
    } catch (error) {
      failed = true
      throw error
    } finally {
      try {
        wasm.blood_free(pointer, bytes.length)
      } catch (error) {
        // oxlint-disable-next-line no-unsafe-finally -- Preserve the original call trap when cleanup also traps.
        if (!failed) throw error
      }
    }
  }

  function copyBytes(provenance) {
    const flag = provenance ? 1 : 0
    const total = wasm.toji_copy(session, flag, 0, 0, 0) >>> 0
    if (!total) return new Uint8Array(0)
    const chunkSize = Math.min(total, SCRATCH_LIMIT)
    const pointer = wasm.blood_alloc(chunkSize, 16) >>> 0
    if (!pointer) throw new Error("Cannot allocate a processor copy buffer.")
    let failed = false
    try {
      const output = new Uint8Array(total)
      let offset = 0
      while (offset < total) {
        const request = Math.min(chunkSize, total - offset)
        const copied = wasm.toji_copy(session, flag, offset, pointer, request) >>> 0
        if (!copied || copied > request) throw new Error("Incomplete processor result.")
        output.set(new Uint8Array(wasm.memory.buffer, pointer, copied), offset)
        offset += copied
      }
      return output
    } catch (error) {
      failed = true
      throw error
    } finally {
      try {
        wasm.blood_free(pointer, chunkSize)
      } catch (error) {
        // oxlint-disable-next-line no-unsafe-finally -- Preserve the original call trap when cleanup also traps.
        if (!failed) throw error
      }
    }
  }

  function checkVoid() {
    const status = wasm.toji_status(session) >>> 0
    if (status === 0) return
    const raw = copyBytes(false)
    let record
    try {
      record = JSON.parse(decoder.decode(raw))
    } catch {
      throw new ProcessorError(2, { kind: "host", message: "Malformed processor error record." })
    }
    if (status === 1) {
      if (
        !record ||
        typeof record !== "object" ||
        typeof record.code !== "string" ||
        !record.code.length ||
        typeof record.message !== "string" ||
        !record.message.length
      )
        throw new ProcessorError(2, { kind: "host", message: "Malformed processor error record." })
      throw new ProcessorError(1, { kind: "processor", record })
    }
    throw new ProcessorError(2, {
      kind: "host",
      message: typeof record?.hostError === "string" ? record.hostError : "WASM operation failed.",
    })
  }

  function checkAndCopy() {
    checkVoid()
    return copyBytes(false)
  }

  return {
    read(bytes) {
      ensureAlive()
      const handle = withInput(bytes, (p, n) => wasm.toji_read(session, p, n) >>> 0)
      checkVoid()
      if (!handle) throw new Error("The processor returned no document handle.")
      return handle
    },
    close(handle) {
      ensureAlive()
      wasm.toji_close(session, handle >>> 0)
      checkVoid()
    },
    inspect(handle) {
      ensureAlive()
      wasm.toji_inspect(session, handle >>> 0)
      return checkAndCopy()
    },
    describe(handle) {
      ensureAlive()
      wasm.toji_describe(session, handle >>> 0)
      return checkAndCopy()
    },
    recentDescribe() {
      ensureAlive()
      wasm.toji_recent_describe(session)
      return checkAndCopy()
    },
    fingerprint(handle) {
      ensureAlive()
      wasm.toji_fingerprint(session, handle >>> 0)
      return checkAndCopy()
    },
    reference(handle) {
      ensureAlive()
      wasm.toji_reference(session, handle >>> 0)
      return checkAndCopy()
    },
    checkRecipeInput(handle, id, recipe) {
      ensureAlive()
      withInput(id, (ip, is) =>
        withInput(recipe, (rp, rs) => wasm.toji_check_recipe_input(session, handle >>> 0, ip, is, rp, rs)),
      )
      return checkAndCopy()
    },
    preview(handle, page) {
      ensureAlive()
      wasm.toji_preview(session, handle >>> 0, page)
      return checkAndCopy()
    },
    style(handle, changes, reset) {
      ensureAlive()
      withInput(changes, (cp, cs) =>
        withInput(reset, (rp, rs) => wasm.toji_style(session, handle >>> 0, cp, cs, rp, rs)),
      )
      return checkAndCopy()
    },
    reset(handle, ids) {
      ensureAlive()
      const supplied = ids === undefined || ids === null ? 0 : 1
      withInput(supplied ? ids : new Uint8Array(0), (p, n) => wasm.toji_reset(session, handle >>> 0, p, n, supplied))
      return checkAndCopy()
    },
    extract(handle, pages) {
      ensureAlive()
      withInput(pages, (p, n) => wasm.toji_extract(session, handle >>> 0, p, n))
      return checkAndCopy()
    },
    input(id, bytes) {
      ensureAlive()
      withInput(id, (ip, is) => withInput(bytes, (bp, bs) => wasm.toji_input(session, ip, is, bp, bs)))
      checkVoid()
    },
    clearInputs() {
      ensureAlive()
      wasm.toji_clear_inputs(session)
      checkVoid()
    },
    compose(plan) {
      ensureAlive()
      withInput(plan, (p, n) => wasm.toji_compose(session, p, n))
      const bytes = checkAndCopy()
      return { bytes, provenance: copyBytes(true) }
    },
    recipeInputs(recipe) {
      ensureAlive()
      withInput(recipe, (p, n) => wasm.toji_recipe_inputs(session, p, n))
      return checkAndCopy()
    },
    resolveRecipe(recipe, force) {
      ensureAlive()
      withInput(recipe, (p, n) => wasm.toji_resolve_recipe(session, p, n, force ? 1 : 0))
      return checkAndCopy()
    },
    destroy() {
      if (destroyed) return
      destroyed = true
      wasm.toji_destroy(session)
    },
  }
}
