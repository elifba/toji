// Defines shared leaf domain types for workspace models, styles, Recipes, and outlines.

export type PDFHeading = { title: string; depth: number; page?: number }
export type Size = { width: number; height: number }
export type Content = { source: string; page: number } | { blank: Size }
export type Page = { id: string; content: Content }
export type Part = { id: string; pages: readonly Page[]; copies: number; front: boolean }
export type Expanded = Page & { part: string; copy: number; padding: boolean }
export type Scalar = number | string
export type Reference = {
  sha256: string
  pageCount: number
  pageNamesSha256?: string
  publication?: { id: string; compat: number }
}
export type SectionPath = {
  path: readonly string[]
  keys: readonly string[]
  synthetic?: boolean
}
export type Outline = SectionPath & { title: string; depth: number; page: number; end: number }
