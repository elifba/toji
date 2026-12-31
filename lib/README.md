# Library

One Blood processor serves native and WebAssembly applications. It reads PDFs, changes declared styles, restores
original styles, extracts pages, and executes Plans. Input bytes remain unchanged.

Ordinary PDFs support page operations. Styling and reset require a prepared PDF with a valid Toji contract. The native
SVG Imprinter creates these PDFs from SVG and separate JSON declarations.

Recipe resolution returns a Plan, Input assessments, editing intent, and an aligned Recipe. Composition returns an
Artifact with a validated PDF Document and Provenance that maps the result to its sources. SVG production returns a
Document. The [PDF contract](../doc/spec/pdf.md#page-metadata) supports page names, tags, and PNG previews independently
of editable paint.

| Entry point                                                       | Responsibility                                                               |
| ----------------------------------------------------------------- | ---------------------------------------------------------------------------- |
| [toji/](toji/)                                                    | PDF operations, validation, composition, and Recipe resolution.              |
| [engine/](engine/)                                                | Native and WASM sessions, registered Inputs, and result buffers.             |
| [imprinter.hh](src/imprinter.hh) and [imprinter/](src/imprinter/) | SVG selection and rendering with librsvg and Cairo.                          |
| [imprint/](imprint/) and [prepare.blood](toji/prepare.blood)      | Form assembly, baseline capture, and manifest generation.                    |
| [test/](test/)                                                    | Contract, Imprinter, native/WASM parity, and independent preservation tests. |

Applications supply immutable Inputs separately from their Plans. The [PDF contract](../doc/spec/pdf.md) defines the
file format and protected content. The [library contract](../doc/spec/lib.md) defines operations, resource limits, and
buffer ownership.

Use the [CLI](../cli/README.md) for batch work. Follow the
[root build and validation guide](../AGENTS.md#build-and-validation) for native, WASM, Imprinter, and sanitizer checks.

## Build the processor

Put a Vein checkout next to Toji or set the CMake cache entry `TOJI_VEIN_SOURCE` to its absolute path. Install the Blood
version pinned in that checkout and make `blood` available on PATH. The [build](vein.cmake) creates a workspace in the
build directory and uses Vein's dependency lock.

The native `toji` target links the processor as a static library. The `engine-wasm` target produces `processor.wasm` and
[processor.mjs](engine/processor.mjs) in the same build directory. The `test-blood` target checks and tests the
workspace. The native host uses QPDF for JSON processing. Vein reads and writes the PDF artwork.
