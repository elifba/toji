# Toji web app

Browser-based PDF composer running locally at [toji.alef.tr](https://toji.alef.tr/). PDFs stay on the device; the app
works offline after asset installation completes.

## Development

Use the Node.js version in [`.node-version`](../.node-version) and the prerequisites in
[AGENTS.md](../AGENTS.md#build-and-validation). Run from the repository root:

```sh
make fetch
make package-wasm setup-web
npm run dev
```

Skip `make fetch` and `make package-wasm` when using an existing verified WASM package (`TOJI_WASM_DIR` overrides
`.local/var/package/wasm/`). Run `make fixtures-recipe` before the workspace or feedback browser tests.

Open the Vite URL to load local PDFs, `?demo` for the examples menu, or `?demo=single` for the four-page sample with
eight Output occurrences. Restart Vite after changing packaged WASM, public files, or demo assets.

## Source layout

- `src/css/` — stylesheets
- `src/model/` — pure TypeScript domain logic (zero DOM or Svelte dependencies)
- `src/probe/` — dev-only `?geometry` measurement tool (excluded from production builds)
- `src/` — Svelte components, reactive state, DOM helpers, and workers

See [AGENTS.md](../AGENTS.md#web) for formatting, linting, preview, and test commands. See the
[web contract](../doc/spec/web.md), [GUI contract](../doc/spec/gui.md), [test guide](../doc/test.md), and
[demo catalog](demos/README.md) for product behavior, evidence, and fixtures.
