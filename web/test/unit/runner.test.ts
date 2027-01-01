// Checks browser mode coverage and rejects empty or invalid selections.

import assert from "node:assert/strict"
import test from "node:test"
import { readdirSync, readFileSync } from "node:fs"
import { matrix, select } from "../run.ts"

test("Browser modes retain critical regressions and reserve calibration matrices for full checks", () => {
  const minimal = select("minimal")
  const standard = select("standard")
  const full = select("full")
  assert.ok(minimal.files.every((file) => standard.files.includes(file)))
  assert.ok(standard.files.every((file) => full.files.includes(file)))
  assert.equal(new Set(full.files).size, full.files.length)
  assert.equal(minimal.files.includes("test/browser/assets.test.js"), false)
  assert.equal(standard.files.includes("test/browser/assets.test.js"), true)
  assert.equal(full.files.includes("test/browser/assets.test.js"), true)
  for (const group of ["alignment", "geometry", "viewport"]) {
    assert.equal(standard.files.includes(`test/browser/${group}.test.js`), false)
    assert.equal(full.files.includes(`test/browser/${group}.test.js`), true)
  }
  const skipped = new RegExp(standard.flags[0].slice("--test-skip-pattern=".length))
  assert.equal(skipped.test("Touch Grid keeps full pages reachable across orientations"), true)
  assert.equal(skipped.test("Grid scroll windows keep 300 pages reachable with stable card geometry"), false)
  assert.equal(skipped.test("Normal card targets stay separate through phone pane and text transitions"), false)
  assert.deepEqual(full.flags, [])
  assert.throws(() => select("unknown"), /Unknown browser mode/)
  assert.throws(() => select("standard", "unknown"), /Unknown browser group/)
  assert.throws(() => select("standard", "viewport"), /No standard browser checks/)
})

test("Focused minimal runs select only matching critical checks and files", () => {
  const selection = select("minimal", undefined, [
    "--test-name-pattern",
    "/^page cancellation/i",
    "--test-reporter=tap",
    "--test-name-pattern=^Grid scroll windows",
  ])
  assert.deepEqual(selection.files, ["test/browser/grid.test.js", "test/browser/page.test.js"])
  const [names, ...forwarded] = selection.flags
  assert.deepEqual(forwarded, ["--test-reporter=tap"])
  const matches = new RegExp(names.slice("--test-name-pattern=".length))
  assert.match("Page cancellation clears a pending pinch before the next render", matches)
  assert.match("Grid scroll windows keep 300 pages reachable with stable card geometry", matches)
  assert.doesNotMatch("Page pinch zoom preserves its anchor and shares the button zoom range", matches)
  assert.throws(
    () => select("minimal", "page", ["--test-name-pattern=^Long Page counters"]),
    /No minimal browser checks/,
  )
})

test("CI assigns every browser file once and installs its browser dependencies", () => {
  const files = readdirSync(new URL("../browser", import.meta.url))
    .filter((file) => file.endsWith(".test.js"))
    .map((file) => "test/browser/" + file)
    .toSorted()
  for (const mode of ["standard", "full"]) {
    const groups = matrix(mode).include
    const selected = groups.flatMap(({ suite }) => select(mode, suite).files).toSorted()
    assert.deepEqual(selected, mode === "full" ? files : select(mode).files, mode)
    assert.equal(new Set(groups.map(({ suite }) => suite)).size, groups.length)
    for (const { suite, webkit, fullChromium, recipeCases } of groups) {
      const source = select(mode, suite)
        .files.map((file) => readFileSync(new URL("../../" + file, import.meta.url), "utf8"))
        .join("\n")
      assert.equal(webkit, /import\s*\{[^}]*\b(?:engines|webkit)\b[^}]*\}/.test(source), suite + " WebKit")
      assert.equal(fullChromium, source.includes('channel: "chromium"'), suite + " native PDF viewer")
      assert.equal(recipeCases, /\?demo=recipe-|checks\/review\.json/.test(source), suite + " Recipe cases")
    }
  }
})
