// Coordinates Input inspection, document disposal, and bounded preview rasters.

import { cachedRenderer, loadRenderer, openPDF, verifyPDF, pageSize } from "./renderer.ts"
import type { PDFDocument, PDFPage, PDFLoading, Drawing } from "./renderer.ts"
import type { DocumentInfo } from "./protocol.ts"
import { maxInputBytes, maxPages, titleError, uid } from "./model/workspace.ts"
import type { Input, Size } from "./model/workspace.ts"
import type { InputCheck } from "./model/recipe.ts"
import type { Description } from "./model/styles.ts"
import { Processor } from "./processor.ts"
import { frameOutline, readOutline } from "./model/outline.ts"

type Raster = { canvas: HTMLCanvasElement; pages: Map<string, Raster>; key: string }
type PendingRaster = {
  promise: Promise<HTMLCanvasElement>
  consumers: Set<(raster: HTMLCanvasElement) => void>
  cancel: () => void
  release: (consumer: (raster: HTMLCanvasElement) => void) => void
}
const rasters = new WeakMap<PDFDocument, Map<string, Raster>>()
const pendingRasters = new WeakMap<PDFDocument, Map<string, PendingRaster>>()
const recent = new Set<Raster>()
const rasterLimit = 32 * 1024 * 1024 // Retained canvas pixels only; excludes active renders and PDF.js memory.
let rasterBytes = 0
const images = new WeakMap<
  PDFDocument,
  {
    bytes: Uint8Array
    description: Description
    pending: Map<string, Promise<HTMLCanvasElement | undefined>>
    unavailable: Set<string>
  }
>()
const imageDocs = new Set<PDFDocument>()
const imageProcessor = new Processor()
let imageWork = Promise.resolve()

export class Documents {
  #tasks = new Map<PDFDocument, PDFLoading>()

  add(pdf: PDFDocument, task: PDFLoading, preview?: { bytes: Uint8Array; description: Description }) {
    this.#tasks.set(pdf, task)
    if (preview?.description.pages.some((page) => page.preview)) {
      images.set(pdf, { ...preview, pending: new Map(), unavailable: new Set() })
      imageDocs.add(pdf)
    }
  }
  retain(pdfs: PDFDocument[]) {
    const used = new Set(pdfs)
    for (const [pdf, task] of this.#tasks)
      if (!used.has(pdf)) {
        this.#tasks.delete(pdf)
        releaseRasters(pdf)
        void task.destroy()
      }
  }
  dispose() {
    this.retain([])
  }
}

export class Opening {
  assessment: InputCheck | undefined
  #processor: Processor | undefined = new Processor()
  #task: PDFLoading | undefined
  #pdf: PDFDocument | undefined
  #input: Input | undefined
  #cancelled = false

  async read(
    file: File | Uint8Array,
    name: string,
    revision: number,
    geometry?: (input: Input) => void,
    binding?: { recipe: string; input: string },
  ): Promise<Input> {
    if ((file instanceof File ? file.size : file.length) > maxInputBytes)
      throw new Error("Choose a PDF smaller than 128 MiB.")
    const bytes = file instanceof File ? new Uint8Array(await file.arrayBuffer()) : file
    if (this.#cancelled) throw new DOMException("Opening cancelled.", "AbortError")
    try {
      const id = uid()
      const [result, pdf] = await Promise.all([
        this.#processor!.open(bytes, revision, binding).then((inspection) => {
          geometry = undefined
          return inspection
        }),
        (async () => {
          const task = await openPDF(bytes)
          if (this.#cancelled) {
            void task.destroy()
            return
          }
          this.#task = task
          const document = await task.promise
          if (this.#cancelled) {
            releaseRasters(document)
            return
          }
          this.#pdf = document
          const pageCount = document.numPages
          if (pageCount > maxPages) throw new Error(`Toji supports up to ${maxPages} pages.`)
          const first = await verifyPDF(document)
          if (this.#cancelled) return
          // The inert preview can draw visible sheets while the processor is still loading.
          geometry?.({
            id,
            name,
            bytes,
            pdf: document,
            sizes: [{ width: (first.width * 25.4) / 72, height: (first.height * 25.4) / 72 }],
            labels: [],
            description: {
              version: 1,
              pageCount,
              pages: Array.from({ length: pageCount }, () => ({})),
              parameters: {},
            },
          })
          return document
        })(),
      ])
      if (!pdf || this.#cancelled) throw new DOMException("Opening cancelled.", "AbortError")
      const { description, info, reference } = result
      if (description.pageCount !== pdf.numPages || info.sizes.length !== pdf.numPages)
        throw new Error("The renderer and processor disagree on the page count.")
      this.assessment = result.check
      return (this.#input = {
        id,
        name,
        bytes,
        pdf,
        description,
        reference,
        sizes: info.sizes,
        labels: description.pages.map((page) => page.label ?? ""),
        outline: frameOutline(readOutline(info.outline, description.pageCount), description.pages),
        ...metadata(info, name, description.pageCount),
      })
    } catch (error) {
      this.dispose()
      throw error
    }
  }

