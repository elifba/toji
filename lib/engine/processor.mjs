// Own one Blood session and the input and result buffers for a processor worker.

export default async function createProcessor({ locateFile } = {}) {
  const url = new URL(locateFile?.("processor.wasm") ?? "processor.wasm", import.meta.url)
  const { instance } =
    url.protocol === "file:" && globalThis.process?.versions?.node
      ? await WebAssembly.instantiate(await (await import("node:fs/promises")).readFile(url))
      : await WebAssembly.instantiateStreaming(fetch(url))
  const wasm = instance.exports
  wasm["__wasm_call_ctors"]()
  const session = wasm.toji_create()
  if (!session) throw new Error("Cannot allocate the processor session.")
  const sizes = new Map()
  function allocate(size) {
    const pointer = wasm.blood_alloc(size, 16) >>> 0
    if (!pointer) throw new Error("Cannot allocate a processor buffer.")
    sizes.set(pointer, size)
    return pointer
  }
  function free(pointer) {
    if (!pointer) return
    const size = sizes.get(pointer)
    if (size === undefined) throw new Error("Unknown processor buffer.")
    sizes.delete(pointer)
    wasm.blood_free(pointer, size)
  }
  function copy(provenance) {
    const size = wasm.toji_copy(session, provenance, 0, 0)
    if (!size) return 0
    const pointer = allocate(size)
    wasm.toji_copy(session, provenance, pointer, size)
    return pointer
  }
  let result = 0
  let provenance = 0
  const api = {
    get HEAPU8() {
      return new Uint8Array(wasm.memory.buffer)
    },
    _malloc: allocate,
    _free: free,
    _toji_result: () => result,
    _toji_size: () => sizes.get(result) ?? 0,
    _toji_provenance: () => provenance,
    _toji_provenance_size: () => sizes.get(provenance) ?? 0,
    _toji_status: () => wasm.toji_status(session),
  }
  for (const key of [
    "_toji_read",
    "_toji_close",
    "_toji_describe",
    "_toji_preview",
    "_toji_style",
    "_toji_reset",
    "_toji_extract",
    "_toji_fingerprint",
    "_toji_reference",
    "_toji_input",
    "_toji_clear_inputs",
    "_toji_compose",
    "_toji_recipe_inputs",
    "_toji_check_recipe_input",
    "_toji_resolve_recipe",
  ]) {
    const operation = wasm[key.slice(1)]
    api[key] = (...args) => {
      free(result)
      free(provenance)
      result = provenance = 0
      const value = operation(session, ...args)
      result = copy(false)
      if (key === "_toji_compose") provenance = copy(true)
      return value
    }
  }
  return api
}
