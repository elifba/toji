// Stage generated files beside their destination and restore the old directory if installation fails.
import { mkdirSync, mkdtempSync, renameSync, rmSync } from "node:fs"
import { basename, dirname, join } from "node:path"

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