  attach(documents: Documents) {
    const input = this.#input,
      task = this.#task,
      processor = this.#processor
    if (!input || !task || !processor) throw new Error("The PDF is unavailable. Choose it again.")
    documents.add(input.pdf, task, { bytes: input.bytes, description: input.description })
    this.#input = undefined
    this.#pdf = undefined
    this.#task = undefined
    this.#processor = undefined
    return processor
  }

  dispose() {
    this.#cancelled = true
    if (this.#pdf) {
      releaseRasters(this.#pdf)
      this.#pdf = undefined
    }
    this.#input = undefined
    this.#processor?.dispose()
    this.#processor = undefined
    void this.#task?.destroy()
    this.#task = undefined
  }
}

function discard(raster: Raster) {
  recent.delete(raster)
  raster.pages.delete(raster.key)
  rasterBytes -= raster.canvas.width * raster.canvas.height * 4
  raster.canvas.width = raster.canvas.height = 0
}

export function releaseRasters(pdf: PDFDocument) {
  images.delete(pdf)
  if (imageDocs.delete(pdf) && imageDocs.size === 0) imageProcessor.dispose()
  const pending = pendingRasters.get(pdf)
  if (pending) {
    for (const entry of pending.values()) entry.cancel()
    pendingRasters.delete(pdf)
  }
  const pages = rasters.get(pdf)
  if (!pages) return
  for (const raster of pages.values()) discard(raster)
  rasters.delete(pdf)
}

export function cachedRaster(pdf: PDFDocument, page: number | string, scale?: number, sampling = scale) {
  const pages = rasters.get(pdf)
  let raster = scale === undefined ? undefined : pages?.get(`${page}:${scale}:${sampling}`)
  if (scale === undefined)
    for (const entry of pages?.values() ?? [])
      if (entry.key.startsWith(`${page}:`)) {
        raster = entry
        break
      }
  if (!raster) return
  recent.delete(raster)
  recent.add(raster)
  return raster.canvas
}

// Takes ownership on success; rejected canvases remain the caller's responsibility.
export function cacheRaster(
  pdf: PDFDocument,
  page: number | string,
  scale: number,
  canvas: HTMLCanvasElement,
  sampling = scale,
) {
  const bytes = canvas.width * canvas.height * 4
  const key = `${page}:${scale}:${sampling}`
  let pages = rasters.get(pdf)
  if (bytes > rasterLimit || pages?.has(key)) return false
  while (rasterBytes + bytes > rasterLimit) discard(recent.values().next().value!)
  if (!pages) rasters.set(pdf, (pages = new Map()))
  const raster = { canvas, pages, key }
  pages.set(key, raster)
  recent.add(raster)
  rasterBytes += bytes
  return true
}

export function migrateRasters(from: PDFDocument, to: PDFDocument, position: (page: number) => number | undefined) {
  const source = rasters.get(from)
  if (!source || from === to) return
  let target = rasters.get(to)
  for (const [key, entry] of source) {
    // Embedded previews belong to the attachment in the original document.
    if (key.startsWith("preview:")) continue
    const end = key.indexOf(":")
    const page = position(Number(key.slice(0, end)))
    if (page === undefined) continue
    const nextKey = page + key.slice(end)
    if (!target) rasters.set(to, (target = new Map()))
    if (target.has(nextKey)) {
      discard(entry)
      continue
    }
    source.delete(key)
    entry.pages = target
    entry.key = nextKey
    target.set(nextKey, entry)
  }
  if (!source.size) rasters.delete(from)
}

export function acquireRaster(
  pdf: PDFDocument,
  page: number,
  scale: number,
  sampling: number,
  size: Size,
  ownerDocument: Document,
  initialSheet?: PDFPage,
  onReady?: (raster: HTMLCanvasElement) => void,
): { promise: Promise<HTMLCanvasElement>; release: () => void } {
  const key = `${page}:${scale}:${sampling}`
  const consumer = onReady ?? (() => {})
  let pending = pendingRasters.get(pdf)
  let entry = pending?.get(key)
  if (entry) {
    entry.consumers.add(consumer)
    if (initialSheet) initialSheet.cleanup()
  } else {
    if (!pending) pendingRasters.set(pdf, (pending = new Map()))
    const map = pending
    const consumers = new Set<(raster: HTMLCanvasElement) => void>([consumer])
    let cancelled = false
    let active: Drawing | undefined
    let sheet: PDFPage | undefined = initialSheet
    let sample: HTMLCanvasElement | undefined
    let transient: HTMLCanvasElement | undefined
    let finished = false
    const cleanupTransient = () => {
      if (transient) {
        transient.width = transient.height = 0
        transient = undefined
      }
    }
    const work = (async () => {
      try {
        const renderer = cachedRenderer() ?? (await loadRenderer())
        if (cancelled) throw new DOMException("Render cancelled.", "AbortError")
        sheet ??= await pdf.getPage(page + 1)
        if (cancelled) throw new DOMException("Render cancelled.", "AbortError")
        let raster = ownerDocument.createElement("canvas")
        transient = raster
        const task = renderer.draw(sheet, raster, sampling)
        active = task
        await task.promise
        if (cancelled) throw new DOMException("Render cancelled.", "AbortError")
        if (sampling > scale) {
          sample = raster
          raster = ownerDocument.createElement("canvas")
          transient = raster
          raster.width = Math.ceil(size.width * scale)
          raster.height = Math.ceil(size.height * scale)
          const context = raster.getContext("2d")!
          context.imageSmoothingEnabled = true
          context.imageSmoothingQuality = "high"
          context.drawImage(sample, 0, 0, raster.width, raster.height)
        }
        if (cacheRaster(pdf, page, scale, raster, sampling)) transient = undefined
        for (const notify of consumers) notify(raster)
        return raster
      } finally {
        finished = true
        if (sample) {
          sample.width = sample.height = 0
          sample = undefined
        }
        active = undefined
        sheet?.cleanup()
        sheet = undefined
        if (map.get(key) === entry) map.delete(key)
        if (cancelled || consumers.size === 0) cleanupTransient()
      }
    })()
    work.catch(() => {})
    entry = {
      promise: work,
      consumers,
      cancel() {
        cancelled = true
        if (map.get(key) === entry) map.delete(key)
        active?.cancel()
        if (finished) cleanupTransient()
      },
      release(item) {
        consumers.delete(item)
        if (consumers.size === 0) {
          if (!finished) entry!.cancel()
          else cleanupTransient()
        }
      },
    }
    map.set(key, entry)
  }
  const shared = entry
  let released = false
  const release = () => {
    if (released) return
    released = true
    shared.release(consumer)
  }
  return { promise: shared.promise, release }
}

export function thumbnail(pdf: PDFDocument, page: number): Promise<HTMLCanvasElement | undefined> {
  const source = images.get(pdf)
  const descriptor = source?.description.pages[page]?.preview
  if (!source || !descriptor) return Promise.resolve(undefined)
  const key = `preview:${descriptor.file}`
  if (source.unavailable.has(key)) return Promise.resolve(undefined)
  const cached = cachedRaster(pdf, key, 1)
  if (cached) return Promise.resolve(cached)
  const pending = source.pending.get(key)
  if (pending) return pending
  const extract = imageWork.then(async () => {
    if (images.get(pdf) !== source) return
    try {
      return await imageProcessor.preview(source.bytes, page)
    } catch {
      if (images.get(pdf) === source) source.unavailable.add(key)
    }
  })
  imageWork = extract.then(
    () => {},
    () => {},
  )
  const work = extract.then(async (bytes) => {
    try {
      if (images.get(pdf) !== source || !bytes?.byteLength) return
      let bitmap: ImageBitmap
      try {
        bitmap = await createImageBitmap(new Blob([bytes], { type: "image/png" }))
      } catch {
        source.unavailable.add(key)
        return // A host decoder failure falls back to PDF rendering.
      }
      try {
        if (images.get(pdf) !== source) return
        const canvas = document.createElement("canvas")
        const scale = Math.min(1, 1024 / bitmap.width, 1024 / bitmap.height)
        canvas.width = Math.ceil(bitmap.width * scale)
        canvas.height = Math.ceil(bitmap.height * scale)
        const context = canvas.getContext("2d")!
        context.fillStyle = "white"
        context.fillRect(0, 0, canvas.width, canvas.height)
        context.drawImage(bitmap, 0, 0, canvas.width, canvas.height)
        cacheRaster(pdf, key, 1, canvas)
        return canvas
      } finally {
        bitmap.close()
      }
    } finally {
      source.pending.delete(key)
    }
  })
  source.pending.set(key, work)
  return work
}

const rdf = "http://www.w3.org/1999/02/22-rdf-syntax-ns#"
function xmpFields(packet: string) {
  const fields = new Map<string, string>()
  const source = packet.replace(/^\uFEFF/, "")
  if (!source || source.includes("<!DOCTYPE")) return fields
  const xml = new DOMParser().parseFromString(source, "application/xml")
  if (xml.querySelector("parsererror")) return fields
  const encoder = new TextEncoder()
  function add(property: Attr | Element, raw: string) {
    let key = property.nodeName.toLowerCase()
    if (property.namespaceURI === "http://purl.org/dc/elements/1.1/") key = `dc:${property.localName.toLowerCase()}`
    else if (property.namespaceURI === "https://github.com/roktas/toji/ns/1.0/")
      key = `toji:${property.localName.toLowerCase()}`
    else if (key.startsWith("dc:") || key.startsWith("toji:")) return
    const value = raw.trim()
    if (fields.size >= 32 && key !== "dc:title" && key !== "toji:coverpage") return
    if (value && encoder.encode(key).length <= 128 && encoder.encode(value).length <= 4096) fields.set(key, value)
  }
  for (const description of xml.getElementsByTagNameNS(rdf, "Description")) {
    if (description.parentElement?.namespaceURI !== rdf || description.parentElement.localName !== "RDF") continue
    for (const attr of description.attributes)
      if (attr.prefix && attr.prefix !== "xmlns" && attr.namespaceURI !== rdf) add(attr, attr.value)
    for (const property of description.children) {
      const list = property.firstElementChild
      if (!list) add(property, property.textContent)
      else if (list.namespaceURI === rdf && ["Seq", "Bag", "Alt"].includes(list.localName)) {
        const items = Array.from(list.children).filter((item) => item.localName === "li" && item.namespaceURI === rdf)
        if (list.localName === "Alt") {
          const usable = items.filter((item) => !titleError(item.textContent.trim()))
          const preferred = usable.find((item) => item.getAttribute("xml:lang") === "x-default")
          add(property, (preferred ?? usable[0])?.textContent ?? "")
        } else
          add(
            property,
            items
              .map((item) => item.textContent.trim())
              .filter(Boolean)
              .join(", "),
          )
      }
    }
  }
  return fields
}

export function metadata(
  { packet, title, author }: Pick<DocumentInfo, "packet" | "title" | "author">,
  name: string,
  count: number,
): Pick<Input, "title" | "coverPage" | "xmp"> {
  const fields = xmpFields(packet ?? "")
  const xmp = new Map([...fields].slice(0, 32))
  if (xmp.size < 32 && !xmp.has("dc:creator") && author?.trim() && !titleError(author))
    xmp.set("dc:creator", author.trim())
  const candidate = [fields.get("dc:title"), title, name, "Untitled"].find(
    (value): value is string => typeof value === "string" && !titleError(value),
  )!
  const coverPage = Number(fields.get("toji:coverpage"))
  return {
    title: candidate.trim(),
    coverPage: Number.isSafeInteger(coverPage) && coverPage >= 1 && coverPage <= count ? coverPage : 1,
    ...(xmp.size ? { xmp: Object.fromEntries(xmp) } : {}),
  }
}

export async function renderCoverCanvas(
  pdf: PDFDocument,
  page = 1,
  edge = 512,
  canvas = document.createElement("canvas"),
): Promise<HTMLCanvasElement> {
  const renderer = await loadRenderer()
  const sheet = await pdf.getPage(page)
  try {
    const size = pageSize(sheet)
    await renderer.draw(sheet, canvas, edge / Math.max(size.width, size.height), "cover").promise
    return canvas
  } finally {
    sheet.cleanup()
  }
}

export async function cover(pdf: PDFDocument, page = 1): Promise<string> {
  const canvas = document.createElement("canvas")
  try {
    let edge = 512
    while (true) {
      await renderCoverCanvas(pdf, page, edge, canvas)
      const png = canvas.toDataURL("image/png")
      if (png.length <= 256 * 1024) return png
      if (edge <= 240) throw new Error("The cover preview exceeds its size limit.")
      edge = Math.max(240, Math.floor(edge * 0.8))
    }
  } finally {
    canvas.width = canvas.height = 0
  }
}
