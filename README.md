# Toji

Toji selects, repeats, and combines pages from one or more PDFs. It can insert blank pages and change the page order.

A prepared PDF also declares editable colors, line widths, opacity, and visibility. You can change or restore those
styles while keeping the text, shapes, and page layout intact.

[Open Toji](https://toji.alef.tr/) in a modern browser. Your PDFs stay on your device. After Toji reports that it is
ready offline, you can compose PDFs without a network connection.

## Components

- [Web app](web/README.md) — local PDF composer that runs in the browser.
- [`toji` CLI](cli/README.md) — PDF and Recipe commands for scripts.
- [Library](lib/README.md) — shared Blood PDF processor, WASM adapter, and C++ SVG producer.

The [project specification](doc/spec.md) explains design decisions and links to each detailed contract.

See [CHANGELOG.md](CHANGELOG.md) for release notes.

## Demo files

The [demo catalog](web/demos/README.md) lists the PDFs and Recipes that ship with the web app. The optional
[demo sources](doc/demo/README.md) can regenerate them.

## Build and checks

See the [CLI build instructions](cli/README.md#build) to build `toji`, [AGENTS.md](AGENTS.md#build-and-validation) for
development workflows, and the [test guide](doc/test.md) for browser and evidence setup.

Toji uses the [GNU GPL version 3 only](LICENSE) license (`GPL-3.0-only`).
