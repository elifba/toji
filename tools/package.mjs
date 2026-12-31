#!/usr/bin/env node
// Check native and WASM build provenance before installing the processor and its notices.
import { execFileSync } from "node:child_process"
import { createHash } from "node:crypto"
import { copyFileSync, existsSync, globSync, mkdirSync, readFileSync, realpathSync, writeFileSync } from "node:fs"
import { dirname, join, resolve } from "node:path"
import { isDeepStrictEqual } from "node:util"
import { install } from "./install.mjs"

const hash = (path) => createHash("sha256").update(readFileSync(path)).digest("hex")
const text = (path) => readFileSync(path, "utf8").trim()
const run = (tool, ...args) => execFileSync(tool, args, { encoding: "utf8" })

export function wasmFiles(build, destination, version) {
  const record = join(build, "processor-provenance.json")
  if (!existsSync(record)) throw new Error("WASM build provenance is missing. Rebuild WASM.")
  const info = JSON.parse(text(record))
  if (info.blood !== version)
    throw new Error(`WASM build uses a different Blood version. Rebuild with Blood ${version}.`)
  const files = {}
  for (const name of ["processor.mjs", "processor.wasm"]) {
    const target = join(destination, name)
    copyFileSync(join(build, name), target)
    files[name] = hash(target)
  }
  if (!isDeepStrictEqual(info.files, files))
    throw new Error("WASM files differ from their build provenance. Rebuild WASM.")
  return info
}

function nativeFiles(build, destination, version, compiler) {
  const executable = join(build, "toji")
  const info = JSON.parse(run(executable, "--version"))
  const direct = run("readelf", "-d", executable)
  for (const name of ["libz.", "libstdc++", "libgcc_s"])
    if (direct.split("\n").some((line) => line.includes("(NEEDED)") && line.includes(name)))
      throw new Error(`Unexpected dynamic dependency: ${name}`)
  const target = join(destination, "toji")
  copyFileSync(executable, target)
  writeFileSync(
    join(destination, "README.md"),
    `# Toji ${version}

Run \`./toji --help\` for command syntax.

Copyright (C) 2026 Recai Oktaş. Toji is licensed under GPL-3.0-only. See [LICENSE](notices/toji.txt).
`,
  )
  return {
    ...info,
    files: { toji: hash(target) },
    platform: run("uname", "-srm").trim(),
    dependencies: run("ldd", executable),
    directDependencies: direct,
    compiler: run(compiler[0], ...compiler.slice(1), "--version")
      .split("\n")[0]
      .trim(),
  }
}

function publish(kind, directory, compiler, ...cxx) {
  const native = kind === "native"
  if (!native && kind !== "wasm") throw new Error("Expected native or wasm")
  if (native && (process.platform !== "linux" || process.arch !== "x64"))
    throw new Error("This development bundle supports Linux x86_64 only.")
  const build = resolve(directory)
  const work = join(dirname(build), "workspace")
  const blood = realpathSync(compiler)
  const bloodVersion = execFileSync(blood, ["--version"], { cwd: work, encoding: "utf8" }).split(/\s+/)[1]
  const version = text("VERSION")
  const output = resolve(".local/var/package", native ? "toji-linux-x86_64" : "wasm")
  install(output, (destination) => {
    const info = native ? nativeFiles(build, destination, version, cxx) : wasmFiles(build, destination, bloodVersion)
    if (info.blood !== bloodVersion || info.veinSha256 !== text(join(work, "vein.sha256")))
      throw new Error("Processor dependencies differ from the build. Rebuild before packaging.")
    const toolchain = resolve(dirname(blood), "../../toolchains", `v${bloodVersion}`)
    const distribution = existsSync(join(toolchain, "THIRD-PARTY-NOTICES.md")) ? toolchain : dirname(blood)
    const notices = {
      "toji.txt": "LICENSE",
      "blood.txt": join(distribution, "LICENSE"),
      "blood-notices.md": join(distribution, "THIRD-PARTY-NOTICES.md"),
      "unicode.txt": join(distribution, "UNICODE-LICENSE.txt"),
      "lexer.txt": join(work, "pdf/vendor/blood/LICENSE"),
    }
    mkdirSync(join(destination, "notices"))
    for (const [name, source] of Object.entries(notices)) copyFileSync(source, join(destination, "notices", name))
    const sources = [
      "Makefile",
      "VERSION",
      "tools/install.mjs",
      "tools/package.mjs",
      ...globSync("lib/{engine,imprint,toji}/**/*.{blood,mjs,sh}").toSorted(),
    ]
    if (native) sources.push("tools/archive.rb", ...globSync("{lib,cli}/src/**/*.{cpp,hh}").toSorted())
    Object.assign(info, {
      version,
      license: "GPL-3.0-only",
      status: "development; platform evidence remains open",
      revision: process.env.TOJI_REVISION ?? "uncommitted",
      lockSha256: hash(join(work, "package.lock")),
      sourceSha256: Object.fromEntries(sources.map((path) => [path, hash(path)])),
    })
    writeFileSync(join(destination, "provenance.json"), JSON.stringify(info, null, 2) + "\n")
  })
  return output
}

if (import.meta.main) console.log(publish(...process.argv.slice(2)))
