// Check the dependency install and its symlink without using the network.

import assert from "node:assert/strict"
import { execFileSync } from "node:child_process"
import {
  copyFileSync,
  existsSync,
  lstatSync,
  mkdirSync,
  mkdtempSync,
  readFileSync,
  realpathSync,
  renameSync,
  rmSync,
  writeFileSync,
} from "node:fs"
import { join, resolve } from "node:path"
import test from "node:test"

test("Web setup restores resolvable packages and keeps the lockfile intact", (t) => {
  const project = resolve(import.meta.dirname, "../../..")
  const temporary = join(project, ".local/tmp/web")
  mkdirSync(temporary, { recursive: true })
  const root = mkdtempSync(join(temporary, "project with spaces-"))
  t.after(() => rmSync(root, { recursive: true, force: true }))
  const web = join(root, "web")
  const fixture = join(root, "fixture")
  const install = join(root, ".local/var/js")
  const modules = join(web, "node_modules")
  const installed = join(install, "node_modules")
  const stale = join(installed, "obsolete.txt")
  const env = { ...process.env, npm_config_offline: "true", npm_config_cache: join(root, "cache") }
  for (const dir of [modules, fixture, install]) mkdirSync(dir, { recursive: true })
  copyFileSync(join(project, "Makefile"), join(root, "Makefile"))
  writeFileSync(join(fixture, "package.json"), JSON.stringify({ name: "fixture", version: "1.0.0" }))
  writeFileSync(join(install, "package.json"), JSON.stringify({ private: true }))
  // npm resolves the fixture relative to the install directory.
  execFileSync("npm", ["install", "--package-lock-only", fixture], { cwd: install, env })
  for (const file of ["package.json", "package-lock.json"]) renameSync(join(install, file), join(web, file))
  const lock = join(web, "package-lock.json")
  const original = readFileSync(lock)
  for (const state of ["initial", "stale", "missing"]) {
    if (state === "stale") writeFileSync(stale, "Stale dependency output")
    if (state === "missing") rmSync(install, { recursive: true })
    execFileSync("make", ["setup-web"], { cwd: root, env })
    assert.ok(lstatSync(modules).isSymbolicLink())
    assert.equal(realpathSync(modules), realpathSync(installed))
    assert.deepEqual(readFileSync(lock), original)
    assert.ok(!existsSync(stale))
    const probe = "import pkg from 'fixture/package.json' with { type: 'json' }\nconsole.log(pkg.version)"
    assert.equal(
      execFileSync(process.execPath, ["--input-type=module", "-e", probe], { cwd: web, encoding: "utf8" }).trim(),
      "1.0.0",
    )
  }
})
