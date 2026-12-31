// Runs WASM requests, captures Input references, and bounds reusable page and style results.

/// <reference lib="webworker" />
import type { Failure, Success, Request, Reply, Result, Provenance } from "./protocol.ts"
import type { Reference } from "./recipe.ts"

type ProcessorModule = {
  read(bytes: Uint8Array): number
  close(handle: number): void
  describe(handle: number): Uint8Array<ArrayBuffer>
  recentDescribe(): Uint8Array<ArrayBuffer>
  reference(handle: number): Uint8Array<ArrayBuffer>
  checkRecipeInput(handle: number, id: string, recipe: string): Uint8Array<ArrayBuffer>
  preview(handle: number, page: number): Uint8Array<ArrayBuffer>
  style(handle: number, changes: string, reset: string): Uint8Array<ArrayBuffer>
  extract(handle: number, pages: string): Uint8Array<ArrayBuffer>
  input(id: string, bytes: Uint8Array): void
  clearInputs(): void
  compose(plan: string): { bytes: Uint8Array<ArrayBuffer>; provenance: Uint8Array<ArrayBuffer> }
  recipeInputs(recipe: string): Uint8Array<ArrayBuffer>
  resolveRecipe(recipe: string, force: boolean): Uint8Array<ArrayBuffer>
  destroy?(): void
}

let module: ProcessorModule | undefined
let extracted: { input: string; pages: string; bytes: Uint8Array<ArrayBuffer> } | undefined
let activeDoc:
  | { kind: "source" | "buffer" | "preview"; key: string | number; handle: number; bytes?: Uint8Array<ArrayBuffer> }
  | undefined
let styled:
  | { input: Uint8Array<ArrayBuffer>; results: Map<string, { result: Result; size: number }>; size: number }
  | undefined
const styleLimit = 16 * 1024 * 1024
let busy = false
const encoder = new TextEncoder()
const decoder = new TextDecoder("utf-8", { fatal: true })

function isFailure(value: unknown): value is Failure {
  if (typeof value !== "object" || value === null || !("kind" in value)) return false
  if (value.kind === "processor") return "record" in value && typeof value.record === "object" && value.record !== null
  return value.kind === "host" && "message" in value && typeof value.message === "string"
}

function failureFrom(error: unknown): Failure {
  if (typeof error === "object" && error !== null && "failure" in error && isFailure(error.failure))
    return error.failure
  return {
    kind: "host",
    message: error instanceof Error ? error.message : "Processing worker failed.",
  }
}

function register(wasm: ProcessorModule, inputs: Record<string, ArrayBuffer>): void {
  wasm.clearInputs()
  for (const [id, buffer] of Object.entries(inputs)) wasm.input(id, new Uint8Array(buffer))
}

