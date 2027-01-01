# `toji`

`toji` is the batch command-line interface for PDF inspection, styling, extraction, composition, Recipe execution, and
SVG-to-PDF preparation.

## Build

Install the prerequisites in [AGENTS.md](../AGENTS.md#build-and-validation) and run from the repository root:

```sh
make fetch
make -j4 native
```

The executable is written to `.local/var/<os>-<arch>/cpp/build/native/toji`. Run `make TOJI_PREPARE=OFF` to build the
plain Blood CLI without `prepare` or graphics libraries; that build writes to `native-plain/`.

## Commands

Run `toji --help` for full syntax and options.

- `describe PDF [--profiles]` — print PDF description, or only its profile sets
- `verify PDF` — validate a prepared PDF contract
- `style PDF --output PDF (--overrides JSON | --profile ID [--set ID])` — apply style changes
- `reset PDF --output PDF [--ids JSON]` — restore selected or all baselines
- `extract PDF --output PDF --pages JSON` — keep unique physical pages in order
- `compose PLAN --output PDF --inputs JSON` — execute a Plan
- `resolve RECIPE`, `apply RECIPE --output PDF`, `align RECIPE --output JSON` — Recipe operations
- `prepare SVG --output PDF --declaration JSON` — prepare an editable PDF from SVG
- `--version` — print software, contract, and dependency versions

The [CLI contract](../doc/spec/cli.md) owns options, stdin, exit codes, diagnostics, Recipe lookup, and output
installation. The [library contract](../doc/spec/lib.md#svg-declarations) owns SVG declarations.
