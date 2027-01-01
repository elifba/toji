// Check provenance, atomic installation, and deterministic tar.gz archiving without building the processor.
import assert from "node:assert/strict"
import { spawnSync } from "node:child_process"
import { createHash } from "node:crypto"
import {
  chmodSync,
  mkdirSync,
  mkdtempSync,
  readFileSync,
  readdirSync,
  rmSync,
  statSync,
  symlinkSync,
  writeFileSync,
} from "node:fs"
import { join } from "node:path"
import { test } from "node:test"
import { gunzipSync } from "node:zlib"
import { archive, install, wasmFiles } from "../lib/package.mjs"

function parseTarEntries(tarBuffer) {
  const entries = new Map()
  let offset = 0
  while (offset + 512 <= tarBuffer.length) {
    const header = tarBuffer.subarray(offset, offset + 512)
    if (header.every((byte) => byte === 0)) break
    const name = header.subarray(0, 100).toString("utf8").replace(/\0.*$/, "")
    const prefix = header.subarray(345, 500).toString("utf8").replace(/\0.*$/, "")
    const fullName = prefix ? `${prefix}/${name}` : name
    const magic = header.subarray(257, 263).toString("ascii")
    const version = header.subarray(263, 265).toString("ascii")
    const recordedSum = Number.parseInt(header.subarray(148, 156).toString("ascii").replace(/\0.*$/, "").trim(), 8)
    let computedSum = 0
    for (let i = 0; i < 512; i++) computedSum += i >= 148 && i < 156 ? 0x20 : header[i]
    assert.equal(magic, "ustar\0", `Expected ustar magic for ${fullName}`)
    assert.equal(version, "00", `Expected ustar version for ${fullName}`)
    assert.equal(recordedSum, computedSum, `Checksum mismatch for ${fullName}`)
    const mode = Number.parseInt(header.subarray(100, 108).toString("ascii").replace(/\0.*$/, "").trim(), 8)
    const size = Number.parseInt(header.subarray(124, 136).toString("ascii").replace(/\0.*$/, "").trim(), 8)
    const mtime = Number.parseInt(header.subarray(136, 148).toString("ascii").replace(/\0.*$/, "").trim(), 8)
    const type = String.fromCharCode(header[156])
    offset += 512
    const data = type === "5" ? undefined : tarBuffer.subarray(offset, offset + size)
    entries.set(fullName, { mode, size, mtime, type, data })
    offset += Math.ceil(size / 512) * 512
  }
  return entries
}

test("WASM installation requires matching build provenance and preserves the last good package", (t) => {
  mkdirSync(".local/tmp/test", { recursive: true })
  const root = mkdtempSync(".local/tmp/test/package-")
  t.after(() => rmSync(root, { recursive: true, force: true }))
  const destination = join(root, "wasm")
  const publish = () => install(destination, (stage) => wasmFiles(root, stage, "1.0.0"))
  const files = {}
  for (const [name, data] of Object.entries({ "processor.mjs": "WASM loader", "processor.wasm": "\0asm" })) {
    writeFileSync(join(root, name), data)
    files[name] = createHash("sha256").update(data).digest("hex")
  }
  assert.throws(publish, /provenance is missing/)
  const record = (blood) => writeFileSync(join(root, "processor-provenance.json"), JSON.stringify({ blood, files }))
  record("2.0.0")
  assert.throws(publish, /different Blood version/)
  record("1.0.0")
  mkdirSync(destination)
  writeFileSync(join(destination, "obsolete.txt"), "Old package")
  publish()
  assert.deepEqual(readdirSync(destination).toSorted(), Object.keys(files))
  writeFileSync(join(root, "processor.wasm"), "Different WASM module")
  assert.throws(publish, /files differ from their build provenance/)
  assert.equal(readFileSync(join(destination, "processor.wasm"), "utf8"), "\0asm")
  assert.deepEqual(readdirSync(destination).toSorted(), Object.keys(files))
})

