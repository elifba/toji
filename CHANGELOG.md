# Changelog

## Unreleased

### Changed

- Rename the CLI `imprint` command to `prepare`, the build flag `TOJI_IMPRINTER` to `TOJI_PREPARE`, and the producer
  error code `imprinter-error` to `prepare-error`.
- Replace `toji profiles input.pdf` with `toji describe input.pdf --profiles`.
- Name PDFs without a Toji manifest "plain PDFs" in the specification and CLI diagnostics.
- Read page sizes, labels, bookmarks and document metadata through the browser processor. Opening a large PDF no longer
  requests every page from the rendering worker.
- Load successive PNG previews faster in the browser by keeping the validated PDF open.
- Build the native CLI and browser processor with Blood and GNU Make. The CLI can omit the SVG producer.
- Run `make test`, package WASM and generate browser Recipe cases without Ruby. The independent PDF comparison uses
  libqpdf. Use `make test-native` for the full native integration suite.
- Use the Blood processor and Goya for CLI and browser PDF edits and Recipe operations. The reader rejects PDF arrays
  and dictionaries with more than 1,048,576 entries.
- Prepare SVGs with initial style values and an optional PNG preview in a single PDF write.
- Speed up PDF validation, style editing, and SVG-to-PDF preparation, and reduce output PDF sizes with in-place Form
  replacement, repeated `<use>` template instancing, shared row Forms, raw PNG preview storage, and sub-Form caching.
- Speed up browser and CLI style editing with cross-page Form deduplication, reusable document sessions, compiled paint
  transforms, and direct single-pass PDF updates.
- Keep the active PDF session open across browser style edits, apply discrete style actions immediately without
  debounce, and preserve unchanged page thumbnails across updates.

### Fixed

- Keep magnified details within the visible PDF page, including while moving the lens along a cropped edge.
- Keep the browser WASM processor alive across clean processing errors, and reuse extracted page buffers larger than 16
  MiB without failing on subsequent unchanged requests.
- Re-apply active style profiles cleanly when clearing overrides, keep opacity inputs synchronized with slider edits,
  and avoid clearing status notices on redundant offline updates.
- Clean up unused Inputs during Recipe replay, and reset Output covers when returning to the default page.
- Keep page previews and style edits with the correct PDF when you switch Inputs. Restart a cancelled preview
  immediately when the page becomes visible again.
- Return the complete PDF and its page details when a Plan keeps the original document unchanged.
- Show the filename first in PDF details and sort the other metadata keys without regard to case.
- Count each Input instance against the shared limits when several instances use the same PDF in a Recipe.
- Reject a Recipe if the generated Plan or aligned Recipe exceeds the JSON item limit.
- Apply the shared traversal limit to form fields and expanded Plan pages. Report the Input instance for invalid source
  definitions.
- Read PNG previews in PDF attachments that use the ASCIIHex filter.
- Open PDFs with long lists of sibling bookmarks without counting each bookmark as a nested level.
- Show PDF details in a consistent order regardless of the order of the fields in the Recipe.
- Keep desktop Grid cards and Page thumbnails aligned when the scrollbar occupies space.
- Keep Recipe JSON Lines valid when a file name contains invalid UTF-8 bytes.
- Newly written prepared PDFs declare at least PDF 1.7. Composition retains higher input versions.
- Toji no longer requests a missing JavaScript file at startup.
- Convert known millimeter page dimensions to points before sizing preview canvases so Grid thumbnails render at the
  intended pixel resolution, and double-buffer same-page redraws to prevent flicker.

## 1.0.0 - 2026-12-11

### Added

- Compose PDFs, edit declared styles, and save and reuse Recipes in the browser.
- Use the native CLI to compose PDFs, edit styles, and prepare editable PDFs from SVG.
- Watch screencasts on preparing a styled booklet and reusing it with a Recipe.
