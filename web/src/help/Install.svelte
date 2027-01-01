<!-- Shows installation help from Settings and handles browser installation prompts. -->

<script module lang="ts">
  import { isAppleTouch, navigatorStandalone } from "../dom/platform.ts"

  function isMacSafari(): boolean {
    return (
      !isAppleTouch() &&
      /Macintosh/.test(navigator.userAgent) &&
      Number(navigator.userAgent.match(/Version\/(\d+).*Safari/)?.[1]) >= 17
    )
  }

  export function installationHelp({
    ios = isAppleTouch(),
    safari = isMacSafari(),
    standalone = false,
    prompt = false,
  }: {
    ios?: boolean
    safari?: boolean
    standalone?: boolean
    prompt?: boolean
  } = {}): string[] {
    if (standalone) return ["Toji is running in its own app window."]
    const paragraphs = [
      "Open Toji in its own window, with more room for your pages. You can also keep using this browser.",
    ]
    if (ios) paragraphs.push("In Safari, choose Share, then Add to Home Screen. Open the saved icon to use the app.")
    else if (safari) paragraphs.push("If Safari offers File → Add to Dock, choose it to save the app.")
    else if (!prompt)
      paragraphs.push(
        "This browser has not offered installation. Continue in the browser, or check its app installation menu.",
      )
    return paragraphs
  }
</script>

<script lang="ts">
  import { onMount } from "svelte"
  import Dialog from "../ui/Dialog.svelte"
  import Feedback from "../ui/Feedback.svelte"

  type Prompt = Event & {
    prompt: () => Promise<void>
    userChoice: Promise<{ outcome: "accepted" | "dismissed" }>
  }
  let dialog = $state<HTMLDialogElement>()
  let prompt = $state<Prompt>()
  let ios = $state(false)
  let safari = $state(false)
  let standalone = $state(false)
  let requesting = $state(false)
  let message = $state("")
  let details = $state("")
  let failed = $state(false)
  let previous: Element | null = null
  const helpParagraphs = $derived(installationHelp({ ios, safari, standalone, prompt: Boolean(prompt) }))

  function close() {
    dialog?.close()
  }
  export function open() {
    previous = document.activeElement
    dialog?.showModal()
  }
  async function install() {
    const request = prompt
    if (!request || requesting) return
    requesting = true
    failed = false
    message = ""
    details = ""
    try {
      await request.prompt()
      const choice = await request.userChoice
      message =
        choice.outcome === "accepted"
          ? "Installation requested. You can continue in this browser."
          : "You can continue in this browser."
      details =
        choice.outcome === "accepted"
          ? "Your browser will finish installing Toji in the background."
          : "You can install Toji later from Settings."
    } catch {
      failed = true
      message = "Installation is unavailable. You can continue in this browser."
      details = ""
    } finally {
      prompt = undefined
      requesting = false
    }
  }
  function offered(event: Event) {
    event.preventDefault()
    prompt = event as Prompt
  }
  function installed() {
    failed = false
    message = "App installed."
    details = "Toji is installed on this device. You can open it from your apps."
    prompt = undefined
    if (dialog?.open) close()
  }
  onMount(() => {
    ios = isAppleTouch()
    safari = isMacSafari()
    const mode = matchMedia("(display-mode: standalone)")
    const update = () => {
      standalone = mode.matches || navigatorStandalone() === true
      if (standalone && dialog?.open) close()
    }
    update()
    window.addEventListener("beforeinstallprompt", offered)
    window.addEventListener("appinstalled", installed)
    mode.addEventListener("change", update)
    return () => {
      window.removeEventListener("beforeinstallprompt", offered)
      window.removeEventListener("appinstalled", installed)
      mode.removeEventListener("change", update)
    }
  })
</script>

<Feedback
  header
  kind={failed ? "error" : "notice"}
  text={message}
  details={failed ? undefined : details || undefined}
  summary={failed ? "Installation unavailable." : undefined}
  onDismiss={() => {
    message = ""
    details = ""
  }}
/>

<Dialog
  bind:dialog
  class="installation"
  title="Install application"
  closeLabel="Close installation help"
  onclose={() => {
    if (previous instanceof HTMLElement && previous.isConnected) previous.focus({ preventScroll: true })
  }}
>
  {#each helpParagraphs as paragraph (paragraph)}<p>{paragraph}</p>{/each}
  <div class="installation-actions">
    <button type="button" class="primary" onclick={close}>Close</button>
    {#if prompt && !standalone}
      <button type="button" aria-label="Install application" onclick={install} disabled={requesting}>Install</button>
    {/if}
  </div>
</Dialog>
