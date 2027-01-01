<!-- Assigns logical Input IDs and saves portable Recipe JSON independently of PDF handoff. -->

<script lang="ts">
  import { onDestroy, tick } from "svelte"
  import { recipe, identities, encodeRecipe } from "../model/recipe.ts"
  import type { Recipe } from "../model/recipe.ts"
  import { downloadInputs, downloadName, filename as normalizeFilename, stripPdfExtension } from "../model/workspace.ts"
  import type { Input, Source } from "../model/workspace.ts"
  import type { Output } from "../state/output.svelte.ts"
  import Dialog from "../ui/Dialog.svelte"
  import Icon from "../ui/Icon.svelte"
  import { cover } from "../runtime/pdf.ts"
  import { Download } from "../dom/download.ts"
  import Feedback from "../ui/Feedback.svelte"
  let { output, sources, info }: { output: Output; sources: readonly Source[]; info: (text: string) => void } = $props()
  const key = $props.id()
  let panel = $state<HTMLDialogElement>()
  let opened = $state(false)
  let captured = $state.raw<Recipe>()
  let inputs = $state.raw<Pick<Input, "id" | "name" | "title" | "description">[]>([])
  let ids = $state<Record<string, string>>({})
  let editing = $state<{ id: string; before: string }>()
  let filename = ""
  let failure = $state("")
  let preparing = $state(false)
  let revision = 0
  const download = new Download()
  const errors = $derived(identities(ids))
  export async function show() {
    const generation = ++revision
    failure = ""
    editing = undefined
    captured = undefined
    preparing = true
    opened = true
    panel?.showModal()
    try {
      const contributors = downloadInputs(output.parts, sources)
      for (const input of contributors) {
        input.cover ??= await cover(input.pdf, input.coverPage).catch(() => undefined)
        if (generation !== revision || !panel?.open) return
      }
      captured = recipe(output.parts, sources, output.metadata)
      inputs = contributors.map(({ id, name, title, description }) => ({ id, name, title, description }))
      ids = Object.fromEntries(inputs.map((input) => [input.id, ids[input.id] ?? stripPdfExtension(input.name)]))
      filename = normalizeFilename(stripPdfExtension(output.filename || downloadName(output.parts, sources)), ".json")
    } catch (reason) {
      if (generation === revision && panel?.open) {
        captured = undefined
        failure = reason instanceof Error ? reason.message : "Could not prepare the recipe."
      }
    } finally {
      if (generation === revision) preparing = false
    }
  }
  function finish(restore = false, focus = false) {
    if (!editing) return
    const { id, before } = editing
    ids[id] = restore ? before : stripPdfExtension(ids[id].trim())
    editing = undefined
    if (focus)
      void tick().then(() =>
        panel?.querySelector<HTMLButtonElement>(`[data-input="${CSS.escape(id)}"]`)?.focus({ preventScroll: true }),
      )
  }
  function save(event: SubmitEvent) {
    event.preventDefault()
    if (!captured || Object.keys(errors).length) return
    try {
      const bytes = encodeRecipe(captured, inputs, ids)
      download.save(new Blob([bytes], { type: "application/json" }), filename)
      panel?.close()
      info(`Exported recipe · ${filename}.`)
    } catch (reason) {
      failure = reason instanceof Error ? reason.message : "Could not export the recipe."
    }
  }
  onDestroy(() => {
    revision++
    download.dispose()
  })
</script>

<Dialog
  bind:dialog={panel}
  class="recipe-panel"
  title="Export recipe"
  closeLabel="Close recipe"
  closeTitle="Close"
  formSubmit={save}
  onclose={() => {
    opened = false
    if (editing) finish(true)
    const invalid = identities(ids)
    if (Object.keys(invalid).length) {
      const next = { ...ids }
      for (const id of Object.keys(invalid)) delete next[id]
      ids = next
    }
  }}
>
  <Feedback header active={opened && preparing} kind="progress" text="Preparing Input covers…">
    {#snippet actions()}
      <button
        type="button"
        class="icon-button"
        aria-label="Cancel recipe preparation"
        title="Cancel"
        onclick={() => panel?.close()}
      >
        <Icon name="close" />
      </button>
    {/snippet}
  </Feedback>
  {#if captured}
    {#if Object.keys(captured.inputs).length}
      <!-- Keyboard focus makes horizontally scrolled columns reachable. -->
      <!-- svelte-ignore a11y_no_noninteractive_tabindex -->
      <div class="recipe-table" role="region" aria-label="Recipe Input names and titles" tabindex="0">
        <table class="recipe-inputs" aria-label="Recipe Inputs">
          <colgroup>
            <col />
            <col />
            <col />
            <col />
          </colgroup>
          <thead>
            <tr>
              <th scope="col">Name</th>
              <th scope="col">Index</th>
              <th scope="col">Path</th>
              <th scope="col">Title</th>
            </tr>
          </thead>
          <tbody>
            {#each inputs as input, index (input.id)}
              {@const path = `${stripPdfExtension((ids[input.id] ?? "").trim())}.pdf`}
              <tr>
                <td>
                  {#if editing?.id === input.id}
                    <input
                      aria-label={`Name ${index + 1}`}
                      type="text"
                      bind:value={ids[input.id]}
                      spellcheck={false}
                      autocomplete="off"
                      aria-invalid={!!errors[input.id]}
                      aria-describedby={errors[input.id] ? `${key}-error-${index}` : undefined}
                      {@attach (element) => element.focus({ preventScroll: true })}
                      onblur={() => finish()}
                      onkeydown={(event) => {
                        if (event.key !== "Enter" && event.key !== "Escape") return
                        event.preventDefault()
                        event.stopPropagation()
                        finish(event.key === "Escape", true)
                      }}
                    />
                  {:else}
                    <button
                      type="button"
                      class="recipe-name"
                      data-input={input.id}
                      aria-label={`Edit Name ${index + 1}`}
                      title={`Edit Name · ${input.name}`}
                      onclick={() => (editing = { id: input.id, before: ids[input.id] })}
                    >
                      {ids[input.id] || "Set name"}
                    </button>
                  {/if}
                  <Feedback
                    header
                    active={opened}
                    kind="error"
                    id={`${key}-error-${index}`}
                    text={errors[input.id]}
                    summary="Check Input names."
                  />
                </td>
                <td class="recipe-index">{index + 1}</td>
                <td class="recipe-path" title={path}>{path}</td>
                <td class="recipe-title" title={input.title || input.name}>{input.title || input.name}</td>
              </tr>
            {/each}
          </tbody>
        </table>
      </div>
    {:else}
      <p class="control-description">This recipe uses only blank pages and needs no Inputs.</p>
    {/if}
  {/if}
  <Feedback header active={opened} kind="error" text={failure} summary="Recipe export failed." />
  <div class="recipe-actions">
    <button type="button" onclick={() => panel?.close()}>Cancel</button>
    <button type="submit" class="primary" disabled={!captured || Object.keys(errors).length > 0}>Export</button>
  </div>
</Dialog>
