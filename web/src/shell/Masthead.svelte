<!-- Renders the application masthead, status header, help/settings controls, and demo progress banner. -->

<script lang="ts">
  import { onDestroy } from "svelte"
  import type { Source } from "../model/workspace.ts"
  import type { Magnification } from "../dom/viewport.ts"
  import type { TourStep } from "../state/pane.svelte.ts"
  import Feedback from "../ui/Feedback.svelte"
  import Guidance from "../ui/Guidance.svelte"
  import Status from "./Status.svelte"
  import Help from "../help/Help.svelte"
  import Icon from "../ui/Icon.svelte"
  import { installationHelp } from "../help/Install.svelte"
  import Logo from "../ui/Logo.svelte"
  import Scroll from "../ui/Scroll.svelte"
  import Settings from "./Settings.svelte"
  import { Theme } from "@elifba/alef/ui"

  let {
    header = $bindable(),
    headerActive = $bindable(false),
    notice = $bindable(""),
    failure = $bindable(""),
    magnification = $bindable(16),
    logoReplay = $bindable(0),
    loading,
    openingStatus,
    openingSummary,
    offlineStatus,
    exportStatus,
    processingSource,
    failedSources,
    downloadError,
    demoLoading,
    landing,
    installationTip = $bindable(false),
    unsaved,
    hasInput,
    hasOutput,
    workspace,
    styleable,
    hasProfiles,
    onboarding,
    views,
    cancelOpen,
    cancelExport,
    cancelStyle,
    retry,
    home,
    showExamples,
    onInstallationTipSeen,
    onTourChange,
    onHint,
  }: {
    header?: ReturnType<typeof Status>
    headerActive?: boolean
    notice?: string
    failure?: string | string[]
    magnification?: Magnification
    logoReplay?: number
    loading: boolean
    openingStatus: string
    openingSummary?: string
    offlineStatus: string
    exportStatus: string
    processingSource?: Source
    failedSources: readonly Source[]
    downloadError?: string
    demoLoading: boolean
    landing: boolean
    installationTip?: boolean
    unsaved: boolean
    hasInput: boolean
    hasOutput: boolean
    workspace: boolean
    styleable: boolean
    hasProfiles: boolean
    onboarding: boolean
    views: () => { input: "grid" | "list" | "page" | "style"; output: "grid" | "list" | "page" }
    cancelOpen: () => void
    cancelExport: () => void
    cancelStyle: () => void
    retry: (id: string) => void
    home: () => Promise<void>
    showExamples: () => void
    onInstallationTipSeen: () => void
    onTourChange: (step?: TourStep) => void
    onHint: (show: boolean) => void
  } = $props()

  let help = $state<ReturnType<typeof Help>>()
  let logoClicks = 0
  let logoTimer: ReturnType<typeof setTimeout> | undefined
  const installationDetails = $derived(landing && installationTip ? installationHelp().join("\n\n") : "")

  function closeInstallationTip() {
    installationTip = false
    const active = document.activeElement
    if (active === document.body || active?.closest(".installation-tip")) {
      document.querySelector<HTMLButtonElement>(".settings-button")?.focus({ preventScroll: true })
    }
  }

  function logo(event: MouseEvent) {
    if (event.button || event.ctrlKey || event.metaKey || event.shiftKey || event.altKey) return
    event.preventDefault()
    clearTimeout(logoTimer)
    logoClicks++
    logoTimer = setTimeout(() => {
      const clicks = logoClicks
      logoClicks = 0
      if (clicks >= 3) {
        showExamples()
        return
      }
      if (clicks === 2 || landing) {
        logoReplay++
        return
      }
      if (unsaved && !confirm("Return home? Input style changes and Output choices have not been downloaded.")) return
      void home()
    }, 400)
  }

  onDestroy(() => {
    clearTimeout(logoTimer)
  })
</script>

<header class="masthead">
  <div class="header-inner" data-feedback={headerActive || undefined}>
    <a
      class="brand"
      href={import.meta.env.BASE_URL}
      aria-label="Toji home"
      title="Home"
      data-replay={logoReplay > 0 || undefined}
      onclick={logo}
    >
      {#key logoReplay}<Logo />{/key}
    </a>
    <Status
      bind:this={header}
      bind:active={headerActive}
      bind:notice
      bind:failure
      {loading}
      {openingStatus}
      {openingSummary}
      {offlineStatus}
      {exportStatus}
      {processingSource}
      {failedSources}
      {downloadError}
      {cancelOpen}
      {cancelExport}
      {cancelStyle}
      {retry}
    />
    {#if landing && installationTip}
      <div class="installation-tip">
        <Guidance
          title="Install Toji"
          label="Install Toji"
          tooltip="Installation tip"
          details={installationDetails}
          showIcon
          onToggle={(open) => (open ? onInstallationTipSeen() : closeInstallationTip())}
        />
        <button
          type="button"
          class="icon-button"
          aria-label="Dismiss installation tip"
          title="Dismiss"
          onclick={() => {
            onInstallationTipSeen()
            closeInstallationTip()
          }}
        >
          <Icon name="close" />
        </button>
      </div>
    {/if}
    <div class="header-actions">
      <span class="header-note" title="Processed on your device. No uploads."><Icon name="lock" />On your device</span>
      <Help
        bind:this={help}
        {hasInput}
        {hasOutput}
        {styleable}
        {hasProfiles}
        {views}
        {onboarding}
        change={onTourChange}
        hint={onHint}
      /><Settings bind:magnification {workspace} {hasInput} install={() => help?.showInstallation()} /><Theme
        storageKey="toji:theme"
      />
    </div>
  </div>
</header>
<Scroll />
<Feedback header kind="progress" active={demoLoading && landing} text="Loading demo…">
  {#snippet actions()}
    <button type="button" class="icon-button" aria-label="Cancel demo" title="Cancel" onclick={cancelOpen}>
      <Icon name="close" />
    </button>
  {/snippet}
</Feedback>
