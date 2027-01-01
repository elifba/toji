# Toji Agent Instructions

## Before editing

Read the [project specification](doc/spec.md) and the contract for the affected behavior.

| Change                                                                   | Owner                               |
| ------------------------------------------------------------------------ | ----------------------------------- |
| Manifest, metadata, paint, baselines, or PDF representation              | [PDF contract](doc/spec/pdf.md)     |
| Processor, limits, native/WASM boundary, Plan, Recipe, or SVG production | [Library contract](doc/spec/lib.md) |
| Commands, request files, diagnostics, or output installation             | [CLI contract](doc/spec/cli.md)     |
| Workspace behavior, local processing, or product vocabulary              | [Web contract](doc/spec/web.md)     |
| Appearance, layout, focus presentation, motion, or UI anatomy            | [GUI contract](doc/spec/gui.md)     |
| Browser/SDK setup, viewport acquisition, calibration, or evidence        | [Test guide](doc/test.md)           |

Follow the [preview gate](#preview-and-mockups) before UI edits. Use the owning contract's glossary. Keep exact CSS
values and keyframes in source. If code and a contract disagree, identify the difference before changing the contract.

Read callers and tests before refactoring. Give shared logic one owner and match sibling names when adding paths. Prefer
focused integration tests for behavior gaps. Before handoff, review the affected surface for stale code, tests, docs,
and generated files. Update the owning documents and make sure that relative links and anchors resolve.

## Ownership and files

Follow the [component boundaries](doc/spec.md#ownership). Keep the Blood CLI and shared file policy in `cli/` and real
Onyx and Kata integrations in their repositories. The root [Makefile](Makefile) runs the Blood, Node and Minitest
suites.

Keep project inputs in Git. Keep dependency checkouts in `.local/src/`, builds and retained evidence in `.local/var/`,
disposable outputs in `.local/tmp/`, and one-off scripts in `.local/bin/`. Follow
[tool storage](doc/test.md#tool-storage) for SDKs and caches outside Dropbox.

Builds, tests, and runtime use the versioned [fixtures](web/demos/README.md). Regenerate demos or capture screencasts
only on request. Follow the [demo guide](doc/demo/README.md) or [capture guide](doc/help/README.md). Published
screencasts live in `web/public/help/`.

## Build and validation

Run commands from the repository root. Use the pinned Node version and CI tool versions.

- Install GNU Make, Git, `shasum`, Blood 0.0.28 and Clang 22 or later. CI uses LLVM 23. Put `clang++`, `clang-format`
  and `clang-tidy` on PATH. For WASM, install LLVM's `wasm-ld` or set `BLOOD_WASM_LD` to its path.
- For the SVG producer (`toji prepare`), install pkg-config and the development libraries for Cairo, librsvg, libxml2,
  Pango and Fontconfig. Set `TOJI_PREPARE=OFF` for the plain CLI without SVG preparation.
- For `make test`, install Node.js, pkg-config, QPDF and its development files (`libqpdf-dev` on Ubuntu). Only the
  independent test inspector links to libqpdf.

Run `make fetch` to get the pinned [Vein](https://github.com/elifba/vein) checkout and verify the locked packages. For
development with a different checkout, export `TOJI_VEIN_SOURCE` before fetching and building. Run `make` for the native
CLI. The build directory is `.local/var/<os>-<arch>/cpp/build/`. The `native` and `native-plain` directories keep the
two `TOJI_PREPARE` settings separate. Set `TOJI_CLI` to run native tests against another executable. Sanitizer and
package tests always use their own builds.

Run `make test` for the Blood suite, the independent PDF comparison and the WASM packaging checks. The CLI build, WASM
package, Recipe cases, plain CLI checks (`make TOJI_PREPARE=OFF test-native`) and web workflow also run without Ruby.
See [web setup](web/README.md#development).

The full native, sanitizer, WASM parity and Linux archive checks use Minitest and HexaPDF. For these checks, install the
pinned Ruby version, Bundler, OpenSSL development files, `rsvg-convert`, `qpdf` and `pdftoppm`. Use the Bundler paths in
`.envrc` or set them before installing the bundle.

```sh
export BUNDLE_PATH="$PWD/.local/var/ruby"
export BUNDLE_APP_CONFIG="$BUNDLE_PATH"
export BUNDLE_GEMFILE="$PWD/test/Gemfile"
bundle install
make -j4 test-native
```

Run the applicable gates before publication.

| Change                                       | Tasks                                                      |
| -------------------------------------------- | ---------------------------------------------------------- |
| Processor or shared PDF contract             | `make test-blood test-native test-wasm package-wasm`       |
| Ownership, bounds, allocation, or arithmetic | Also `make test-sanitize` with ASan/UBSan                  |
| Native SVG producer (`prepare`)              | `make test-prepare`                                        |
| CLI commands or file policy                  | `make test-cli`                                            |
| Packaging                                    | `make test-package` and the relevant package target        |
| Web asset setup                              | `make setup-web test-web`, followed by the web gates below |

Run native, sanitizer and WASM suites sequentially on each host because they share test outputs. By default,
`make test-wasm` builds the WASM module. Set `TOJI_WASM` to the absolute path of a packaged `processor.mjs` to check
parity against that package. Use `make test-contract` and `make test-inspector` for focused checks. For C++ changes,
also run `make format-check lint`. See the [independent PDF comparison](test/preserve/README.md) for manual checks.

### Processor and SVG producer review

Follow the [library implementation boundaries](doc/spec/lib.md#implementation-boundaries) and the
[PDF protection rules](doc/spec/pdf.md#protected-content). Review all mutable paths to shared PDF objects. Use
independent libqpdf content and geometry comparisons and Poppler appearance comparisons at relevant 150/300 DPI cases.

For SVG producer changes, compare with librsvg. Reject unexplained raster differences before changing references.
Measure before optimizing. `qpdf --check` alone cannot establish preservation or full PDF conformance. Record platform
versions, revision, PDF digests, and results before changing support claims or printer defaults.

Physical devices, screen readers, printers, and hosted workflows require their own evidence.

## Web

Use `svelte-code-writer` and `svelte-core-bestpractices` for Svelte work and `good-css` and `modern-css` for CSS when
available. Run the Svelte autofixer on affected components. Reuse [styles](web/src/css/main.css), the
[logo](web/public/logo.svg), existing controls, and both themes. Keep user PDFs and document-derived values out of the
offline cache.

Start each CSS, TypeScript, and Svelte file under `web/src/` with a useful one-line responsibility or ownership comment.
Follow it with one blank line. Update the comment when the responsibility changes.

Before UI publication, pass the GUI [alignment](doc/spec/gui.md#alignment) and [validation](doc/spec/gui.md#validation)
gates. Use focused browser tests and screenshots for alignment fixes. Exercise keyboard, narrow layouts, enlarged text,
both themes, and recovery.

[Oxfmt](.oxfmtrc.json) owns formatting, including Markdown. Exclude `.local/` and `node_modules/`.
[Oxlint](.oxlintrc.json) covers scripts and Svelte script blocks. `svelte-check` uses TypeScript 6 for Svelte
diagnostics. The worker and Node projects use TypeScript 7. Do not add competing formatters or linters. Keep
`offline.worker.ts` and `processor.worker.ts` as worker entrypoints. Keep worker types separate from the DOM application
in `tsconfig.worker.json`.

### Setup and checks

Match `node --version` to `.node-version`. Run `make setup-web` to install or refresh web dependencies. Build and
package WASM before Vite work. Set `TOJI_WASM_DIR` to use a package outside `.local/var/package/wasm/`.

```sh
npm run test:minimal
npm run test:standard
npm run test:full
```

Use focused checks during development, standard before publication, and full before releases. Run browser suites
sequentially per host. See the [browser guide](doc/test.md#browser-checks) for modes, CI groups, and evidence
requirements.

### Preview and mockups

Before a UI or mockup edit, start or reuse `npm run dev -- --port 5173 --strictPort`. Make sure that the URL responds
and share it before editing. Keep the server until push, then stop it.

`?demo` opens the demo menu. `?demo=single` opens the four-page fixture with eight Output pages. Development accepts
`?demo=single&paint` for Style with Filled. Preview: `npm run preview -- --port 4173 --strictPort`.

Keep self-contained HTML mockups under `.local/tmp/web/`, using project tokens and vocabulary. Retain descriptive
variants for comparison. Add `package.json` with `{"private":true}` there to retain its Vite cache. Serve with
`web/node_modules/.bin/vite .local/tmp/web --host 127.0.0.1 --port 4174 --strictPort`. Use
`web/node_modules/.bin/playwright screenshot` for screenshots. Deliver working URLs or absolute file links.

### Playwright CLI

Set `PLAYWRIGHT_MCP_OUTPUT_DIR` to the absolute path of the repository's `.local/tmp/playwright-cli/` before you open or
attach a `playwright-cli` session. The absolute path keeps automatic output under the root `.local/` directory from any
working directory in the repository.

```sh
repo_root=$(git rev-parse --show-toplevel) &&
  PLAYWRIGHT_MCP_OUTPUT_DIR="$repo_root/.local/tmp/playwright-cli" playwright-cli open
```

## Packaging and releases

Run `make package-wasm` to build and install the verified browser package in `.local/var/package/wasm/`. The package
step checks the Blood version, Vein digest and both WASM file digests. If a file differs from its record, rebuild with
`make -B wasm` before packaging. Use the complete Blood distribution so the package contains its notices.

On Linux x86_64, `make package-native` builds the CLI, runs native tests and writes the development archive to
`.local/var/package/toji-linux-x86_64.tar.gz`. Keep GPL-3.0-only, dependency versions, notices and provenance in the
packages.

Keep root `VERSION` as `MAJOR.MINOR.PATCH`, without a prefix. Follow
[Semantic Versioning](https://semver.org/spec/v2.0.0.html). Use `v<VERSION>` for release tags. Contract versions and web
Build IDs have separate meanings. Homebrew packages require immutable release sources and SHA-256 digests. Follow
[Keep a Changelog](https://keepachangelog.com/en/1.1.0/). Record user-visible changes in [CHANGELOG.md](CHANGELOG.md).
Keep `Unreleased` first, then releases newest first as `MAJOR.MINOR.PATCH - YYYY-MM-DD`. Use only nonempty categories.
At release, move `Unreleased` entries to that version and use them as release notes. Before publishing, pass native,
sanitizer, WASM, and full web checks. Follow every release CI run to completion.
