#!/usr/bin/env node
// Check native and WASM build provenance, install atomically, and archive deterministic release tarballs.
import { execFileSync } from "node:child_process"
import { createHash, randomBytes } from "node:crypto"
import {
  closeSync,
  copyFileSync,
  existsSync,
  fchmodSync,
  fsyncSync,
  globSync,
  lstatSync,
  mkdirSync,
  mkdtempSync,
  openSync,
  readdirSync,
  readFileSync,
  realpathSync,
  renameSync,
  rmSync,
  unlinkSync,
  writeFileSync,
} from "node:fs"
import { basename, dirname, join, relative, resolve, sep } from "node:path"
import { isDeepStrictEqual } from "node:util"
import { gzipSync } from "node:zlib"

const hash = (path) => createHash("sha256").update(readFileSync(path)).digest("hex")
const text = (path) => readFileSync(path, "utf8").trim()
const run = (tool, ...args) => execFileSync(tool, args, { encoding: "utf8" })
const codePointCompare = (a, b) => (a < b ? -1 : a > b ? 1 : 0)

export function install(destination, build) {
  const parent = dirname(destination)
  mkdirSync(parent, { recursive: true })
  const temporary = mkdtempSync(join(parent, `.${basename(destination)}-`))
  const stage = join(temporary, "new")
  const backup = join(temporary, "old")
  let restore = false
  try {
    mkdirSync(stage)
    build(stage, temporary)
    try {
      renameSync(destination, backup)
      restore = true
    } catch (error) {
      if (error.code !== "ENOENT") throw error
    }
    try {
      renameSync(stage, destination)
    } catch (error) {
      if (restore) renameSync(backup, destination)
      restore = false
      throw error
    }
    restore = false
  } finally {
    if (!restore) rmSync(temporary, { recursive: true, force: true })
  }
}

function writeOctal(header, offset, length, value) {
  const encoded = value.toString(8).padStart(length - 1, "0")
  if (encoded.length >= length) throw new Error(`Tar field overflow at offset ${offset}.`)
  header.write(encoded, offset, length - 1, "ascii")
  header[offset + length - 1] = 0
}

function splitTarPath(entryPath) {
  const full = Buffer.from(entryPath, "utf8")
  if (full.length <= 100) return { name: full, prefix: Buffer.alloc(0) }
  for (let i = full.length - 1; i > 0; i--) {
    if (full[i] !== 0x2f) continue
    const prefix = full.subarray(0, i)
    const name = full.subarray(i + 1)
    if (prefix.length <= 155 && name.length <= 100) return { name, prefix }
  }
  throw new Error(`Tar entry path is too long: ${entryPath}`)
}

function tarHeader(entryPath, mode, size, mtime, isDirectory) {
  const header = Buffer.alloc(512, 0)
  const { name, prefix } = splitTarPath(entryPath)
  name.copy(header, 0)
  writeOctal(header, 100, 8, mode & 0o777)
  writeOctal(header, 108, 8, 0)
  writeOctal(header, 116, 8, 0)
  writeOctal(header, 124, 12, size)
  writeOctal(header, 136, 12, mtime)
  header.fill(0x20, 148, 156)
  header[156] = isDirectory ? 0x35 : 0x30
  header.write("ustar\0", 257, 6, "ascii")
  header.write("00", 263, 2, "ascii")
  prefix.copy(header, 345)
  let sum = 0
  for (let i = 0; i < 512; i++) sum += header[i]
  header.write(sum.toString(8).padStart(6, "0"), 148, 6, "ascii")
  header[154] = 0
  header[155] = 0x20
  return header
}

function collectTree(directory) {
  const paths = []
  function visit(current) {
    paths.push(current)
    const stat = lstatSync(current)
    if (!stat.isDirectory()) return
    const children = readdirSync(current).toSorted(codePointCompare)
    for (const child of children) visit(join(current, child))
  }
  visit(directory)
  return paths.toSorted(codePointCompare)
}

function parseEpoch() {
  const raw = process.env.SOURCE_DATE_EPOCH
  if (raw === undefined || raw === "") return 0
  if (!/^\d+$/.test(raw)) throw new Error(`Invalid SOURCE_DATE_EPOCH: ${raw}`)
  const epoch = Number(raw)
  if (!Number.isSafeInteger(epoch) || epoch > 0xffffffff) throw new Error(`SOURCE_DATE_EPOCH out of range: ${raw}`)
  return epoch
}

