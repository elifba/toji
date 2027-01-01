<!-- Coordinates Help dialog, shortcut reference, onboarding welcome, tour, and installation. -->

<script lang="ts">
  import { tick } from "svelte"
  import { moveTab } from "@elifba/alef/ui"
  import { MediaQuery } from "svelte/reactivity"
  import Icon from "../ui/Icon.svelte"
  import Dialog from "../ui/Dialog.svelte"
  import Install from "./Install.svelte"
  import Feedback from "../ui/Feedback.svelte"
  import Tour from "./Tour.svelte"
  import type { TourStep } from "../state/pane.svelte.ts"
  import Shortcuts from "./Shortcuts.svelte"
  import type { HelpModes, Topic } from "./Shortcuts.svelte"
  import Welcome from "./Welcome.svelte"
  import { shortcut, shortcutContext } from "../dom/keyboard.ts"

  let {
    hasInput,
    hasOutput,
    styleable,
    hasProfiles,
    views,
    onboarding = true,
    change,
    hint,
  }: {
    hasInput: boolean
    hasOutput: boolean
    styleable: boolean
    hasProfiles: boolean
    views: () => { input: "grid" | "list" | "page" | "style"; output: "grid" | "list" | "page" }
    onboarding?: boolean
    change: (step?: TourStep) => void
    hint: (show: boolean) => void
  } = $props()

  const id = $props.id()
  const fine = new MediaQuery("(any-pointer: fine)")
  const coarse = new MediaQuery("(any-pointer: coarse)")
  const workspace = $derived(hasInput || hasOutput)
  const topics = $derived<Topic[]>([
    ...(workspace && fine.current ? (["keyboard", "mouse"] as const) : []),
    ...(workspace && coarse.current ? (["touch"] as const) : []),
  ])
  const labels = { keyboard: "Keyboard", mouse: "Mouse", touch: "Touch" }
  let installation: ReturnType<typeof Install>
  let help = $state<HTMLDialogElement>()
  let modes = $state<HelpModes>({ Input: "grid", Output: "grid" })
  const contexts = $derived([
    ...(hasInput
      ? (["grid", "list", "page", ...(styleable ? ["style" as const] : [])] as const).map((mode) => ({
          pane: "Input" as const,
          mode,
        }))
      : []),
    ...(["grid", "list", "page"] as const).map((mode) => ({ pane: "Output" as const, mode })),
  ])
  let topic = $state<Topic>("keyboard")
  let tour: ReturnType<typeof Tour>
  let welcome: ReturnType<typeof Welcome>
  let touring = $state(false)
  let helpButton: HTMLButtonElement

  async function start() {
    welcome.stopHint()
    welcome.close()
    help?.close()
    await tick()
    tour.start()
  }

  function restoreTourFocus() {
    const destination = helpButton.checkVisibility()
      ? helpButton
      : document.querySelector<HTMLButtonElement>(".settings-button, .theme")
    destination?.focus()
  }

  export function showInstallation() {
    if (touring) tour.close()
    installation.open()
  }

  function showHelp() {
    welcome.stopHint()
    if (touring) tour.close()
    const current = views()
    modes = { Input: current.input, Output: current.output }
    topic = topics[0] ?? "keyboard"
    help?.showModal()
    const first = document.getElementById(`${id}-help-${topic}`)
    if (first) first.focus()
    else help?.querySelector<HTMLButtonElement>('[aria-label="Close help"]')?.focus()
  }

  $effect(() => {
    if (topics.length && !topics.includes(topic)) topic = topics[0]!
  })
</script>

<svelte:window
  onkeydown={(event) => {
    if (shortcut(event, shortcutContext(event), "help") !== "help") return
    event.preventDefault()
    showHelp()
  }}
/>

<button
  type="button"
  bind:this={helpButton}
  class="icon-button help-button"
  aria-label="Help"
  title="Help (?)"
  aria-keyshortcuts="?"
  aria-haspopup="dialog"
  onclick={showHelp}
>
  <Icon name="help" />
</button>

<Install bind:this={installation} />
<Dialog bind:dialog={help} class="help-dialog" title="Help" closeLabel="Close help" labelledBy={false}>
  <Feedback kind="notice" class="help-screencasts">
    <p>
      <a href={`${import.meta.env.BASE_URL}help/`}>Watch the screencasts</a> for a quick introduction to the app.
      {#if !workspace}<span class="help-opening">Open a PDF to see its keyboard, mouse, and touch controls.</span>{/if}
    </p>
  </Feedback>
  {#if workspace}
    <div class="help-navigation">
      <div class="tabs" role="tablist" aria-label="Help topics">
        {#each topics as name (name)}
          <button
            type="button"
            id={`${id}-help-${name}`}
            role="tab"
            aria-selected={topic === name}
            aria-controls={`${id}-help-${name}-panel`}
            tabindex={topic === name ? 0 : -1}
            onkeydown={moveTab}
            onclick={() => (topic = name)}
          >
            {labels[name]}
          </button>
        {/each}
      </div>
      <button type="button" class="primary" onclick={start}>Start Tour</button>
    </div>
    <Shortcuts {id} {topics} {topic} {contexts} {hasInput} {hasOutput} bind:modes />
  {/if}
</Dialog>

<Welcome
  bind:this={welcome}
  {id}
  guidance={onboarding}
  {hasInput}
  {hasOutput}
  {touring}
  helpOpen={() => !!help?.open}
  onStartTour={start}
  {hint}
/>

<Tour
  bind:this={tour}
  bind:active={touring}
  {hasInput}
  {hasOutput}
  {styleable}
  {hasProfiles}
  {change}
  restore={restoreTourFocus}
  ended={() => void welcome.suggest()}
/>
