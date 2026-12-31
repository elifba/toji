// Owns a Source's styled preview, completed composition, cancellation, and PDF handoff.

import type { PDFDocumentLoadingTask, PDFDocumentProxy } from "pdfjs-dist"
import type { Input, Plan, Source } from "./model.ts"
import { applicable, bufferPages, needsRender } from "./styles.ts"
import type { Description, Render, Scalar, Usage } from "./styles.ts"
import { Documents, migrateRasters, openPDF, verifyPDF } from "./pdf.ts"
import { Processor } from "./processor.ts"

type Displayed = { pdf: PDFDocumentProxy; description: Description; overrides: Record<string, Scalar> } & (
  | { kind: "full" }
  | { kind: "subset"; pages: readonly number[]; positions: ReadonlyMap<number, number> }
)
type Work =
  | { kind: "idle" }
  | { kind: "pending"; request: Render; queued: boolean }
  | { kind: "failure"; error: string }
type Host = {
  documents: Documents
  info: (text: string) => number
  complete: (text: string, revision: number) => void
  release: () => void
}

// Serialize batches to bound WASM memory while keeping individual edits independent.
let processing = Promise.resolve()

export function schedulePreviews(sources: readonly Source[], counts: Usage, activeId: string, immediate = false) {
  const batch = sources.length > 1
  const active = sources.find((source) => source.id === activeId)
  active?.preview.schedule(active, counts, batch, immediate)
  for (const source of sources) if (source !== active) source.preview.schedule(source, counts, batch, immediate)
}

export class Preview {
  #input: Input
  #initialOverrides: Record<string, Scalar>
  #pageParams = new Map<number, string[]>()
  #host: Host
  #displayed = $state.raw<Displayed>()
  #completed: ArrayBuffer | undefined
  #work = $state.raw<Work>({ kind: "idle" })
  #counts: Usage = new Map()
  #processor: Processor | undefined
  #timer: ReturnType<typeof setTimeout> | undefined
  #task: PDFDocumentLoadingTask | undefined
  #revision = 0
  #advance: (() => void) | undefined
  #disposed = false

  constructor(input: Input, overrides: Record<string, Scalar>, host: Host, processor?: Processor) {
    this.#input = input
    this.#initialOverrides = { ...overrides }
    for (const [id, entry] of Object.entries(input.description.parameters)) {
      for (const page of entry.pages) {
        let list = this.#pageParams.get(page)
        if (!list) this.#pageParams.set(page, (list = []))
        list.push(id)
      }
    }
    this.#host = host
    this.#processor = processor
    this.#displayed = { kind: "full", pdf: input.pdf, description: input.description, overrides: { ...overrides } }
  }

