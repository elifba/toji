# Demo sources

Optional production sources for the versioned fixtures in [web/demos](../../web/demos/README.md). Normal builds, tests,
and runtime never load this Makefile or require its producers. Remake a sample only on request.

## Samples

| Sample  | Output       | Summary                                                                                                                                                                                                                                                                                                                                                                                                                                                           |
| ------- | ------------ | ----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `dolor` | `dolor.pdf`  | Four A4 pages from Kata's Ital Winters 7.9 mm series (`COVER`, `ital-guid-79a4-wxgx`, `ital-cros-79a4-wxgf`, `ital-cros-79a4-wxgr`), title `Italic Strokes`. Ten Style objects, 39 parameters (Cover, Patterns, Guides, Margins, Watermark), profiles `generic`, `inkjet`, `generic+`, `inkjet+`, and a distressed SAMPLE stamp (`dolor.svg`/`dolor.json`, fixed outlines, editable fill color/opacity). Used by Single, Empty, Style tests, and derived samples. |
| `minim` | `minim.pdf`  | Physical pages 2–4 of `dolor` (guide and both crosshatch pages), title `Guide sheets`, cover page 1. Retains editable paint, SAMPLE watermark, and XMP description. Seed: `minim.json`.                                                                                                                                                                                                                                                                           |
| `culpa` | `culpa.pdf`  | Physical pages 3–4 of `dolor` (full and partial crosshatch sheets), title `Crossing strokes`, cover page 2. Distinct third Input for the Recipe demo. Seed: `culpa.json`.                                                                                                                                                                                                                                                                                         |
| `magna` | `magna.pdf`  | 240 pages: sixty repetitions of `dolor` (`magna.json`). Installed as `web/demos/magna.json` and `.local/var/fixtures/magna.pdf` (never cached or bundled in production).                                                                                                                                                                                                                                                                                          |
| `nulla` | `nulla.json` | Three-input Practice session Recipe binding `book` (`dolor`), `guides` (`minim`), and `crossings` (`culpa`), title `Practice session`, cover page 1. Seed: `nulla.json`. Covers generated with Poppler (max edge 512 px; retained snapshot uses original browser-rendered covers).                                                                                                                                                                                |
| `lorem` | `lorem.pdf`  | 42-page A4 illustrated reading sample (`lorem.tex`, `lorem.png`), EB Garamond, linked contents, 40 outline entries (4 chapters, 12 sections, 24 subsections), metadata-only manifest naming page 1 `Cover`.                                                                                                                                                                                                                                                       |
| `ipsum` | `ipsum.pdf`  | 11-page A4 illustrated reading sample (`ipsum.tex`, `ipsum.png`), EB Garamond, linked contents, 3 chapter outlines. Plain PDF without authored page names or editable paint.                                                                                                                                                                                                                                                                                      |

Each sample keeps its primary sources and output named after its directory. Practice PDFs retain their authored titles
and rights metadata. Reading documents use fixed lorem ipsum text and headings; `lorem/lorem.rb` disables runtime dates,
normalizes trailer IDs with QPDF, and enforces outlines and the 2 MiB size budget.

## Explicit production

Run from the repository root with the Ruby bundle and a built native CLI:

```sh
direnv exec . make -f doc/demo/Makefile help
direnv exec . make -f doc/demo/Makefile lorem ipsum
direnv exec . make -f doc/demo/Makefile install
```

To remake everything and install:

```sh
direnv exec . make -f doc/demo/Makefile remake
direnv exec . make -f doc/demo/Makefile install
```

`install` copies completed outputs from `.local/var/demo/<name>/` into `web/demos/` (and `magna.pdf` into
`.local/var/fixtures/`) without running producers. ConTeXt intermediates stay under `.local/tmp/demo/`. Remake `nulla`
whenever `dolor`, `minim`, or `culpa` changes, keeping logical IDs `book`, `guides`, and `crossings`.

Before replacing `dolor`, compare profile edits, protected content, reset, and watermark outlines against the
independent references under `.local/` beside the output at 150 and 300 DPI.

## Optional tools

- Reading samples: ConTeXt LMTX (`2026.07.06 13:29`, LuaMetaTeX `2.11.09`) with EB Garamond, QPDF, and `toji` for
  `lorem`'s metadata-only manifest.
- Practice samples and Recipe: Ruby Kata checkout (`KATA`, default `../kata`) with locked bundle, `lib/kata.rb`, and
  `test/support/profiles.rb` (a TypeScript checkout cannot run these). `dolor` requires Onyx to run `toji prepare`.
- Recipe covers: Poppler `pdftoppm`.
- `magna`: `toji` and QPDF.

`TOJI_CLI` selects another native executable. Reading producers remove optional Info creation and modification dates.

## Review and rights

Practice snapshots retain Kata's source drawings and rights information. Keep the supplied cover PNGs unchanged:
`lorem.png` shows _Biblia Pauperum_ (Joseph Cundall, _A Brief History of Wood-engraving_, 1895); `ipsum.png` shows a
historical woodcut with a figure in a tree. New reading layout and placeholder-text sources are CC0-1.0.

After a remake, verify page counts, outlines, contents links, metadata, size budgets, and Poppler renders. Then run
asset publication, demo startup, offline, and Recipe browser checks.
