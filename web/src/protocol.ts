// Defines requests, results, and structured failures shared by the processor host and worker.

import type { Size, PDFHeading } from "./model/types.ts"
import type { Description, Scalar } from "./model/styles.ts"
import type { Content, Plan } from "./model/workspace.ts"
import type { Checks, InputCheck, Recipe, Reference, Resolution } from "./model/recipe.ts"

type ProcessorError = {
  code: string
  message: string
  parameter?: string
  page?: string
  region?: string
  source?: "manifest" | "request"
  location?: string
  details?: Checks
}
export type Failure = { kind: "processor"; record: ProcessorError } | { kind: "host"; message: string }
export type DocumentInfo = { sizes: Size[]; outline: PDFHeading[]; title?: string; author?: string; packet?: string }
export type Inspection = {
  revision: number
  description: Description
  info: DocumentInfo
  reference?: Reference
  check?: InputCheck
}
export type Operation =
  | { opening: { bytes: ArrayBuffer; sourceId?: number; binding?: { recipe: string; input: string } } }
  | {
      bytes: ArrayBuffer
      sourceId?: number
      changes?: {
        overrides: Record<string, Scalar>
        reset: string[]
        buffer?: { input: string; pages: number[] }
      }
    }
  | { plan: Plan; inputs: Record<string, ArrayBuffer> }
  | { preview: { input: number; bytes: ArrayBuffer; page: number } }
  | { recipe: string; inputs?: Record<string, ArrayBuffer>; force?: boolean }
export type Request = Operation & {
  revision: number
}
export type Provenance = {
  version: 1
  pages: (Content & { part: number; copy: number; padding?: boolean })[]
  parameters: Record<string, { source: string; parameter: string }>
}
export type Result = {
  revision: number
  bytes: ArrayBuffer
  description: Description
  reference?: Reference
  provenance?: Provenance
  cached?: boolean
}
type Image = { revision: number; image: ArrayBuffer }
export type Success =
  | Result
  | Inspection
  | Image
  | { revision: number; definitions: Recipe["inputs"] }
  | { revision: number; resolution: Resolution }
export type Reply = Success | { revision: number; failure: Failure }
