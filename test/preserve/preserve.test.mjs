// Compare protected page content independently of Toji's PDF reader and writer.
import assert from "node:assert/strict"
import { execFileSync, spawnSync } from "node:child_process"
import { mkdirSync, mkdtempSync, rmSync, writeFileSync } from "node:fs"
import { join } from "node:path"
import { after as cleanup, test } from "node:test"

const { TOJI_PRESERVE: preserve, TOJI_CLI: cli } = process.env
assert.ok(preserve, "TOJI_PRESERVE must point to the built preserve inspector executable.")
assert.ok(cli, "TOJI_CLI must point to the built toji CLI executable.")
mkdirSync(".local/tmp/test", { recursive: true })
const directory = mkdtempSync(".local/tmp/test/inspector-")
cleanup(() => rmSync(directory, { recursive: true, force: true }))
const original = join(directory, "original.pdf")
const candidate = join(directory, "candidate.pdf")
const content = "1 0 0 1 0 0 cm 10.000 10 20 20 re W n 10.000 10 20 20 re S BT /F 10 Tf (Text) Tj ET /Image Do /Form Do"

const stream = (dict, data) => `<< ${dict} /Length ${data.length} >>\nstream\n${data}\nendstream`

function fixture(
  path,
  {
    program = content,
    font = "font bytes",
    image = "\x80",
    imageDict = "",
    width = 1,
    page = "",
    form = "",
    drawing = "10.000 10 20 20 re S",
    size = 100,
    bound = 100,
    split = false,
    extra = [],
  } = {},
) {
  const objects = [
    "<< /Type /Catalog /Pages 2 0 R >>",
    `<< /Type /Pages /Count 1 /Kids [3 0 R] /MediaBox [0 0 ${size} 100] >>`,
    `<< /Type /Page /Parent 2 0 R /Contents ${split ? "[4 0 R 8 0 R]" : "4 0 R"} ${page} /Resources <<
      /Font << /F << /DescendantFonts [<< /FontDescriptor << /FontFile2 5 0 R >> >>] >> >>
      /XObject << /Image 6 0 R /Form 7 0 R >> /Shading << /ShA << /ShadingType 2 >> >> >> >>`,
    stream("", split ? program.slice(0, program.indexOf(" W")) : program),
    stream("", font),
    stream(`/Subtype /Image /Width ${width} /Height 1 /ColorSpace /DeviceGray /BitsPerComponent 8 ${imageDict}`, image),
    stream(`/Subtype /Form /BBox [0 0 ${bound} 100] ${form}`, drawing),
  ]
  if (split) objects.push(stream("", program.slice(program.indexOf(" W"))))
  objects.push(...extra)
  let pdf = "%PDF-1.7\n"
  let table = `xref\n0 ${objects.length + 1}\n0000000000 65535 f \n`
  for (const [index, object] of objects.entries()) {
    table += `${String(pdf.length).padStart(10, "0")} 00000 n \n`
    pdf += `${index + 1} 0 obj\n${object}\nendobj\n`
  }
  writeFileSync(
    path,
    `${pdf}${table}trailer << /Size ${objects.length + 1} /Root 1 0 R >>\nstartxref\n${pdf.length}\n%%EOF\n`,
    "latin1",
  )
}

function inspect(...files) {
  return JSON.parse(execFileSync(preserve, files, { encoding: "utf8" }))
}

function compare(before, after, equal = false) {
  fixture(original, before)
  fixture(candidate, after)
  const expected = inspect(original)
  const actual = inspect(candidate)
  assert.equal(actual.length, 1)
  if (equal) assert.deepEqual(actual, expected)
  else {
    assert.notDeepEqual(actual, expected, JSON.stringify(after))
    const result = spawnSync(preserve, [original, candidate], { encoding: "utf8" })
    assert.notEqual(result.status, 0)
    assert.match(result.stderr, /Protected PDF content changed/)
  }
}

test("paint and redundant graphics scopes can change", () => {
  for (const op of ["F", "f"]) compare({}, { program: `q ${content.replace("re S", "re " + op)} Q` }, true)
})