export function archive(directory, destination, rootName = basename(resolve(directory))) {
  const root = resolve(directory)
  const target = resolve(destination)
  const epoch = parseEpoch()
  const blocks = []
  for (const path of collectTree(root)) {
    const stat = lstatSync(path)
    const rel = path === root ? rootName : join(rootName, relative(root, path))
    const name = sep === "\\" ? rel.split("\\").join("/") : rel
    const mode = stat.mode & 0o777
    if (stat.isDirectory()) {
      blocks.push(tarHeader(name, mode, 0, epoch, true))
    } else if (stat.isFile()) {
      const data = readFileSync(path)
      blocks.push(tarHeader(name, mode, data.length, epoch, false))
      blocks.push(data)
      const remainder = data.length % 512
      if (remainder) blocks.push(Buffer.alloc(512 - remainder, 0))
    } else {
      throw new Error(`Unsupported package member: ${path}`)
    }
  }
  blocks.push(Buffer.alloc(1024, 0))
  const compressed = gzipSync(Buffer.concat(blocks), { level: 9 })
  // Patch RFC 1952 header mtime and Unix OS byte for reproducible output across platforms.
  compressed.writeUInt32LE(epoch >>> 0, 4)
  compressed[9] = 3

  mkdirSync(dirname(target), { recursive: true })
  let tempPath = ""
  let fd = -1
  let created = false
  let installed = false
  try {
    for (let attempt = 0; ; attempt++) {
      tempPath = join(dirname(target), `.${basename(target)}.${randomBytes(6).toString("hex")}.tmp`)
      try {
        fd = openSync(tempPath, "wx", 0o644)
        created = true
        break
      } catch (error) {
        if (error.code !== "EEXIST" || attempt >= 16) throw error
      }
    }
    writeFileSync(fd, compressed)
    fchmodSync(fd, 0o644)
    fsyncSync(fd)
    closeSync(fd)
    fd = -1
    renameSync(tempPath, target)
    installed = true
  } finally {
    if (fd >= 0) closeSync(fd)
    if (created && !installed) unlinkSync(tempPath)
  }
  return target
}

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
  if (!compiler.length || !compiler[0]) throw new Error("Native packaging requires the C++ compiler command.")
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
  if (native && (!cxx.length || !cxx[0])) throw new Error("Native packaging requires the C++ compiler command.")
  const build = resolve(directory)
  const work = join(dirname(build), "workspace")
  const blood = realpathSync(compiler)
  const bloodVersion = execFileSync(blood, ["--version"], { cwd: work, encoding: "utf8" }).trim().split(/\s+/)[1]
  if (!bloodVersion) throw new Error("Cannot determine Blood toolchain version.")
  const version = text("VERSION")
  const output = resolve(".local/var/package", native ? "toji-linux-x86_64" : "wasm")
  const tarball = `${output}.tar.gz`
  const stagedTarball = native
    ? join(dirname(tarball), `.${basename(tarball)}.${randomBytes(6).toString("hex")}.stage`)
    : ""
  try {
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
      for (const [name, source] of Object.entries(notices)) {
        if (!existsSync(source)) throw new Error(`Required license notice is missing: ${source}`)
        copyFileSync(source, join(destination, "notices", name))
      }
      const sources = [
        "Makefile",
        "VERSION",
        "lib/package.mjs",
        "lib/workspace.sh",
        ...globSync("lib/{engine,imprint,session}/**/*.blood").toSorted(codePointCompare),
      ]
      if (native)
        sources.push(
          ...globSync("cli/**/*.{blood,cpp}").toSorted(codePointCompare),
          ...globSync("lib/{native,svg}/**/*.{cpp,hh}").toSorted(codePointCompare),
        )
      else sources.push("lib/wasm/processor.mjs")
      Object.assign(info, {
        version,
        license: "GPL-3.0-only",
        status: "development; platform evidence remains open",
        revision: process.env.TOJI_REVISION ?? "uncommitted",
        lockSha256: hash(join(work, "package.lock")),
        sourceSha256: Object.fromEntries(sources.map((path) => [path, hash(path)])),
      })
      writeFileSync(join(destination, "provenance.json"), JSON.stringify(info, null, 2) + "\n")
      if (native) archive(destination, stagedTarball, basename(output))
    })
  } catch (error) {
    if (stagedTarball) rmSync(stagedTarball, { force: true })
    throw error
  }
  if (!native) return output
  renameSync(stagedTarball, tarball)
  return tarball
}

if (import.meta.main) console.log(publish(...process.argv.slice(2)))