  #pageChanged(page: number, a: Record<string, Scalar>, b: Record<string, Scalar>): boolean {
    const ids = this.#pageParams.get(page)
    if (!ids) return false
    for (const id of ids) if (a[id] !== b[id]) return true
    return false
  }

  get displayed(): Displayed {
    return this.#displayed!
  }
  get status() {
    return this.#work.kind === "pending" ? "pending" : this.#work.kind === "failure" ? "error" : "ready"
  }
  get error() {
    return this.#work.kind === "failure" ? this.#work.error : undefined
  }
  #render(): Render {
    const displayed = this.displayed
    return { overrides: displayed.overrides, pages: displayed.kind === "subset" ? [...displayed.pages] : undefined }
  }
  appearance(page: number) {
    const displayed = this.displayed
    if (!this.#pageChanged(page, this.#initialOverrides, displayed.overrides))
      return { pdf: this.#input.pdf, page, preview: this.#input.description.pages[page]?.preview }
    const index = displayed.kind === "full" ? page : displayed.positions.get(page)
    return index === undefined
      ? { pdf: this.#input.pdf, page, preview: this.#input.description.pages[page]?.preview }
      : { pdf: displayed.pdf, page: index, preview: displayed.description.pages[index]?.preview }
  }

  download(source: Source, pages: readonly number[], metadata: Plan["metadata"]): ArrayBuffer | undefined {
    if (
      this.status !== "ready" ||
      metadata !== undefined ||
      this.displayed.kind !== "full" ||
      pages.length !== this.#input.description.pageCount ||
      pages.some((page, index) => page !== index) ||
      needsRender(source, this.#counts, this.#render())
    )
      return
    return this.#completed
  }

  reconcile(source: Source, counts: Usage) {
    const previous = this.#counts
    this.#counts = counts
    const rendered = this.#render()
    const needed = needsRender(source, counts, rendered)
    if (this.status === "error" && !needed) {
      this.#work = { kind: "idle" }
      return
    }
    if (this.status === "pending" || (needed && !needsRender(source, previous, rendered)))
      this.schedule(source, counts, false, true)
  }

  schedule(source: Source, counts: Usage, batch = false, immediate = false) {
    if (this.#disposed) return
    this.#counts = counts
    const needed = needsRender(source, counts, this.#render())
    if (needed && this.#work.kind === "pending" && !needsRender(source, counts, this.#work.request)) return
    const queued = batch
    this.#cancel()
    if (!needed) {
      this.#work = { kind: "idle" }
      return
    }
    const request: Render = { overrides: { ...source.overrides }, pages: bufferPages(source, counts) }
    const revision = this.#revision
    this.#work = { kind: "pending", request, queued }
    const statusRevision = this.#host.info("")
    this.#timer = setTimeout(
      () => {
        this.#timer = undefined
        const run = () => this.#run(revision, request, statusRevision)
        if (queued) {
          let advance: (() => void) | undefined
          const cancelled = new Promise<void>((resolve) => (advance = this.#advance = resolve))
          processing = processing.then(() =>
            Promise.race([
              run().finally(() => {
                if (this.#advance === advance) this.#advance = undefined
              }),
              cancelled,
            ]),
          )
        } else void run()
      },
      immediate ? 0 : 60,
    )
  }

  #cancel() {
    this.#revision++
    this.#advance?.()
    this.#advance = undefined
    clearTimeout(this.#timer)
    this.#timer = undefined
    this.#processor?.cancel()
    void this.#task?.destroy()
    this.#task = undefined
  }
  cancel() {
    if (this.#disposed) return
    this.#cancel()
    this.#work = { kind: "failure", error: "Style processing cancelled. Your choices are retained." }
    this.#host.info("Cancelled style processing. Your choices are retained.")
  }
  dispose() {
    this.#disposed = true
    this.#cancel()
    this.#processor?.dispose()
    this.#processor = undefined
    this.#completed = undefined
    this.#work = { kind: "idle" }
  }

  async #run(revision: number, request: Render, statusRevision: number) {
    if (this.#disposed || revision !== this.#revision) return
    let task: PDFDocumentLoadingTask | undefined
    try {
      const processor = (this.#processor ??= new Processor())
      const { overrides, pages } = request
      const ids = pages ? applicable(this.#input.description, pages) : Object.keys(this.#input.description.parameters)
      const scope = new Set(ids)
      const scopedOverrides = pages
        ? Object.fromEntries(Object.entries(overrides).filter(([id]) => scope.has(id)))
        : overrides
      const result = await processor.run(this.#input.bytes, revision, {
        reset: ids,
        overrides: scopedOverrides,
        ...(pages ? { buffer: { input: this.#input.id, pages } } : {}),
      })
      if (this.#disposed || revision !== this.#revision) return
      const expected = pages?.length ?? this.#input.description.pageCount
      if (result.description.pageCount !== expected)
        throw new Error("The styled PDF does not match the expected page count.")
      task = await openPDF(new Uint8Array(result.bytes))
      if (this.#disposed || revision !== this.#revision) {
        void task.destroy()
        return
      }
      this.#task = task
      const pdf = await task.promise
      if (pdf.numPages !== expected)
        throw new Error("The styled PDF could not be inspected with the expected page count.")
      await verifyPDF(pdf)
      if (this.#disposed || revision !== this.#revision) return
      const previous = this.#displayed
      if (previous && previous.pdf !== this.#input.pdf && previous.pdf !== pdf) {
        const nextPositions = pages ? new Map(pages.map((page, index) => [page, index])) : undefined
        const pairs: [number, number][] = []
        const count = this.#input.description.pageCount
        for (let p = 0; p < count; p++) {
          if (this.#pageChanged(p, previous.overrides, overrides)) continue
          const oldIndex = previous.kind === "full" ? p : previous.positions.get(p)
          const newIndex = nextPositions ? nextPositions.get(p) : p
          if (oldIndex !== undefined && newIndex !== undefined) pairs.push([oldIndex, newIndex])
        }
        if (pairs.length) migrateRasters(previous.pdf, pdf, pairs)
      }
      this.#host.documents.add(pdf, task, { bytes: new Uint8Array(result.bytes), description: result.description })
      this.#completed = pages ? undefined : result.bytes
      this.#displayed = pages
        ? {
            kind: "subset",
            pdf,
            description: result.description,
            overrides,
            pages,
            positions: new Map(pages.map((page, index) => [page, index])),
          }
        : { kind: "full", pdf, description: result.description, overrides }
      this.#work = { kind: "idle" }
      this.#task = undefined
      this.#host.complete("Updated styles.", statusRevision)
      this.#host.release()
      task = undefined
    } catch (reason) {
      if (!this.#disposed && revision === this.#revision) {
        this.#work = {
          kind: "failure",
          error: reason instanceof Error ? reason.message : "Input style processing failed.",
        }
        this.#host.complete("", statusRevision)
      }
    } finally {
      if (task && this.#task === task) {
        this.#task = undefined
        void task.destroy()
      }
    }
  }
}
