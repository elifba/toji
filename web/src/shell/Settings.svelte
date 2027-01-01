<!-- Controls lens magnification, opens installation guidance, and shows application details. -->

<script lang="ts">
  import Icon from "../ui/Icon.svelte"
  import Dialog from "../ui/Dialog.svelte"
  import { magnificationLevels } from "../dom/viewport.ts"
  import type { Magnification } from "../dom/viewport.ts"
  let {
    magnification = $bindable(16),
    workspace,
    hasInput,
    install,
  }: {
    magnification?: Magnification
    workspace: boolean
    hasInput: boolean
    install: () => void
  } = $props()
  const key = $props.id()
  const index = $derived(magnificationLevels.indexOf(magnification))
  let settingsDialog = $state<HTMLDialogElement>()
  let pointer = false
</script>

<button
  type="button"
  class="icon-button settings-button"
  aria-label="Settings"
  title="Settings"
  aria-haspopup="dialog"
  onpointerdown={() => (pointer = true)}
  onkeydown={() => (pointer = false)}
  onclick={() => {
    settingsDialog?.showModal()
    if (pointer) settingsDialog?.focus({ preventScroll: true })
    pointer = false
  }}
>
  <Icon name="settings" />
</button>

<Dialog
  bind:dialog={settingsDialog}
  class="settings-drawer"
  title="Settings"
  closeLabel="Close Settings"
  tabindex={-1}
  data-workspace={workspace}
>
  {#if hasInput}
    <fieldset class="magnification">
      <legend>Lens magnification</legend>
      <output aria-label="Lens magnification">{magnification}×</output>
      <button
        type="button"
        class="icon-button"
        aria-label="Decrease lens magnification"
        title="Halve lens magnification"
        disabled={index === 0}
        onclick={() => (magnification = magnificationLevels[index - 1]!)}
      >
        −
      </button>
      <button
        type="button"
        class="icon-button"
        aria-label="Increase lens magnification"
        title="Double lens magnification"
        disabled={index === magnificationLevels.length - 1}
        onclick={() => (magnification = magnificationLevels[index + 1]!)}
      >
        +
      </button>
    </fieldset>
  {/if}
  <button
    type="button"
    class="install-action"
    onclick={() => {
      settingsDialog?.close()
      install()
    }}
  >
    Install application
  </button>
  <section class="about" aria-labelledby={`${key}-about-title`}>
    <div class="dialog-heading">
      <h3 id={`${key}-about-title`}>Toji</h3>
      <a
        class="icon-button"
        href="https://github.com/elifba/toji"
        target="_blank"
        rel="noopener noreferrer"
        aria-label="Toji on GitHub (opens in a new tab)"
        title="Toji on GitHub"
      >
        <Icon name="github" />
      </a>
    </div>
    <dl>
      <div>
        <dt>Version</dt>
        <dd>{import.meta.env.VERSION}</dd>
      </div>
      <div>
        <dt>Build ID</dt>
        <dd>
          <time
            datetime={import.meta.env.BUILD_TIME}
            title={`Build ID: Europe/Istanbul · Built ${import.meta.env.BUILD_TIME} (UTC)${import.meta.env.BUILD_REVISION ? ` · Git ${import.meta.env.BUILD_REVISION}` : ""}`}
          >
            {import.meta.env.BUILD_ID}
          </time>
        </dd>
      </div>
    </dl>
  </section>
</Dialog>
