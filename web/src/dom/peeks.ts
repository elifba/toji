// Coordinates full-page hover previews so only one peek stays open at a time.

export class Peeks {
  #close?: () => void
  show(close: () => void) {
    this.dismiss()
    this.#close = close
  }
  dismiss(event?: KeyboardEvent) {
    if (event && event.key !== "Escape") return false
    const active = !!this.#close
    this.#close?.()
    this.#close = undefined
    if (active && event?.key === "Escape") {
      event.preventDefault()
      event.stopPropagation()
      return true
    }
    return false
  }
  release(close: () => void) {
    if (this.#close === close) this.#close = undefined
  }
}