test("stream boundaries, compression, object numbers and explicit page defaults can change", () => {
  compare({}, { split: true, page: "/Rotate 0 /UserUnit 1" }, true)
  execFileSync("qpdf", ["--object-streams=generate", original, candidate])
  assert.deepEqual(inspect(original), inspect(candidate))
})

test("retain path spelling, clips, transformations, text and Form content", () => {
  for (const [before, after] of [
    ["10.000", "10"],
    ["re W", "re W*"],
    ["20 20 re W", "20 21 re W"],
    ["1 0 0 1 0 0 cm", "1 0 0 1 1 0 cm"],
    ["(Text)", "(Other)"],
  ])
    compare({}, { program: content.replace(before, after) })
  compare({}, { drawing: "10 10 20 20 re S" })
  compare({ program: "1 1 2 2 re W 3 3 4 4 re W* n" }, { program: "1 1 2 2 re W 3 3 4 4 re W n" })
})

test("compare effective graphics state for repeated paths and shading", () => {
  for (const change of ["2 0 0 2 0 0 cm", "5 5 20 20 re W n"]) {
    for (const paint of ["30 30 10 10 re f", "/ShA sh", "/Image Do", "/Form Do"])
      compare(
        { program: `q ${change} 5 5 10 10 re f Q ${paint}` },
        { program: `${change} q 5 5 10 10 re f Q ${paint}` },
      )
  }
})

function rejection() {
  const result = spawnSync(preserve, [candidate], { encoding: "utf8" })
  assert.equal(result.signal, null)
  assert.notEqual(result.status, 0)
  return result.stderr
}

test("reject incomplete input, state imbalance, excessive nesting and recursive Forms", () => {
  for (const program of [
    "q",
    "Q",
    "10 10 20 20 re W",
    "q ".repeat(65) + "Q ".repeat(65),
    "10 20",
    "/Missing Do",
    "BI /W 1 ID x",
  ]) {
    fixture(candidate, { program })
    assert.match(rejection(), /Cannot inspect/, program)
  }
  fixture(candidate, { drawing: "/Form Do" })
  assert.match(rejection(), /Cannot inspect/)
})

test("compare page boxes, rotation, units, Form bounds and explicit matrices", () => {
  compare({}, { size: 110 })
  for (const box of ["CropBox", "BleedBox", "TrimBox", "ArtBox"]) compare({}, { page: `/${box} [0 0 90 100]` })
  for (const page of ["/Rotate 90", "/UserUnit 2"]) compare({}, { page })
  for (const x of [0, 5]) compare({}, { form: `/Matrix [1 0 0 1 ${x} 0]` })
  compare({}, { bound: 90 })
})

test("compare inherited font programs, image streams, metadata and inline images", () => {
  for (const change of [{ font: "other font" }, { image: "\x81" }, { width: 2 }]) compare({}, change)
  compare({ program: "/Form Do", drawing: "/Image Do" }, { program: "/Form Do", drawing: "/Image Do", image: "\x81" })
  const inline = "q BI /W 1 /H 1 /BPC 8 /CS /G ID 0 EI Q"
  compare({ program: inline }, { program: inline.replace("ID 0", "ID 1") })
  const maskDict = "/Subtype /Image /Width 1 /Height 1 /ColorSpace /DeviceGray /BitsPerComponent 8"
  compare(
    { imageDict: "/SMask 8 0 R", extra: [stream(maskDict, "\x40")] },
    { imageDict: "/SMask 8 0 R", extra: [stream(maskDict, "\x80")] },
  )
  compare({ imageDict: "/Mask [0 0]" }, { imageDict: "/Mask [0 1]" })
})

test("native style and reset preserve all four prepared pages", () => {
  const source = "web/demos/dolor.pdf"
  const styled = join(directory, "styled.pdf")
  const reset = join(directory, "reset.pdf")
  execFileSync(cli, ["style", source, "--profile", "inkjet", "--output", styled])
  execFileSync(cli, ["reset", styled, "--output", reset])
  for (const path of [styled, reset]) execFileSync(cli, ["verify", path])
  assert.deepEqual(inspect(source, styled, reset), { independent: "qpdf", pages: 4, protected: true })
})
