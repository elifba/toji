# Preservation inspector

Independent PDF content and geometry comparator built on Blood and `libqpdf` (separate from Vein). The CLI, C++ SVG
producer, and WASM processor do not link to `libqpdf`.

## Build and run

Install Blood, Clang, `pkg-config`, and QPDF development files, then run from the repository root:

```sh
make inspector
```

From `.local/var/<os>-<arch>/cpp/build/`:

```sh
preserve/preserve original.pdf edited.pdf reset.pdf
```

With one PDF, `preserve` prints a JSON array of page digests for selection and reordering checks. With multiple PDFs, it
compares each candidate against the first across page boxes, rotation, units, path operands, clips, transforms, Form
bounds and placement, text operators, embedded font programs, and images while allowing paint changes.

Run `make test-inspector` for the automated preservation suite. Use contract tests for metadata and navigation, and
Poppler rasters for visual checks.
