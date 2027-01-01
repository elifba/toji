// Identifies device, standalone app, and pointer capabilities for workspace behavior.

const finePointer = typeof matchMedia === "function" ? matchMedia("(hover: hover) and (pointer: fine)") : undefined

export function isAppleTouch(): boolean {
  return (
    /iPad|iPhone|iPod/.test(navigator.userAgent) || (navigator.platform === "MacIntel" && navigator.maxTouchPoints > 0)
  )
}

export function navigatorStandalone(): boolean | undefined {
  return (navigator as Navigator & { standalone?: boolean }).standalone
}

export function isStandalone(): boolean {
  return (
    (typeof matchMedia === "function" && matchMedia("(display-mode: standalone)").matches) ||
    navigatorStandalone() === true
  )
}

export function hasFinePointer(): boolean {
  return finePointer?.matches ?? false
}
