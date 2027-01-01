# Library

Shared Blood processor for native and WebAssembly hosts, plus the Blood PDF preparation package and the C++ SVG
producer.

| Directory            | Role                                                                |
| -------------------- | ------------------------------------------------------------------- |
| [engine/](engine/)   | Blood PDF operations, validation, composition, and Recipe handling. |
| [prepare/](prepare/) | Blood declaration checks, baseline capture, and prepared PDF write. |
| [session/](session/) | Stateful handle-based Blood session for WASM and C FFI callers.     |
| [wasm/](wasm/)       | JavaScript WASM session adapter (`processor.mjs`).                  |
| [cpp/](cpp/)         | C++ SVG producer, C ABI bridge, and `toji::prepare()` API.          |

## Build

Install the prerequisites in [AGENTS.md](../AGENTS.md#build-and-validation) and run from the repository root:

```sh
make fetch
make -j4 native
make package-wasm
```

- `make native` builds `toji`, `libcli.a`/`cli.h`, `libprepare.a`, `libengine.a`/`engine.h`, and `include/*.hh`.
- `make TOJI_PREPARE=OFF` builds the plain Blood CLI without C++ or graphics libraries.
- `make test-blood` checks, lints, and tests the Blood workspace.
- Set `TOJI_VEIN_SOURCE=../vein` before fetching to test local [Vein](https://github.com/elifba/vein) changes.

The [library contract](../doc/spec/lib.md) owns operations, limits, and buffer ownership. The
[PDF contract](../doc/spec/pdf.md) owns the file format. See [test/preserve/README.md](../test/preserve/README.md) for
the independent libqpdf comparison tool.
