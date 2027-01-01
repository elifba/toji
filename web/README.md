# Toji

[Open Toji](https://toji.alef.tr/) to arrange pages from local PDFs. Choose pages, change their order, repeat them, or
insert blanks. A prepared PDF also exposes editable styles. Your PDFs stay on your device.

The offline-ready notice tells you when the browser has saved the application files. You can work offline after this
notice. You can also add a Home Screen icon.

Use a current browser. Older systems, including iOS 16, can show a broken layout or fail to open PDFs.

Grid shows thumbnails, List shows page names and numbers, and Page shows one large page. The views share selections and
page operations. Input shows the PDF as opened. Style changes applicable Output pages from the active Input. Open Help
for the Product tour and keyboard, mouse, and touch controls.

The [screencast menu](https://toji.alef.tr/help/) previews each full guide at a lower resolution. Open a preview for the
full-size player and its WebP, WebM, and MP4 formats. See the [capture guide](../doc/help/README.md) to remake the
screencasts.

Use **Export recipe** in the Output header to save page arrangements and style choices as JSON. Open that Recipe later
with its Input PDFs or replay it with [`toji`](../cli/README.md). If an Input changes, Toji assesses the difference and
can offer an updated Recipe. A Recipe export saves the choices. Use **Download** to save the PDF.

The [workspace contract](../doc/spec/web.md) defines behavior and terms. The [GUI contract](../doc/spec/gui.md) defines
layout and interaction requirements.

## Development

| Entry point                                                                     | Responsibility                                        |
| ------------------------------------------------------------------------------- | ----------------------------------------------------- |
| [App.svelte](src/App.svelte)                                                    | Input opening, Input choices, and owner coordination. |
| [Composer.svelte](src/workspace/Composer.svelte)                                | Pane views, Output edit interactions, and transfers.  |
| [workspace.ts](src/model/workspace.ts) and [styles.ts](src/model/styles.ts)     | Output structure, Plan validation, and style rules.   |
| [output.svelte.ts](src/state/output.svelte.ts)                                  | Accepted Parts, selection, and inspection.            |
| [Recipe.svelte](src/dialogs/Recipe.svelte) and [recipe.ts](src/model/recipe.ts) | Portable Recipe capture, Input IDs, and JSON export.  |
| [preview.svelte.ts](src/state/preview.svelte.ts)                                | Input preview processing, cancellation, and handoff.  |
| [pdf.ts](src/runtime/pdf.ts) and [processor.ts](src/runtime/processor.ts)       | PDF.js resources and cancellable processor workers.   |

[Alef UI](https://github.com/elifba/alef/blob/v0.6.0/doc/ui.md) supplies the landing page layout, logo motion, theme
control and palette. Toji owns the logo artwork, file handling, workspace and offline behavior.

Set up the [root build dependencies](../AGENTS.md#build-and-validation). Use the Node.js version in
[`.node-version`](../.node-version). Run from the repository root.

```sh
make fetch
make package-wasm setup-web
npm run dev
```

The web build and tests need no Ruby or Bundler. If you have a verified WASM package, skip `make fetch` and
`make package-wasm`. Set `TOJI_WASM_DIR` if the package is outside `.local/var/package/wasm/`.

Before the workspace or feedback browser tests, run `make fixtures-recipe` with QPDF and the native Imprinter available.
This generates the nine shared Recipe cases.

Open the Vite URL and choose or drop PDFs. Add `?demo` to open the examples menu or `?demo=single` to open four sample
pages with eight Output occurrences. See the [fixture guide](demos/README.md) for the demo files.

Restart Vite after changing packaged WASM, public files, or demo assets. See [AGENTS.md](../AGENTS.md#web) for web
checks and preview rules. See the [test guide](../doc/test.md#asset-snapshots) for asset snapshots.

### Test local Alef UI changes

The lockfile pins the GitHub release archive. For local work, run `npm run setup` in the adjacent Alef checkout once and
after its dependencies change. After each UI change, stop Vite and run these commands from the Toji root.

```sh
npm --prefix ../alef run build
npm --prefix .local/var/js install --offline --no-save ../alef/.local/var/js/elifba-alef-0.6.0.tgz
npm run dev -- --force
```

This installs the local archive without changing the release pin. Run `make setup-web` to restore the locked
dependencies.
