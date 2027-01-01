// Describes the live PDF handles retained by the workspace without importing a browser renderer.

export type PDFPage = { cleanup(): void }
export type PDFDocument = { readonly numPages: number; getPage(number: number): Promise<PDFPage> }
