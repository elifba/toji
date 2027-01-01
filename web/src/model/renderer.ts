// Describes the live PDF handles retained by the workspace without importing the browser renderer.

import type { PDFPageProxy } from "pdfjs-dist"

export type PDFPage = Pick<PDFPageProxy, "getViewport" | "render" | "cleanup">
export type PDFDocument = { readonly numPages: number; getPage(number: number): Promise<PDFPage> }
