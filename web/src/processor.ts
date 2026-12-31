// Runs cancellable processor requests and owns their worker lifetime.

import type { Failure, Operation, Reply, Result, Success, Inspection } from "./protocol.ts"
import type { Plan } from "./model.ts"
import type { Scalar } from "./styles.ts"
import type { Recipe, Resolution } from "./recipe.ts"

const messages: Record<string, string> = {
  "pdf-syntax": "Toji cannot read this PDF. Try an unprotected copy that opens in a PDF viewer.",
  "missing-contract": "This PDF has no editable styles. Choose a PDF prepared for styling.",
  "unsupported-version":
    "This PDF uses a style format that Toji does not support. Update Toji or ask its creator for a compatible PDF.",
  "unsupported-context": "This PDF contains features that Toji does not support. Ask its creator for a supported PDF.",
  "invalid-contract":
    "The style information in this PDF is invalid or incompatible with Toji. Ask its creator to prepare it again with the current Toji format.",
  "invalid-request": "The page or style choices are invalid. Review your choices and try again.",
  "limit-exceeded": "This PDF or Output exceeds the processing limits. Try a smaller PDF or fewer Output pages.",
}

class OperationError extends Error {
  constructor(readonly failure: Failure) {
    super(failure.kind === "processor" ? (messages[failure.record.code] ?? failure.record.message) : failure.message)
  }
}

const idle = new Set<Processor>()

export class Processor {
  private worker?: Worker
  private buffer?: string
  private sourceBytes?: Uint8Array
  private sourceIdentity = 0
  private lastSource = false
  private previewInput?: Uint8Array
  private identity = 0
  private active?: {
    revision: number
    buffer?: string
    sourceBytes?: Uint8Array
    sourceId?: number
    lastSource?: boolean
    previewInput?: Uint8Array
    resolve: (result: Success) => void
    reject: (error: Error) => void
  }

  open(bytes: Uint8Array, revision: number, binding?: { recipe: string; input: string }): Promise<Inspection> {
    if (this.active) return Promise.reject(new Error("A processing operation is already active."))
    const input = bytes.slice().buffer
    const sourceId = ++this.sourceIdentity
    return this.send(
      { opening: { bytes: input, sourceId, binding } },
      revision,
      [input],
      undefined,
      undefined,
      bytes,
      sourceId,
      true,
    ).then((result) => {
      if (!("description" in result)) throw new Error("The processor returned no Input description.")
      return result
    })
  }

  run(
    bytes: Uint8Array,
    revision: number,
    changes?: {
      overrides: Record<string, Scalar>
      reset: string[]
      buffer?: { input: string; pages: number[] }
    },
  ): Promise<Result> {
    if (this.active) return Promise.reject(new Error("A processing operation is already active."))
    const buffer = changes?.buffer && JSON.stringify(changes.buffer)
    const keepSource = Boolean(changes && !buffer)
    const reusedBuffer = Boolean(buffer && buffer === this.buffer)
    const reusedSource = Boolean(keepSource && this.lastSource && this.sourceBytes === bytes)
    const sourceId = keepSource ? (reusedSource ? this.sourceIdentity : ++this.sourceIdentity) : undefined
    const input = reusedBuffer || reusedSource ? new ArrayBuffer(0) : bytes.slice().buffer
    return this.send(
      { bytes: input, sourceId, changes },
      revision,
      [input],
      buffer,
      undefined,
      keepSource ? bytes : undefined,
      sourceId,
      keepSource,
    ).then(document)
  }

  compose(plan: Plan, inputs: { id: string; bytes: Uint8Array }[], revision: number): Promise<Result> {
    if (this.active) return Promise.reject(new Error("A processing operation is already active."))
    const bindings = Object.fromEntries(inputs.map((input) => [input.id, input.bytes.slice().buffer]))
    return this.send({ plan, inputs: bindings }, revision, Object.values(bindings)).then(document)
  }

  inspect(recipe: string, revision: number): Promise<Recipe["inputs"]> {
    if (this.active) return Promise.reject(new Error("A processing operation is already active."))
    return this.send({ recipe }, revision, []).then((result) => {
      if (!("definitions" in result)) throw new Error("The processor returned no Recipe Inputs.")
      return result.definitions
    })
  }

