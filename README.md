# Toji

Toji selects, repeats, and combines pages from one or more PDFs. It can insert blank pages and change the page order.

A prepared PDF also declares editable colors, line widths, opacity, and visibility. You can change or restore those
styles while keeping the text, shapes, and page layout intact.

[Open Toji](https://toji.alef.tr/) in a modern browser. Your PDFs stay on your device. After Toji reports that it is
ready offline, you can compose PDFs without a network connection.

## Components

- [Toji](web/README.md) is a local PDF composer that runs in the browser.
- [`toji`](cli/README.md) provides PDF and Recipe commands for scripts.
- [Library](lib/README.md) contains the shared PDF processor and native SVG Imprinter.

The [project specification](doc/spec.md) explains design decisions and links to each detailed contract.

See [CHANGELOG.md](CHANGELOG.md) for release notes.

## Demo files

The [demo catalog](web/demos/README.md) lists the PDFs and Recipes that ship with the web app. The optional
[demo sources](doc/demo/README.md) can regenerate them.

## Build and checks

See the [build instructions](cli/README.md#build-from-source) to build `toji`. For development builds and tests, see
[AGENTS.md](AGENTS.md#build-and-validation) and the [test guide](doc/test.md).

Toji uses the [GNU GPL version 3 only](LICENSE) license (`GPL-3.0-only`).
