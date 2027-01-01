<!-- Installs offline assets and coordinates application updates. -->

<script lang="ts">
  import { onMount } from "svelte"
  let {
    busy,
    updating = $bindable(false),
    status = $bindable(""),
    notify,
    error,
  }: {
    busy: boolean
    updating?: boolean
    status?: string
    notify: (text: string, details?: string) => void
    error: (text: string) => void
  } = $props()
  let waiting = $state<ServiceWorker>()
  let stopWaiting: (() => void) | undefined
  const updateReady = $derived(busy ? "Update ready. Download and close your PDF." : "Update ready.")
  const updateDetails = $derived(
    busy
      ? "A new application version is ready. Download your PDF and close it, then choose Update application."
      : "A new application version is ready. Choose Update application in the footer to reload.",
  )
  const offlineReadyDetails =
    "Application files are saved on this device. You can use Toji without an internet connection."
  const installFailed = "Offline setup failed. Reload this page in a moment. If it keeps failing, report it."
  function report(text: string, kind: "info" | "notice" | "error" = "info", details?: string) {
    notify("")
    status = kind === "info" ? text : ""
    if (kind === "notice") notify(text, details)
    if (kind === "error") error(text)
  }
  const changed = () => {
    if (!busy && waiting) location.reload()
  }
  const message = (event: MessageEvent) => {
    if (event.data === "update-blocked") {
      updating = false
      report("Close other Toji tabs before updating.", "error")
    }
  }
  onMount(() => {
    if (!import.meta.env.PROD || !("serviceWorker" in navigator)) return
    let disposed = false
    let disconnect: (() => void) | undefined
    navigator.serviceWorker.addEventListener("controllerchange", changed)
    navigator.serviceWorker.addEventListener("message", message)
    navigator.serviceWorker
      .register(`${import.meta.env.BASE_URL}sw.js`)
      .then((value) => {
        if (disposed) return
        let worker: ServiceWorker | undefined
        function watchWaiting(next: ServiceWorker | undefined) {
          if (waiting === next && stopWaiting) return
          stopWaiting?.()
          stopWaiting = undefined
          waiting = next
          if (!next) return
          const onState = () => {
            if (next.state !== "redundant") return
            stopWaiting?.()
            stopWaiting = undefined
            if (waiting === next) waiting = undefined
            if (updating) {
              updating = false
              report("Application update failed. Reconnect and reload to retry.", "error")
            }
          }
          if (next.state === "redundant") {
            onState()
            return
          }
          next.addEventListener("statechange", onState)
          stopWaiting = () => next.removeEventListener("statechange", onState)
        }
        function stopWatching() {
          worker?.removeEventListener("statechange", stateChanged)
          worker = undefined
        }
        function stateChanged() {
          if (!worker) return
          if (["installed", "activating", "activated"].includes(worker.state)) {
            watchWaiting(value.active && value.waiting === worker ? worker : undefined)
            report(
              waiting ? updateReady : "Toji is ready for offline use.",
              "notice",
              waiting ? updateDetails : offlineReadyDetails,
            )
          } else if (worker.state === "redundant") report(installFailed, "error")
          else return
          stopWatching()
        }
        function observe() {
          const next = value.installing ?? (!value.active ? value.waiting : null) ?? undefined
          if (worker === next) return
          stopWatching()
          worker = next
          worker?.addEventListener("statechange", stateChanged)
          stateChanged()
        }
        watchWaiting(value.active ? (value.waiting ?? undefined) : undefined)
        report(
          waiting ? updateReady : value.active ? "" : "Installing offline application…",
          waiting ? "notice" : "info",
          waiting ? updateDetails : undefined,
        )
        value.addEventListener("updatefound", observe)
        disconnect = () => {
          value.removeEventListener("updatefound", observe)
          stopWatching()
          stopWaiting?.()
          stopWaiting = undefined
        }
        observe()
      })
      .catch(() => {
        if (!disposed) report(installFailed, "error")
      })
    return () => {
      disposed = true
      disconnect?.()
      navigator.serviceWorker.removeEventListener("controllerchange", changed)
      navigator.serviceWorker.removeEventListener("message", message)
    }
  })
  function update() {
    if (busy || updating || !waiting) return
    updating = true
    report("Updating application…")
    try {
      waiting.postMessage("activate-idle", [])
    } catch {
      updating = false
      report("Application update failed. Reconnect and reload to retry.", "error")
    }
  }
</script>

{#if waiting}
  <button
    type="button"
    disabled={busy || updating}
    title={busy ? "Download and close your PDF before updating." : "Update Toji"}
    onclick={update}
  >
    Update application
  </button>
{/if}