test("archive preserves binary content, names, and safe modes while stripping setgid bits", (t) => {
  mkdirSync(".local/tmp/test", { recursive: true })
  const temporary = mkdtempSync(".local/tmp/test/archive-")
  t.after(() => rmSync(temporary, { recursive: true, force: true }))
  const directory = join(temporary, "toji-linux-x86_64")
  mkdirSync(join(directory, "notices"), { recursive: true })
  const binary = Buffer.from([0x7f, 0x45, 0x4c, 0x46, 0x00, 0xff])
  writeFileSync(join(directory, "toji"), binary)
  chmodSync(join(directory, "toji"), 0o755)
  chmodSync(join(directory, "notices"), 0o2755)
  writeFileSync(join(directory, "notices", "license with spaces.txt"), "License.\n")
  const target = join(temporary, "toji.tar.gz")
  archive(directory, target)
  const gzipped = readFileSync(target)
  const entries = parseTarEntries(gunzipSync(gzipped))
  assert.deepEqual([...entries.keys()].toSorted(), [
    "toji-linux-x86_64",
    "toji-linux-x86_64/notices",
    "toji-linux-x86_64/notices/license with spaces.txt",
    "toji-linux-x86_64/toji",
  ])
  assert.equal(entries.get("toji-linux-x86_64/toji").mode, 0o755)
  assert.deepEqual(entries.get("toji-linux-x86_64/toji").data, binary)
  assert.equal(entries.get("toji-linux-x86_64/notices").mode, 0o755)
  assert.equal(entries.get("toji-linux-x86_64/notices/license with spaces.txt").data.toString("utf8"), "License.\n")
  const staged = join(temporary, "new")
  mkdirSync(staged)
  writeFileSync(join(staged, "toji"), binary)
  chmodSync(join(staged, "toji"), 0o755)
  const renamed = join(temporary, "renamed.tar.gz")
  archive(staged, renamed, "toji-linux-x86_64")
  const renamedEntries = parseTarEntries(gunzipSync(readFileSync(renamed)))
  assert.deepEqual([...renamedEntries.keys()].toSorted(), ["toji-linux-x86_64", "toji-linux-x86_64/toji"])
  assert.deepEqual(renamedEntries.get("toji-linux-x86_64/toji").data, binary)
  assert.equal(statSync(target).mode & 0o777, 0o644)
})

test("archive is deterministic and preserves the existing destination on failure", (t) => {
  mkdirSync(".local/tmp/test", { recursive: true })
  const temporary = mkdtempSync(".local/tmp/test/archive-atomic-")
  t.after(() => rmSync(temporary, { recursive: true, force: true }))
  const directory = join(temporary, "toji-linux-x86_64")
  mkdirSync(join(directory, "notices"), { recursive: true })
  writeFileSync(join(directory, "b.txt"), "second\n")
  writeFileSync(join(directory, "a.txt"), "first\n")
  const first = join(temporary, "first.tar.gz")
  const second = join(temporary, "second.tar.gz")
  archive(directory, first)
  archive(directory, second)
  const original = readFileSync(first)
  assert.deepEqual(original, readFileSync(second))
  const expectedEpoch = process.env.SOURCE_DATE_EPOCH ? Number(process.env.SOURCE_DATE_EPOCH) : 0
  assert.equal(original.readUInt32LE(4), expectedEpoch >>> 0)
  assert.equal(original[9], 3)
  for (const entry of parseTarEntries(gunzipSync(original)).values()) assert.equal(entry.mtime, expectedEpoch)
  symlinkSync("a.txt", join(directory, "unsupported"))
  assert.throws(() => archive(directory, first), /Unsupported package member/)
  assert.deepEqual(readFileSync(first), original)
  assert.deepEqual(
    readdirSync(temporary).filter((name) => name.startsWith(".first.tar.gz.")),
    [],
  )
})

test("archive splits long paths across prefix/name, rejects epochs above u32, and readable by tar", (t) => {
  mkdirSync(".local/tmp/test", { recursive: true })
  const temporary = mkdtempSync(".local/tmp/test/archive-long-")
  t.after(() => rmSync(temporary, { recursive: true, force: true }))
  const directory = join(temporary, "toji-linux-x86_64")
  const nested = join(directory, "a".repeat(50), "b".repeat(50))
  mkdirSync(nested, { recursive: true })
  const longFile = join(nested, "entry-with-a-very-long-name.txt")
  writeFileSync(longFile, "long path content\n")
  const target = join(temporary, "long.tar.gz")
  const savedEpoch = process.env.SOURCE_DATE_EPOCH
  try {
    process.env.SOURCE_DATE_EPOCH = String(0xffffffff + 1)
    assert.throws(() => archive(directory, target), /SOURCE_DATE_EPOCH out of range/)
    process.env.SOURCE_DATE_EPOCH = "1700000000"
    archive(directory, target)
  } finally {
    if (savedEpoch === undefined) delete process.env.SOURCE_DATE_EPOCH
    else process.env.SOURCE_DATE_EPOCH = savedEpoch
  }
  const entries = parseTarEntries(gunzipSync(readFileSync(target)))
  const expectedPath = `toji-linux-x86_64/${"a".repeat(50)}/${"b".repeat(50)}/entry-with-a-very-long-name.txt`
  assert.ok(expectedPath.length > 100)
  assert.equal(entries.get(expectedPath)?.data?.toString("utf8"), "long path content\n")
  assert.equal(entries.get(expectedPath)?.mtime, 1700000000)
  const listed = spawnSync("tar", ["-tzf", target], { encoding: "utf8" })
  if (!listed.error) {
    assert.equal(listed.status, 0, listed.stderr)
    assert.ok(listed.stdout.split("\n").includes(expectedPath))
  }
})