async function run(request: Request): Promise<Success> {
  if (!module) {
    const moduleUrl = new URL(/* @vite-ignore */ "../processor.mjs", import.meta.url).href
    const { default: create } = (await import(/* @vite-ignore */ moduleUrl)) as {
      default: (options: { locateFile: (name: string) => string }) => Promise<ProcessorModule>
    }
    module = await create({ locateFile: (name: string) => new URL(name, moduleUrl).href })
  }
  const wasm = module
  let bytes: Uint8Array<ArrayBuffer> =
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
  const cached = Boolean(selection && extracted?.input === selection.input && extracted.pages === pages)
  if (cached && extracted) bytes = extracted.bytes
  let provenance: Provenance | undefined
  let provenanceSize = 0
  let handle = activeDoc?.handle ?? 0
  let kept = activeDoc
  activeDoc = undefined
  let failed = false
  let styleKey: string | undefined
  let styleInput: Uint8Array<ArrayBuffer> | undefined
  let keepKind: "source" | "buffer" | "preview" | undefined
  let keepKey: string | number | undefined
  let keepBytes: Uint8Array<ArrayBuffer> | undefined
  function withInputs<T>(action: () => T): T {
    try {
      return action()
    } catch (error) {
      failed = true
      throw error
    } finally {
      try {
        wasm.clearInputs()
      } catch (error) {
        // oxlint-disable-next-line no-unsafe-finally -- Fail successful work, but preserve an earlier operation error.
        if (!failed) throw error
      }
    }
  }
  function reuse(candidate: Uint8Array<ArrayBuffer>, key?: string): Result | undefined {
    if (candidate.length === 0) return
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
    if (!key || !styled) return
    const reused = styled.results.get(key)
    if (!reused) return
    styled.results.delete(key)
    styled.results.set(key, reused)
    return { ...reused.result, revision: request.revision, bytes: reused.result.bytes.slice(0) }
  }
  function open(): void {
    if (handle) return
    handle = wasm.read(bytes)
    if (!handle) throw new Error("The processor returned no document handle.")
  }
  function close(): void {
    const active = handle
    handle = 0
    kept = undefined
    if (active) wasm.close(active)
  }
  function matchesActive(kind: "source" | "buffer" | "preview", key: string | number | undefined): boolean {
    return Boolean(handle && kept?.kind === kind && key !== undefined && kept.key === key)
  }
  try {
    if ("opening" in request) {
      if (handle) close()
      open()
      const description = JSON.parse(decoder.decode(wasm.describe(handle)))
      const sourceId = request.opening.sourceId
      let reply: Success
      const binding = request.opening.binding
      if (binding) {
        const check = JSON.parse(decoder.decode(wasm.checkRecipeInput(handle, binding.input, binding.recipe)))
        reply = { revision: request.revision, description, reference: check.reference, check }
      } else {
        reply = {
          revision: request.revision,
          description,
          reference: JSON.parse(decoder.decode(wasm.reference(handle))),
        }
      }
      if (sourceId !== undefined) {
        activeDoc = {
          kind: "source",
          key: sourceId,
          handle,
          bytes: bytes.length <= styleLimit ? bytes.slice() : undefined,
        }
        handle = 0
      }
      return reply
    }
    if ("recipe" in request) {
      if (handle) close()
      styled = undefined
      return withInputs(() => {
        if (request.inputs) register(wasm, request.inputs)
        const raw = request.inputs
          ? wasm.resolveRecipe(request.recipe, Boolean(request.force))
          : wasm.recipeInputs(request.recipe)
        const record = JSON.parse(decoder.decode(raw))
        return request.inputs
          ? { revision: request.revision, resolution: record }
          : { revision: request.revision, definitions: record }
      })
    }
    if ("preview" in request) {
      if (!matchesActive("preview", request.preview.input)) {
        if (handle) close()
        if (!bytes.length) throw new Error("The preview Input is unavailable.")
        open()
      }
      const image = wasm.preview(handle, request.preview.page).buffer
      activeDoc = { kind: "preview", key: request.preview.input, handle }
      handle = 0
      return { revision: request.revision, image }
    }
    if ("plan" in request) {
      if (handle) close()
      const inputs = Object.values(request.inputs)
      if (inputs.length === 1 && inputs[0]) {
        styleInput = new Uint8Array(inputs[0])
        styleKey = JSON.stringify({ plan: request.plan, input: Object.keys(request.inputs)[0] })
        const reused = reuse(styleInput, styleKey)
        if (reused) return reused
      } else styled = undefined
      withInputs(() => {
        register(wasm, request.inputs)
        const composed = wasm.compose(JSON.stringify(request.plan))
        bytes = composed.bytes
        provenanceSize = composed.provenance.byteLength
        provenance = JSON.parse(decoder.decode(composed.provenance))
      })
      let descriptionBytes: Uint8Array<ArrayBuffer> | undefined
      try {
        descriptionBytes = wasm.recentDescribe()
      } catch {
        open()
        descriptionBytes = wasm.describe(handle)
        close()
      }
      const description = JSON.parse(decoder.decode(descriptionBytes))
      const reply: Result = { revision: request.revision, bytes: bytes.buffer, description, provenance }
      if (styleKey && styleInput) {
        const size =
          reply.bytes.byteLength + encoder.encode(styleKey).length + descriptionBytes.byteLength + provenanceSize
        if (styleInput.length + size <= styleLimit) {
          styled ??= { input: styleInput.slice(), results: new Map(), size: styleInput.length }
          while (styled.results.size && (styled.results.size >= 4 || styled.size + size > styleLimit)) {
            const first = styled.results.keys().next().value
            if (first === undefined) break
            const evicted = styled.results.get(first)
            styled.size -= evicted?.size ?? 0
            styled.results.delete(first)
          }
          styled.results.set(styleKey, { result: { ...reply, bytes: reply.bytes.slice(0) }, size })
          styled.size += size
        }
      }
      return reply
    }
    if (selection) {
      const bufferKey = `${selection.input}:${pages}`
      if (cached) {
        if (!matchesActive("buffer", bufferKey)) {
          if (handle) close()
          open()
        }
      } else {
        if (handle) close()
        open()
        bytes = wasm.extract(handle, pages)
        close()
        extracted = { input: selection.input, pages, bytes }
        open()
      }
      keepKind = "buffer"
      keepKey = bufferKey
      keepBytes = extracted?.bytes && extracted.bytes.length <= styleLimit ? extracted.bytes : undefined
    } else {
      if (!matchesActive("source", request.sourceId)) {
        if (handle) close()
        if (!bytes.length) throw new Error("The Input document is unavailable.")
        open()
      }
      if (request.sourceId !== undefined) {
        keepKind = "source"
        keepKey = request.sourceId
        keepBytes = bytes.length > 0 ? (bytes.length <= styleLimit ? bytes.slice() : undefined) : kept?.bytes
      }
    }
    let descriptionBytes: Uint8Array<ArrayBuffer>
    let reference: Reference | undefined
    const hasChanges = Boolean(
      request.changes && (request.changes.reset.length || Object.keys(request.changes.overrides).length),
    )
    if (hasChanges && request.changes) {
      const changes = request.changes
      styleKey = JSON.stringify({ overrides: changes.overrides, reset: changes.reset })
      styleInput = bytes.length > 0 ? bytes : keepBytes
      if (styleInput && styleInput.length > 0) {
        const reused = reuse(styleInput, styleKey)
        if (reused) {
          if (keepKind && keepKey !== undefined) {
            activeDoc = { kind: keepKind, key: keepKey, handle, bytes: keepBytes }
            handle = 0
          }
          return reused
        }
      } else if (styled) {
        const reused = styled.results.get(styleKey)
        if (reused) {
          styled.results.delete(styleKey)
          styled.results.set(styleKey, reused)
          if (keepKind && keepKey !== undefined) {
            activeDoc = { kind: keepKind, key: keepKey, handle, bytes: keepBytes }
            handle = 0
          }
          return { ...reused.result, revision: request.revision, bytes: reused.result.bytes.slice(0) }
        }
      }
      bytes = wasm.style(handle, JSON.stringify(changes.overrides), JSON.stringify(changes.reset))
      descriptionBytes = wasm.recentDescribe()
    } else {
      if (bytes.length > 0) reuse(bytes)
      descriptionBytes = wasm.describe(handle)
      if (!request.changes) reference = JSON.parse(decoder.decode(wasm.reference(handle)))
    }
    if (keepKind && keepKey !== undefined) {
      activeDoc = { kind: keepKind, key: keepKey, handle, bytes: keepBytes }
      handle = 0
    }
    const description = JSON.parse(decoder.decode(descriptionBytes))
    const reply: Result = {
      revision: request.revision,
      bytes: (bytes === extracted?.bytes ? bytes.slice() : bytes).buffer,
      description,
      reference,
      provenance,
    }
    if (styleKey && styleInput && styleInput.length > 0) {
      const size =
        reply.bytes.byteLength + encoder.encode(styleKey).length + descriptionBytes.byteLength + provenanceSize
      if (styleInput.length + size <= styleLimit) {
        styled ??= { input: styleInput.slice(), results: new Map(), size: styleInput.length }
        while (styled.results.size && (styled.results.size >= 4 || styled.size + size > styleLimit)) {
          const first = styled.results.keys().next().value
          if (first === undefined) break
          const evicted = styled.results.get(first)
          styled.size -= evicted?.size ?? 0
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
    try {
      module?.destroy?.()
    } catch {
      /* Discard trapped or partially initialized modules. */
    }
    module = undefined
    extracted = undefined
    activeDoc = undefined
    styled = undefined
    reply = {
      revision: request.revision,
      failure: failureFrom(error),
    }
  } finally {
    busy = false
  }
  self.postMessage(reply, "bytes" in reply ? [reply.bytes] : "image" in reply ? [reply.image] : [])
})
