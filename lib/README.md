# Library

One Blood processor serves native and WebAssembly applications. It reads PDFs, changes declared styles, restores
original styles, extracts pages, and executes Plans. Input bytes remain unchanged.

Ordinary PDFs support page operations. Styling and reset require a prepared PDF with a valid Toji contract. The native
SVG Imprinter creates these PDFs from SVG and separate JSON declarations.

Recipe resolution returns a Plan, Input assessments, editing intent, and an aligned Recipe. Composition returns an
Artifact with a validated PDF Document and Provenance that maps the result to its sources. SVG production returns a
Document. The [PDF contract](../doc/spec/pdf.md#page-metadata) supports page names, tags, and PNG previews independently
of editable paint.

| Entry point                                                     | Responsibility                                                               |
| --------------------------------------------------------------- | ---------------------------------------------------------------------------- |
| [engine/](engine/)                                              | PDF operations, validation, composition, and Recipe resolution.              |
| [session/](session/)                                            | Native and WASM Blood sessions, registered Inputs, and result buffers.       |
| [wasm/](wasm/)                                                  | JavaScript WASM session adapter (`processor.mjs`).                           |
| [native/](native/)                                              | Minimal C++ host glue, errors, and JSON parser for trusted Blood JSON.       |
| [svg/](svg/)                                                    | Native SVG Imprinter, C++ `toji::imprint()`, and handle-based C ABI.         |
| [imprint/](imprint/) and [prepare.blood](imprint/prepare.blood) | Form assembly, baseline capture, and manifest generation.                    |
| [test/](../test/)                                               | Contract, Imprinter, native/WASM parity, and independent preservation tests. |

Applications supply immutable Inputs separately from their Plans. The [PDF contract](../doc/spec/pdf.md) defines the
file format and protected content. The [library contract](../doc/spec/lib.md) defines operations, resource limits, and
buffer ownership.

Use the [CLI](../cli/README.md) for batch work. Follow the
[root build and validation guide](../AGENTS.md#build-and-validation) for native, WASM, Imprinter, and sanitizer checks.

## Build the processor

Run `make fetch` from the repository root. The [Makefile](../Makefile) pins a [Vein](https://github.com/elifba/vein)
commit. It stages the Blood packages under one workspace root and uses Vein's toolchain version and dependency lock. For
local Vein changes, export `TOJI_VEIN_SOURCE=../vein` before fetching and building.

- `make native` builds the Blood CLI, `libcli.a` and `cli.h` (with the SVG Imprinter enabled), plus `libimprinter.a`,
  `libengine.a`, `engine.h` and the public headers in `include/` for C++ callers. Link the Imprinter before the engine.
- `make TOJI_IMPRINTER=OFF` builds the pure Blood CLI (`cli_core.main`) without a C++ compiler, Cairo, librsvg, libxml2,
  Pango or Fontconfig.
- `make wasm` builds `processor.wasm` and copies [processor.mjs](wasm/processor.mjs). Use `make package-wasm` to prepare
  the files for Vite.
- `make test-blood` checks, lints and tests the Blood workspace.

## Compare protected content

Run `make inspector` with Blood, Clang, pkg-config and the QPDF development files. The [inspector](../test/preserve/)
uses libqpdf to read the PDF independently of Vein. The CLI, Imprinter and WASM processor do not link to libqpdf.

In `.local/var/<os>-<arch>/cpp/build/`, run `preserve/preserve original.pdf edited.pdf reset.pdf`. The inspector
compares each candidate with the original. With one file, it prints a JSON array of page digests for selection and
reordering tests.

The comparison covers page boxes, rotation, units, path operands, clips, transformations, Form bounds and placement,
text operators, embedded font programs and images. It allows changes to paint. Use the contract tests for metadata,
navigation and edit permissions. Compare Poppler rasters separately for appearance.
