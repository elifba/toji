// Runs WASM requests, captures Input references, and bounds reusable page and style results.

/// <reference lib="webworker" />
import type { Failure, Success, Request, Reply, Result, Provenance } from "./protocol.ts"
import type { Reference } from "./recipe.ts"

type Module = {
  HEAPU8: Uint8Array
  _malloc(size: number): number
  _free(pointer: number): void
  _toji_read(pointer: number, size: number): number
  _toji_style(handle: number, pointer: number, size: number, resetPointer: number, resetSize: number): void
  _toji_extract(handle: number, pointer: number, size: number): void
  _toji_preview(handle: number, page: number): void
  _toji_describe(handle: number): void
  _toji_reference(handle: number): void
  _toji_check_recipe_input(handle: number, id: number, idSize: number, recipe: number, recipeSize: number): void
  _toji_close(handle: number): void
  _toji_input(idPointer: number, idSize: number, pdfPointer: number, pdfSize: number): void
  _toji_clear_inputs(): void
  _toji_compose(pointer: number, size: number): void
  _toji_recipe_inputs(pointer: number, size: number): void
  _toji_resolve_recipe(pointer: number, size: number, force: number): void
  _toji_provenance(): number
  _toji_provenance_size(): number
  _toji_result(): number
  _toji_size(): number
  _toji_status(): number
}
let module: Module | undefined
let extracted: { input: string; pages: string; bytes: Uint8Array<ArrayBuffer> } | undefined
let preview: { input: number; handle: number } | undefined
let styled:
  | { input: Uint8Array<ArrayBuffer>; results: Map<string, { result: Result; size: number }>; size: number }
  | undefined
const styleLimit = 16 * 1024 * 1024
let busy = false
const encoder = new TextEncoder()
const decoder = new TextDecoder("utf-8", { fatal: true })

class OperationError extends Error {
  constructor(readonly failure: Failure) {
    super("Processor operation failed.")
  }
}

function result(wasm: Module): Uint8Array<ArrayBuffer> {
  const bytes = wasm.HEAPU8.slice(wasm["_toji_result"](), wasm["_toji_result"]() + wasm["_toji_size"]())
  const status = wasm["_toji_status"]()
  if (status) {
    const record = JSON.parse(decoder.decode(bytes))
    throw new OperationError(
      status === 1
        ? { kind: "processor", record }
        : { kind: "host", message: record.hostError ?? "WASM operation failed." },
    )
  }
  return bytes
}

function input<T>(wasm: Module, bytes: Uint8Array, call: (pointer: number, size: number) => T): T {
  const pointer = wasm["_malloc"](bytes.length || 1)
  if (!pointer) throw new Error("Cannot allocate the processing input.")
  try {
    wasm.HEAPU8.set(bytes, pointer)
    return call(pointer, bytes.length)
  } finally {
    wasm["_free"](pointer)
  }
}

function register(wasm: Module, inputs: Record<string, ArrayBuffer>) {
  wasm["_toji_clear_inputs"]()
  result(wasm)
  for (const [id, buffer] of Object.entries(inputs)) {
    input(wasm, encoder.encode(id), (idPointer, idSize) =>
      input(wasm, new Uint8Array(buffer), (pdfPointer, pdfSize) =>
        wasm["_toji_input"](idPointer, idSize, pdfPointer, pdfSize),
      ),
    )
    result(wasm)
  }
}

