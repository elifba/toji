<!-- Offers local PDF and Recipe opening, screencast guidance, and the landing logo animation. -->

<script lang="ts">
  import Icon from "../ui/Icon.svelte"
  import { Hero } from "@elifba/alef/ui"
  import Logo from "../ui/Logo.svelte"
  let {
    loading,
    updating,
    replay,
    open,
    recipe,
  }: {
    loading: boolean
    updating: boolean
    replay: number
    open: (list: FileList | File[]) => Promise<void>
    recipe: (file: File) => void
  } = $props()
  let dragging = $state(false)
  let dragDepth = 0
</script>

<svelte:window
  ondragend={() => {
    dragDepth = 0
    dragging = false
  }}
/>

<Hero
  product="Toji"
  summary="Select and repeat PDF pages. Style prepared PDFs for your printer."
  {replay}
  class="drop-zone"
  aria-label="Open a local PDF"
  ondragenter={(event) => {
    if (!event.dataTransfer?.types.includes("Files") || loading || updating) return
    dragDepth++
    dragging = true
  }}
  ondragover={(event) => {
    event.preventDefault()
    if (event.dataTransfer)
      event.dataTransfer.dropEffect =
        event.dataTransfer.types.includes("Files") && !loading && !updating ? "copy" : "none"
  }}
  ondragleave={() => {
    dragDepth = Math.max(0, dragDepth - 1)
    dragging = dragDepth > 0
  }}
  ondrop={(event) => {
    event.preventDefault()
    dragDepth = 0
    dragging = false
    if (event.dataTransfer?.files && !loading && !updating) void open(event.dataTransfer.files)
  }}
>
  {#snippet headline()}
    Select pages and style
    <a href="https://github.com/elifba/toji/blob/HEAD/doc/spec/pdf.md#prepared-pdfs" title="About prepared PDFs">
      prepared
    </a>
    PDFs.
  {/snippet}
  {#snippet actions()}
    <label class="file-picker primary">
      <Icon name="pdf" /><span>PDF</span><input
        type="file"
        accept="application/pdf,.pdf"
        aria-label="Open PDF"
        disabled={loading || updating}
        onchange={(event) => {
          if (event.currentTarget.files) void open(event.currentTarget.files)
          event.currentTarget.value = ""
        }}
      />
    </label>
    <span class="landing-or">or</span>
    <label class="landing-recipe" title="Open a saved recipe">
      <Icon name="json" /><span>Recipe</span><input
        type="file"
        accept="application/json,.json"
        aria-label="Open recipe"
        disabled={loading || updating}
        onchange={(event) => {
          const file = event.currentTarget.files?.[0]
          if (file) recipe(file)
          event.currentTarget.value = ""
        }}
      />
    </label>
  {/snippet}
  {#snippet artwork()}<Logo />{/snippet}
  <a class="landing-help" href={`${import.meta.env.BASE_URL}help/`}>
    <Icon name="video" /><span>Get started with short screencasts</span>
  </a>
  {#if dragging}
    <div class="drop-prompt" role="status">
      <Icon name="input" />
      <strong>Drop a PDF to open</strong>
      <span>Your files stay on this device.</span>
    </div>
  {/if}
</Hero>