  resolve(
    recipe: string,
    inputs: { id: string; bytes: Uint8Array }[],
    revision: number,
    force = false,
  ): Promise<Resolution> {
    if (this.active) return Promise.reject(new Error("A processing operation is already active."))
    const bindings = Object.fromEntries(inputs.map((input) => [input.id, input.bytes.slice().buffer]))
    return this.send({ recipe, inputs: bindings, force }, revision, Object.values(bindings)).then((result) => {
      if (!("resolution" in result)) throw new Error("The processor returned no Recipe resolution.")
      return result.resolution
    })
  }

  preview(bytes: Uint8Array, page: number): Promise<ArrayBuffer> {
    if (this.active) return Promise.reject(new Error("A processing operation is already active."))
    const reused = this.previewInput === bytes
    const input = reused ? new ArrayBuffer(0) : bytes.slice().buffer
    if (!reused) this.identity++
    return this.send({ preview: { input: this.identity, bytes: input, page } }, 0, [input], undefined, bytes).then(
      (result) => {
        if (!("image" in result)) throw new Error("The processor returned no preview result.")
        return result.image
      },
    )
  }

  private send(
    operation: Operation,
    revision: number,
    transfers: ArrayBuffer[],
    buffer?: string,
    previewInput?: Uint8Array,
    sourceBytes?: Uint8Array,
    sourceId?: number,
    lastSource = false,
  ): Promise<Success> {
    idle.delete(this)
    if (!("preview" in operation)) this.previewInput = undefined
    if (!("bytes" in operation) && !("opening" in operation)) {
      this.sourceBytes = undefined
      this.lastSource = false
      this.buffer = undefined
    }
    if (!this.worker) {
      this.worker = new Worker(new URL("./processor.worker.ts", import.meta.url), {
        type: "module",
      })
      this.worker.addEventListener("message", (event: MessageEvent<Reply>) => {
        const reply = event.data
        if (!this.active || reply.revision !== this.active.revision) return
        const active = this.active
        this.active = undefined
        if ("failure" in reply) {
          this.buffer = undefined
          this.sourceBytes = undefined
          this.lastSource = false
          this.previewInput = undefined
          active.reject(new OperationError(reply.failure))
          if (idle.size > 0) this.dispose()
          else idle.add(this)
          return
        }
        this.buffer = active.buffer
        this.sourceBytes = active.sourceBytes
        if (active.sourceId !== undefined) this.sourceIdentity = active.sourceId
        this.lastSource = Boolean(active.lastSource)
        if (active.previewInput) this.previewInput = active.previewInput
        active.resolve(reply)
        idle.add(this)
        if (idle.size > 1) idle.values().next().value!.dispose()
      })
      this.worker.addEventListener("error", (event) => {
        event.preventDefault()
        this.stop(new Error("PDF processing failed. Reload Toji and try again."))
      })
      this.worker.addEventListener("messageerror", () =>
        this.stop(new Error("PDF processing returned an unreadable result. Try the action again.")),
      )
    }
    return new Promise((resolve, reject) => {
      this.active = { revision, resolve, reject, buffer, previewInput, sourceBytes, sourceId, lastSource }
      try {
        this.worker!.postMessage({ revision, ...operation }, transfers)
      } catch (error) {
        this.stop(error instanceof Error ? error : new Error("Cannot send the processing input."))
      }
    })
  }

  cancel() {
    if (this.active) this.dispose()
  }

  dispose() {
    this.stop(new DOMException("Processing cancelled.", "AbortError"))
  }

  private stop(error: Error) {
    idle.delete(this)
    this.buffer = undefined
    this.sourceBytes = undefined
    this.lastSource = false
    this.previewInput = undefined
    this.worker?.terminate()
    this.worker = undefined
    const active = this.active
    this.active = undefined
    active?.reject(error)
  }
}

function document(result: Success): Result {
  if (!("bytes" in result)) throw new Error("The processor returned no document result.")
  return result
}