async function run(request: Request): Promise<Success> {
  if (!module) {
    const moduleUrl = new URL(/* @vite-ignore */ "../processor.mjs", import.meta.url).href
    const { default: create } = await import(/* @vite-ignore */ moduleUrl)
    module = await create({ locateFile: (name: string) => new URL(name, moduleUrl).href })
  }
  const wasm = module!
  let bytes =
    "opening" in request
      ? new Uint8Array(request.opening.bytes)
      : "preview" in request
        ? new Uint8Array(request.preview.bytes)
        : "bytes" in request
          ? new Uint8Array(request.bytes)
          : new Uint8Array(0)
  const selection = "bytes" in request ? request.changes?.buffer : undefined
  if (!selection) extracted = undefined
  const pages = selection ? JSON.stringify(selection.pages) : ""
  const cached = selection && extracted?.input === selection.input && extracted.pages === pages
  if (cached) bytes = extracted!.bytes
  let provenance: Provenance | undefined
  let handle = preview?.handle ?? 0
  let failed = false
  let styleKey: string | undefined
  let styleInput: Uint8Array<ArrayBuffer> | undefined
  function withInputs<T>(action: () => T): T {
    try {
      return action()
    } catch (error) {
      failed = true
      throw error
    } finally {
      try {
        wasm["_toji_clear_inputs"]()
        result(wasm)
      } catch (error) {
        // oxlint-disable-next-line no-unsafe-finally -- Fail successful work, but preserve an earlier operation error.
        if (!failed) throw error
      }
    }
  }
  function reuse(candidate: Uint8Array<ArrayBuffer>, key?: string): Result | undefined {
    if (styled && styled.input !== candidate) {
      let same = styled.input.length === candidate.length
      if (same) {
        const words = candidate.length >>> 2
        let index = 0
        if (words && styled.input.byteOffset % 4 === 0 && candidate.byteOffset % 4 === 0) {
          const a = new Uint32Array(styled.input.buffer, styled.input.byteOffset, words)
          const b = new Uint32Array(candidate.buffer, candidate.byteOffset, words)
          for (let i = 0; i < words; i++) {
            if (a[i] !== b[i]) {
              same = false
              break
            }
          }
          index = words << 2
        }
        for (; same && index < candidate.length; index++) same = styled.input[index] === candidate[index]
      }
      if (!same) styled = undefined
    }
    if (!key) return
    const reused = styled?.results.get(key)
    if (!reused) return
    styled!.results.delete(key)
    styled!.results.set(key, reused)
    return { ...reused.result, revision: request.revision, bytes: reused.result.bytes.slice(0) }
  }
  function open() {
    if (handle) return
    handle = input(wasm, bytes, (p, n) => wasm["_toji_read"](p, n))
    result(wasm)
    if (!handle) throw new Error("The processor returned no document handle.")
  }
  function close() {
    wasm["_toji_close"](handle)
    handle = 0
    result(wasm)
  }
  try {
    if (preview) {
      if (!("preview" in request) || request.preview.input !== preview.input) close()
      preview = undefined
    }
    if ("opening" in request) {
      open()
      wasm["_toji_describe"](handle)
      const description = JSON.parse(decoder.decode(result(wasm)))
      const binding = request.opening.binding
      if (binding) {
        input(wasm, encoder.encode(binding.input), (key, keySize) =>
          input(wasm, encoder.encode(binding.recipe), (p, n) =>
            wasm["_toji_check_recipe_input"](handle, key, keySize, p, n),
          ),
        )
        const check = JSON.parse(decoder.decode(result(wasm)))
        return { revision: request.revision, description, reference: check.reference, check }
      }
      wasm["_toji_reference"](handle)
      return { revision: request.revision, description, reference: JSON.parse(decoder.decode(result(wasm))) }
    }
    if ("recipe" in request) {
      styled = undefined
      return withInputs(() => {
        if (request.inputs) register(wasm, request.inputs)
        input(wasm, encoder.encode(request.recipe), (p, n) =>
          request.inputs
            ? wasm["_toji_resolve_recipe"](p, n, request.force ? 1 : 0)
            : wasm["_toji_recipe_inputs"](p, n),
        )
        const record = JSON.parse(decoder.decode(result(wasm)))
        return request.inputs
          ? { revision: request.revision, resolution: record }
          : { revision: request.revision, definitions: record }
      })
    }
    if ("preview" in request) {
      if (!handle && !bytes.length) throw new Error("The preview Input is unavailable.")
      open()
      wasm["_toji_preview"](handle, request.preview.page)
      const image = result(wasm).buffer
      preview = { input: request.preview.input, handle }
      handle = 0
      return { revision: request.revision, image }
    }
    if ("plan" in request) {
      const inputs = Object.values(request.inputs)
      if (inputs.length === 1) {
        styleInput = new Uint8Array(inputs[0])
        styleKey = JSON.stringify({ plan: request.plan, input: Object.keys(request.inputs)[0] })
        const reused = reuse(styleInput, styleKey)
        if (reused) return reused
      } else styled = undefined
      withInputs(() => {
        register(wasm, request.inputs)
        input(wasm, encoder.encode(JSON.stringify(request.plan)), (p, n) => wasm["_toji_compose"](p, n))
        bytes = result(wasm)
        provenance = JSON.parse(
          decoder.decode(
            wasm.HEAPU8.slice(wasm["_toji_provenance"](), wasm["_toji_provenance"]() + wasm["_toji_provenance_size"]()),
          ),
        )
      })
    }
    if (selection && !cached) {
      open()
      input(wasm, encoder.encode(pages), (p, n) => wasm["_toji_extract"](handle, p, n))
      bytes = result(wasm)
      close()
      extracted = { input: selection.input, pages, bytes }
    }
    if (
      "bytes" in request &&
      request.changes &&
      (request.changes.reset.length || Object.keys(request.changes.overrides).length)
    ) {
      const changes = request.changes
      styleKey = JSON.stringify({ overrides: changes.overrides, reset: changes.reset })
      styleInput = bytes
      const reused = reuse(bytes, styleKey)
      if (reused) return reused
      open()
      input(wasm, encoder.encode(JSON.stringify(changes.overrides)), (p, n) =>
        input(wasm, encoder.encode(JSON.stringify(changes.reset)), (resetPointer, resetSize) =>
          wasm["_toji_style"](handle, p, n, resetPointer, resetSize),
        ),
      )
      bytes = result(wasm)
      close()
    } else if ("bytes" in request) reuse(bytes)
    open()
    wasm["_toji_describe"](handle)
    const description = JSON.parse(decoder.decode(result(wasm)))
    let reference: Reference | undefined
    if ("bytes" in request && !request.changes) {
      wasm["_toji_reference"](handle)
      reference = JSON.parse(decoder.decode(result(wasm)))
    }
    const reply: Result = {
      revision: request.revision,
      bytes: (bytes === extracted?.bytes ? bytes.slice() : bytes).buffer as ArrayBuffer,
      description,
      reference,
      provenance,
    }
    if (styleKey && styleInput) {
      const size =
        reply.bytes.byteLength +
        encoder.encode(styleKey).length +
        encoder.encode(JSON.stringify({ description, provenance })).length
      if (styleInput.length + size <= styleLimit) {
        styled ??= { input: styleInput.slice(), results: new Map(), size: styleInput.length }
        while (styled.results.size && (styled.results.size >= 4 || styled.size + size > styleLimit)) {
          const first = styled.results.keys().next().value!
          styled.size -= styled.results.get(first)!.size
          styled.results.delete(first)
        }
        styled.results.set(styleKey, { result: { ...reply, bytes: reply.bytes.slice(0) }, size })
        styled.size += size
      }
    }
    return reply
  } catch (error) {
    failed = true
    throw error
  } finally {
    if (handle) {
      try {
        close()
      } catch (error) {
        // oxlint-disable-next-line no-unsafe-finally -- Fail successful work, but preserve an earlier operation error.
        if (!failed) throw error
      }
    }
  }
}

self.addEventListener("message", async (event: MessageEvent<Request>) => {
  const request = event.data
  let reply: Reply
  if (busy) {
    self.postMessage(
      {
        revision: request.revision,
        failure: { kind: "host", message: "A processing operation is already active." },
      },
      [],
    )
    return
  }
  busy = true
  try {
    reply = await run(request)
  } catch (error) {
    module = undefined
    extracted = undefined
    preview = undefined
    styled = undefined
    reply = {
      revision: request.revision,
      failure:
        error instanceof OperationError
          ? error.failure
          : {
              kind: "host",
              message: error instanceof Error ? error.message : "Processing worker failed.",
            },
    }
  } finally {
    busy = false
  }
  self.postMessage(reply, "bytes" in reply ? [reply.bytes] : "image" in reply ? [reply.image] : [])
})
