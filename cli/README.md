# `toji`

`toji` reads, styles, and combines PDFs. It also prepares editable PDFs from SVG. PDF commands write to a destination
you specify and leave existing files intact. Processing commands report results as JSON.

Ordinary PDFs support `describe`, `profiles`, `extract`, and `compose`. Style and reset require a PDF with editable
paint. Verify accepts any PDF with a valid Toji manifest, including one that declares only page metadata.

## Build from source

Install GNU Make, Git, `shasum` and [Blood](https://github.com/anomalyco/blood) 0.0.28. For SVG production, also install
Clang 22 or later, pkg-config and the development libraries for Cairo, librsvg, libxml2, Pango and Fontconfig. Run these
commands from the repository root.

```sh
make fetch
make -j4 native
```

Find `toji` in `.local/var/<os>-<arch>/cpp/build/native/`, for example `.local/var/darwin-arm64/cpp/build/native/` on
Apple silicon. To omit `imprint` and the graphics libraries, run `make TOJI_IMPRINTER=OFF`. That build writes to the
adjacent `native-core/` directory.

## Use

Run the built executable directly or put it on your `PATH`. Run `toji --help` for command syntax.

```sh
toji describe input.pdf
toji profiles input.pdf
toji style input.pdf --overrides changes.json --output edited.pdf
toji style input.pdf --profile inkjet --output inkjet.pdf
toji style input.pdf --set print --profile inkjet --output inkjet-print.pdf
toji reset input.pdf --output original.pdf
toji extract input.pdf --pages pages.json --output selected.pdf
toji compose plan.json --inputs inputs.json --output composed.pdf
toji apply recipe.json --root ./pdfs --output composed.pdf
toji apply recipe.json --inputs bindings.json --output composed.pdf
toji resolve recipe.json --inputs bindings.json --jsonl
toji align recipe.json --inputs bindings.json --output aligned.json
toji imprint source.svg --declaration parameters.json --output prepared.pdf
toji verify prepared.pdf
toji --version
```

Use parameter IDs from `describe` in `changes.json`. An extraction request of `[0,2]` keeps the first and third physical
pages. Composition uses a [Plan and separate Input bindings](../doc/spec/cli.md#requests).

`compose` and `apply` write the composed PDF to `--output` and return its Provenance JSON on stdout. Provenance maps the
result's pages and parameters to their sources. Use `--force` to accept a Recipe review for one operation. Errors and
producer vetoes always stop the command.

`apply` consumes a portable [Recipe](../doc/spec/lib.md#portable-recipes) containing logical Input IDs, Input instance
styles, and composition choices. Use `--inputs bindings.json` to map IDs to PDF paths, such as
`{"book":"pdfs/updated-book.pdf"}`. Without explicit bindings, the CLI treats each ID as a relative path. It appends
`.pdf` when needed and looks under the working directory or `--root`. `align` writes a separate Recipe with updated
references. Use `--jsonl` for one JSON object per diagnostic or result, or `--verbose` for more detail on stderr. See
the [Recipe execution rules](../doc/spec/cli.md#recipe-execution) for Input checks and path limits.

`profiles` returns the available sets and profile IDs. If an ID belongs to more than one set, supply `--set`. Selecting
a profile restores omitted parameters in that set to their baselines. Use either `--profile` or `--overrides`.

The [CLI specification](../doc/spec/cli.md) defines options, stdin, exit codes, diagnostics, and output installation.
The [library specification](../doc/spec/lib.md#svg-declarations) defines SVG declarations.

Command logic, argument parsing, cancellation, and atomic file installation live in Blood across
[main.blood](main.blood), [commands.blood](commands.blood), [recipe.blood](recipe.blood),
[imprint.blood](imprint.blood), [args.blood](args.blood), [io.blood](io.blood), and [format.blood](format.blood). The
core build uses [core/](core/). The Imprinter-enabled build links the Blood CLI static library from [svg/](svg/) with
the minimal SVG C ABI in [lib/svg/](../lib/svg/). Follow the
[root build and validation guide](../AGENTS.md#build-and-validation) for CLI checks.
