// Applies style edits, resets, and profile selections with accurate modification tracking.

import type { Source } from "../model/workspace.ts"
import type { Scalar } from "../model/types.ts"
import {
  applyEdits,
  applyProfile,
  editStyle,
  matchingProfile,
  peerProfiles,
  propagate,
  resetStyles,
  sameScalar,
} from "../model/styles.ts"

export function overridesChanged(before: Record<string, Scalar>, after: Record<string, Scalar>): boolean {
  const beforeKeys = Object.keys(before)
  const afterKeys = Object.keys(after)
  if (beforeKeys.length !== afterKeys.length) return true
  return beforeKeys.some((key) => !Object.hasOwn(after, key) || !sameScalar(before[key], after[key]))
}

function applyChoices(
  sources: readonly Source[],
  active: Source,
  nextActive: Source,
  perFileProfiles: boolean,
  text?: string,
  ids: readonly string[] = [],
) {
  let skipped = 0
  const affected: Source[] = []
  const updated = sources.map((target) => {
    if (target.id === nextActive.id) {
      const changed = overridesChanged(active.overrides, nextActive.overrides)
      const next = { ...nextActive, modified: active.modified || changed }
      if (text) affected.push(next)
      return next
    }
    if (perFileProfiles || !ids.length) return target
    const result = propagate(active, nextActive, target, ids)
    skipped += result.skipped
    if (!result.edits.length) return target
    const next = {
      ...target,
      ...applyEdits(target, result.overrides, result.edits),
      modified: target.modified || result.changed,
    }
    affected.push(next)
    return next
  })
  const message = text
    ? `${text}${skipped ? ` Kept ${skipped} incompatible or different parameter${skipped === 1 ? "" : "s"}.` : ""}`
    : undefined
  return { sources: updated, affected, message }
}

export function applyStyleEdit(
  sources: readonly Source[],
  active: Source,
  id: string,
  text: string,
  perFileProfiles: boolean,
) {
  const entry = active.input.description.parameters[id]
  const { state, error } = editStyle(entry, id, text, active)
  const title = entry.parameter.schema.title ?? id
  const result = applyChoices(
    sources,
    active,
    { ...active, ...state },
    perFileProfiles,
    error ? undefined : `Updated ${title}.`,
    error ? [] : [id],
  )
  return { ...result, error: error ? `Invalid value for ${title}. ${error}` : undefined }
}

export function applyStyleReset(
  sources: readonly Source[],
  active: Source,
  id: string | undefined,
  perFileProfiles: boolean,
) {
  const text = id
    ? `Restored ${active.input.description.parameters[id].parameter.schema.title ?? id} to the original style.`
    : "Restored all original styles."
  const ids = id ? [id] : [...new Set([...Object.keys(active.overrides), ...Object.keys(active.drafts)])]
  return applyChoices(sources, active, { ...active, ...resetStyles(active, id) }, perFileProfiles, text, ids)
}

export function applyProfileChoice(
  sources: readonly Source[],
  active: Source,
  setId: string,
  profileId: string,
  perFileProfiles: boolean,
) {
  const set = active.input.description.profileSets?.find((item) => item.id === setId)
  const profile = set?.profiles.find((item) => item.id === profileId)
  if (!set || !profile) return undefined
  const affected: Source[] = []
  const updated = sources.map((source) => {
    if (perFileProfiles && source.id !== active.id) return source
    let next = source
    const matches =
      source.id === active.id ? [{ set, profile }] : peerProfiles(set, profile.name, source.input.description)
    for (const { set: candidate, profile: choice } of matches) {
      const alreadyMatches = matchingProfile(candidate, next.overrides, next.drafts)?.id === choice.id
      if (alreadyMatches && next.profiles?.[candidate.id] === choice.id) continue
      const applied = applyProfile(candidate, choice, next)
      const changed = overridesChanged(next.overrides, applied.overrides)
      next = { ...next, ...applied, modified: next.modified || changed }
    }
    if (next !== source) affected.push(next)
    return next
  })
  return {
    sources: updated,
    affected,
    message: `Applied ${profile.name} profile${affected.length > 1 ? ` to ${affected.length} files` : ""}.`,
  }
}
