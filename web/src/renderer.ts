// Loads PDF.js on demand and translates page, cover, inspection, and lens requests into cancellable draws.

import type { PDFPageProxy } from "pdfjs-dist"
import type { PDFDocument, PDFPage } from "./model/renderer.ts"
import type { Size } from "./model/types.ts"

type RawPage = Pick<PDFPageProxy, "getViewport" | "render" | "cleanup">
const raw = (page: PDFPage) => page as RawPage

export type { PDFDocument, PDFPage }
export type PDFLoading = { readonly promise: Promise<PDFDocument>; destroy(): Promise<void> }
export type Drawing = { readonly promise: Promise<void>; cancel(): void }

type Renderer = {
  open(bytes: Uint8Array): PDFLoading
  draw(page: PDFPage, canvas: HTMLCanvasElement, scale: number, mode?: "cover" | "inspect"): Drawing
  crop(
    page: PDFPage,
    canvas: HTMLCanvasElement,
    scale: number,
    center: { x: number; y: number },
  ): Size & { task: Drawing }
}

let renderer: Promise<Renderer> | undefined
let loadedRenderer: Renderer | undefined

export function cachedRenderer(): Renderer | undefined {
  return loadedRenderer
}

function configure({ GlobalWorkerOptions, AnnotationMode, getDocument }: typeof import("pdfjs-dist")): Renderer {
  const assets = new URL(`${import.meta.env.BASE_URL}pdfjs/`, location.href).href
  GlobalWorkerOptions.workerSrc = `${assets}pdf.worker.mjs`
  const annotationMode = AnnotationMode.DISABLE
  return {
    open(bytes) {
      return getDocument({
        data: bytes.slice(),
        cMapUrl: `${assets}cmaps/`,
        cMapPacked: true,
        standardFontDataUrl: `${assets}standard_fonts/`,
        iccUrl: `${assets}iccs/`,
        wasmUrl: `${assets}wasm/`,
        useWorkerFetch: true,
        enableXfa: false,
        stopAtErrors: true,
        maxImageSize: 16 * 1024 * 1024,
        canvasMaxAreaInBytes: 64 * 1024 * 1024,
      })
    },
    draw(page, canvas, scale, mode) {
      const target = raw(page)
      const viewport = target.getViewport({ scale })
      canvas.width = Math.ceil(viewport.width)
      canvas.height = Math.ceil(viewport.height)
      return target.render({
        canvas,
        viewport,
        annotationMode,
        background: mode === "cover" ? "rgb(255, 255, 255)" : undefined,
        // Offscreen inspection must also finish while a native PDF window has focus.
        intent: mode === "inspect" ? "print" : undefined,
      })
    },
    crop(page, canvas, scale, center) {
      const target = raw(page)
      const viewport = target.getViewport({ scale })
      const { width, height } = viewport
      const task = target.render({
        canvas,
        viewport,
        annotationMode,
        transform: [1, 0, 0, 1, canvas.width / 2 - center.x * width, canvas.height / 2 - center.y * height],
      })
      return { width, height, task }
    },
  }
}

export function loadRenderer(): Promise<Renderer> {
  return (renderer ??= import("pdfjs-dist")
    .then((module) => {
      loadedRenderer = configure(module)
      return loadedRenderer
    })
    .catch((error) => {
      renderer = undefined
      loadedRenderer = undefined
      throw error
    }))
}

export async function openPDF(bytes: Uint8Array): Promise<PDFLoading> {
  return (await loadRenderer()).open(bytes)
}

export function pageSize(page: PDFPage): Size {
  const { width, height } = raw(page).getViewport({ scale: 1 })
  return { width, height }
}

export async function verifyPDF(pdf: PDFDocument): Promise<Size> {
  const loaded = await loadRenderer()
  const canvas = document.createElement("canvas")
  const page = await pdf.getPage(1)
  try {
    const size = pageSize(page)
    const scale = Math.min(0.2, 2048 / size.width, 2048 / size.height)
    await loaded.draw(page, canvas, scale, "inspect").promise
    return size
  } finally {
    canvas.width = canvas.height = 0
    page.cleanup()
  }
}
