#!/usr/bin/env node
// Build the same Recipe input cases for the CLI, WASM and browser suites.
import { execFileSync } from "node:child_process"
import { readFileSync, writeFileSync } from "node:fs"
import { join, resolve } from "node:path"
import { install } from "../../lib/package.mjs"

const cliArg = process.argv[2] ?? process.env.TOJI_CLI
if (!cliArg) throw new Error("Provide TOJI_CLI or pass the CLI path as the first argument.")
const cli = resolve(cliArg)
const output = resolve(process.argv[3] ?? ".local/var/fixtures/recipe")
const command = (...args) => execFileSync(cli, args, { stdio: "pipe" })
const load = (path) => JSON.parse(readFileSync(path, "utf8"))
const cases = load(join(import.meta.dirname, "cases.json"))
const declaration = load(join(import.meta.dirname, "declaration.json"))
const save = (path, data) => {
  writeFileSync(path, JSON.stringify(data, null, 2) + "\n")
  return path
}

install(output, (directory, temp) => {
  const path = (name) => join(temp, name)
  const pdf = (name) => join(directory, `${name}.pdf`)
  const pages = ["Cover", "Guides", "Practice"].map((name, index) => {
    const source = String(index)
    const page = path(`page-${index}.pdf`)
    command(
      "prepare",
      join(import.meta.dirname, "source.svg"),
      "--declaration",
      save(path("declaration.json"), { ...declaration, page: { name } }),
      "--output",
      page,
    )
    return [source, page]
  })
  const inputs = save(path("inputs.json"), Object.fromEntries(pages))
  const sources = Object.fromEntries(pages.map(([input]) => [input, { input, overrides: {} }]))
  const parts = [{ pages: pages.map(([source]) => ({ source, page: 0 })) }]
  function compose(title) {
    const plan = save(path("plan.json"), { version: 1, sources, parts, metadata: { title, coverPage: 1 } })
    const result = path(title + ".pdf")
    command("compose", plan, "--inputs", inputs, "--output", result)
    return result
  }

  const original = compose("Recipe checks")
  const manifest = JSON.parse(execFileSync("qpdf", ["--show-attachment=toji.json", original]))
  manifest.publication = { id: "toji/recipe-checks", compat: 1 }
  function revise(name, source, data) {
    const file = save(path("toji.json"), data)
    execFileSync("qpdf", [
      source,
      "--add-attachment",
      file,
      "--replace",
      "--mimetype=application/json",
      "--",
      pdf(name),
    ])
  }
  revise("base", original, manifest)
  revise("update", compose("Updated recipe checks"), manifest)
  revise("compat", original, { ...manifest, publication: { ...manifest.publication, compat: 2 } })
  revise("format", original, { ...manifest, version: 999 })
  revise("style", original, {
    ...manifest,
    profileSets: manifest.profileSets.map((set) => ({ ...set, family: "other" })),
  })
  const unnamed = structuredClone(manifest)
  for (const page of unnamed.pages) delete page.name
  revise("unnamed", original, unnamed)

  for (const [name, selection] of Object.entries({ review: [0, 2, 1], page: [0], count: [0, 1] }))
    command("extract", pdf("base"), "--pages", save(path("pages.json"), selection), "--output", pdf(name))
  const bindings = save(path("bindings.json"), { book: pdf("base") })
  const seed = save(path("seed.json"), {
    version: 1,
    inputs: { book: {} },
    sources: { source: { input: "book", profiles: [{ family: "checks", name: "Fine", all: true }] } },
    parts: [{ pages: [{ source: "source", pages: "all" }] }],
  })
  command("align", seed, "--inputs", bindings, "--output", path("aligned.json"), "--force")
  const reference = load(path("aligned.json"))
  reference.inputs.book.title = "Recipe checks"
  for (const { id } of cases) {
    const recipe = structuredClone(reference)
    if (id === "page") recipe.parts[0].pages = [{ source: "source", page: 2 }]
    save(join(directory, id + ".json"), recipe)
  }
  save(join(directory, "cases.json"), cases)
})
console.log(JSON.stringify({ directory: output, cases: cases.map((entry) => entry.id) }))
