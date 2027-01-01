// Checks optional installation guidance, startup sequencing, and browser install outcomes.

import { launch } from "../support/browsers.js"
import { fixture } from "../support/browser.js"
import assert from "node:assert/strict"
import test from "node:test"
import { serve } from "../support/server.ts"
import { chromium, devices } from "playwright"

test("Installation guidance stays optional and independent of the product tour", { timeout: 120000 }, async () => {
  const server = await serve()
  let browser

  try {
    browser = await launch(chromium, { channel: process.env.PLAYWRIGHT_CHANNEL || undefined })
    const base = server.resolvedUrls.local[0]
    const pdf = { name: "Installation guidance.pdf", mimeType: "application/pdf", buffer: fixture() }
    for (const colorScheme of ["light", "dark"]) {
      const context = await browser.newContext({ ...devices["iPhone 13"], colorScheme, reducedMotion: "reduce" })
      try {
        const page = await context.newPage()
        await page.goto(base)
        const tip = page.getByRole("button", { name: "Install Toji", exact: true })
        const details = page.getByRole("region", { name: "Install Toji", exact: true })
        const installation = page.getByRole("dialog", { name: "Install application", exact: true })
        const welcome = page.getByRole("dialog", { name: "Welcome to Toji", exact: true })
        await tip.waitFor()
        assert.equal(await page.getByRole("dialog").count(), 0)
        assert.equal(await details.isVisible(), false)
        assert.equal(await page.evaluate(() => localStorage.getItem("toji:installation")), null)
        for (const width of [390, 430, 768, 1440, 320]) {
          await page.setViewportSize({ width, height: 900 })
          for (const text of ["100%", "200%"]) {
            await page.evaluate((value) => (document.documentElement.style.fontSize = value), text)
            assert.ok(
              await tip.evaluate((element, viewportWidth) => {
                const header = element.closest(".header-inner")
                const frame = header.getBoundingClientRect()
                const group = element.parentElement.getBoundingClientRect()
                const box = element.getBoundingClientRect()
                const center = box.y + box.height / 2
                const dismiss = element.parentElement
                  .querySelector('[aria-label="Dismiss installation tip"]')
                  .getBoundingClientRect()
                const sides = [...header.querySelectorAll(":scope > .brand, :scope > .header-actions")].map((side) =>
                  side.getBoundingClientRect(),
                )
                return (
                  box.width >= 44 &&
                  box.height >= 44 &&
                  dismiss.width >= 44 &&
                  dismiss.height >= 44 &&
                  group.left >= frame.left &&
                  group.right <= frame.right &&
                  dismiss.right <= group.right + 1 &&
                  box.right <= dismiss.left &&
                  element.scrollWidth <= element.clientWidth &&
                  document.documentElement.scrollWidth <= innerWidth &&
                  Math.abs(dismiss.y + dismiss.height / 2 - center) < 1 &&
                  sides.every(
                    (side) => side.right <= group.left || side.left >= group.right || side.bottom <= group.top,
                  ) &&
                  (viewportWidth !== 1440 || Math.abs(group.x + group.width / 2 - frame.x - frame.width / 2) < 1)
                )
              }, width),
              `${width}px at ${text}: the tip fits in the header`,
            )
          }
        }
        if (colorScheme === "light") await tip.press("Enter")
        else await tip.tap()
        await details.waitFor()
        assert.match(await details.innerText(), /Open Toji in its own window/)
        assert.match(await details.innerText(), /Add to Home Screen/)
        assert.doesNotMatch(await details.innerText(), /choose Install application in Settings/)
        assert.equal(await page.evaluate(() => localStorage.getItem("toji:installation")), "seen")
        assert.ok(
          await details.evaluate((element) => {
            const box = element.getBoundingClientRect()
            const header = element.closest("header").getBoundingClientRect()
            return (
              box.left >= 0 &&
              box.right <= innerWidth &&
              box.top >= header.bottom &&
              box.bottom <= innerHeight &&
              element.scrollWidth <= element.clientWidth
            )
          }),
        )
        if (colorScheme === "light") await page.keyboard.press("Escape")
        else await details.getByRole("button", { name: "Close details", exact: true }).tap()
        await tip.waitFor({ state: "hidden" })
        assert.equal(await details.isVisible(), false)
        const settingsButton = page.getByRole("button", { name: "Settings", exact: true })
        if (colorScheme === "light")
          assert.ok(await settingsButton.evaluate((element) => element === document.activeElement))

        const picker = page.getByLabel("Open PDF", { exact: true })
        await picker.focus()
        const chooser = page.waitForEvent("filechooser")
        await picker.press("Enter")
        await (await chooser).setFiles(pdf)
        await welcome.waitFor()
        assert.equal(await page.evaluate(() => localStorage.getItem("toji:onboarding")), null)
        await welcome.getByRole("button", { name: "Skip", exact: true }).click()
        await page.reload()
        await picker.setInputFiles(pdf)
        await page.locator(".composer").waitFor()
        assert.equal(await installation.isVisible(), false)
        assert.equal(await welcome.isVisible(), false)
        const helpButton = page.getByRole("button", { name: "Help", exact: true })
        const help = page.getByRole("dialog", { name: "Help", exact: true })
        await helpButton.click()
        assert.deepEqual(await help.getByRole("tab").allTextContents(), ["Touch"])
        assert.equal(await page.locator("dialog[open]").count(), 1)
        await page.keyboard.press("Escape")
        await help.waitFor({ state: "hidden" })
        assert.equal(await helpButton.evaluate((element) => element === document.activeElement), true)
        const settings = page.getByRole("dialog", { name: "Settings", exact: true })
        await settingsButton.click()
        assert.ok(
          await settings.evaluate((drawer) => {
            const install = drawer.querySelector(".install-action").getBoundingClientRect()
            const about = drawer.querySelector(".about").getBoundingClientRect()
            return Math.abs(install.bottom - about.top) < 1
          }),
          "Workspace installation action sits immediately above application information",
        )
        await settings.getByRole("button", { name: "Install application", exact: true }).click()
        await installation.waitFor()
        assert.match(await installation.textContent(), /Add to Home Screen/)
        assert.ok(
          await installation.evaluate((element) => {
            const title = element.querySelector("h2").getBoundingClientRect()
            const icon = element.querySelector(".icon-button svg").getBoundingClientRect()
            return (
              Math.abs(title.y + title.height / 2 - icon.y - icon.height / 2) < 1 &&
              element.scrollWidth <= element.clientWidth
            )
          }),
        )
        assert.equal(await page.locator("dialog[open]").count(), 1)
        await page.keyboard.press("Escape")
        await installation.waitFor({ state: "hidden" })
        assert.equal(await settingsButton.evaluate((element) => element === document.activeElement), true)
        assert.equal(await page.evaluate(() => localStorage.getItem("toji:onboarding")), "19")
        await page.goto(base)
        await picker.waitFor({ state: "attached" })
        assert.equal(await tip.isVisible(), false, "Later visits skip a viewed installation tip")
        await helpButton.click()
        assert.equal(
          await help
            .getByText("Open a PDF to see its keyboard, mouse, and touch controls.", { exact: true })
            .isVisible(),
          true,
        )
        assert.equal(await help.getByRole("button", { name: "Start Tour", exact: true }).count(), 0)
        await help.getByRole("button", { name: "Close help", exact: true }).click()
        await settingsButton.click()
        assert.ok(
          await settings.evaluate((drawer) => {
            const install = drawer.querySelector(".install-action").getBoundingClientRect()
            return install.top < drawer.getBoundingClientRect().top + drawer.clientHeight / 2
          }),
          "Landing installation action remains near the top of Settings",
        )
        await settings.getByRole("button", { name: "Install application", exact: true }).click()
        await installation.waitFor()
        assert.match(await installation.textContent(), /Add to Home Screen/)
        await installation.getByRole("button", { name: "Close installation help", exact: true }).click()
      } finally {
        await context.close()
      }
    }
    for (const storage of ["standalone", "unavailable"]) {
      const context = await browser.newContext({ ...devices["iPhone 13"], reducedMotion: "reduce" })
      try {
        const page = await context.newPage()
        await page.addInitScript((mode) => {
          if (mode === "standalone") Object.defineProperty(navigator, "standalone", { value: true })
          else {
            Storage.prototype.getItem = () => {
              throw new DOMException("Storage unavailable", "SecurityError")
            }
            Storage.prototype.setItem = () => {
              throw new DOMException("Storage unavailable", "SecurityError")
            }
          }
        }, storage)
        await page.goto(base)
        const installation = page.getByRole("dialog", { name: "Install application", exact: true })
        const welcome = page.getByRole("dialog", { name: "Welcome to Toji", exact: true })
        const picker = page.getByLabel("Open PDF", { exact: true })
        await picker.waitFor({ state: "attached" })
        const tip = page.getByRole("button", { name: "Install Toji", exact: true })
        if (storage === "unavailable") {
          await tip.tap()
          await page
            .getByRole("region", { name: "Install Toji", exact: true })
            .getByRole("button", { name: "Close details", exact: true })
            .tap()
          await tip.waitFor({ state: "hidden" })
        } else assert.equal(await tip.isVisible(), false)
        await picker.setInputFiles(pdf)
        await welcome.waitFor()
        assert.equal(await installation.isVisible(), false)
        await welcome.getByRole("button", { name: "Skip", exact: true }).click()
        if (storage === "standalone") {
          await page.getByRole("button", { name: "Settings", exact: true }).click()
          await page
            .getByRole("dialog", { name: "Settings", exact: true })
            .getByRole("button", { name: "Install application", exact: true })
            .click()
          await installation.waitFor()
          assert.match(await installation.textContent(), /running in its own app window/)
          const close = installation.getByRole("button", { name: "Close", exact: true })
          const bounds = await close.boundingBox()
          assert.deepEqual([bounds.width, bounds.height], [152, 46])
          await close.click()
        } else {
          await page.setViewportSize({ width: 1440, height: 900 })
          const timeOrigin = await page.evaluate(() => performance.timeOrigin)
          await page.getByRole("link", { name: "Toji home", exact: true }).click()
          await page.getByRole("region", { name: "Open a local PDF", exact: true }).waitFor()
          assert.equal(await page.evaluate(() => performance.timeOrigin), timeOrigin)
          assert.equal(await tip.isVisible(), false, "Returning home keeps the tip dismissed without storage")
        }
      } finally {
        await context.close()
      }
    }
    const context = await browser.newContext({ reducedMotion: "reduce" })
    try {
      const page = await context.newPage()
      await page.goto(base)
      await page.getByLabel("Open PDF", { exact: true }).waitFor({ state: "attached" })
      assert.equal(
        await page.getByRole("button", { name: "Install Toji", exact: true }).isVisible(),
        false,
        "Desktop startup stays quiet",
      )
      await page.goto(`${base}?reset`)
      const tip = page.getByRole("button", { name: "Install Toji", exact: true })
      await page.getByRole("button", { name: "Dismiss installation tip", exact: true }).press("Enter")
      await tip.waitFor({ state: "hidden" })
      assert.equal(await page.getByRole("region", { name: "Install Toji", exact: true }).isVisible(), false)
      assert.equal(await page.evaluate(() => localStorage.getItem("toji:installation")), "seen")
      assert.ok(
        await page
          .getByRole("button", { name: "Settings", exact: true })
          .evaluate((element) => element === document.activeElement),
      )
      const viewport = page.viewportSize()
      await page.setViewportSize({ ...viewport, width: 330 })
      await page.goto(`${base}?reset`)
      const dismiss = page.getByRole("button", { name: "Dismiss installation tip", exact: true })
      await dismiss.waitFor()
      const bounds = await dismiss.boundingBox()
      await dismiss.click({ position: { x: bounds.width - 1, y: bounds.height / 2 } })
      await tip.waitFor({ state: "hidden" })
      assert.equal(await page.getByRole("dialog", { name: "Help", exact: true }).isVisible(), false)
      await page.setViewportSize(viewport)
      await page.goto(`${base}?demo=single`)
      const icons = await page.evaluate(async () => {
        const manifest = await (await fetch("manifest.webmanifest")).json()
        const asset = manifest.icons.find((item) => item.purpose.split(" ").includes("maskable"))
        if (!asset) return []
        return Promise.all(
          ["apple-touch-icon.png", "icon-192.png", asset.src].map(async (src) => {
            const image = new Image()
            image.src = src
            await image.decode()
            const canvas = document.createElement("canvas")
            canvas.width = canvas.height = image.naturalWidth
            const pixels = canvas.getContext("2d")
            pixels.drawImage(image, 0, 0)
            const { data } = pixels.getImageData(0, 0, canvas.width, canvas.height)
            let radius = 0
            for (let y = 0; y < canvas.height; y++)
              for (let x = 0; x < canvas.width; x++) {
                const offset = 4 * (y * canvas.width + x)
                if (data[offset + 3] !== 255) throw new Error("The maskable background must be opaque")
                if (data[offset] < 247 || data[offset + 1] < 247 || data[offset + 2] < 247)
                  radius = Math.max(radius, Math.hypot(x + 0.5 - canvas.width / 2, y + 0.5 - canvas.height / 2))
              }
            return { size: canvas.width, radius: radius / canvas.width }
          }),
        )
      })
      assert.deepEqual(
        icons.map((icon) => icon.size),
        [180, 192, 512],
      )
      assert.ok(
        icons.every((icon) => icon.radius >= 0.38 && icon.radius <= 0.4),
        "iOS and Android artwork fills the central safe circle with matching margins on opaque backgrounds",
      )
      await page.locator(".composer").waitFor()
      const installation = page.getByRole("dialog", { name: "Install application", exact: true })
      const install = installation.getByRole("button", { name: "Install application", exact: true })
      assert.equal(await installation.isVisible(), false, "Desktop startup stays quiet")
      for (const outcome of ["dismissed", "accepted", "error"]) {
        await page.getByRole("button", { name: "Settings", exact: true }).click()
        await page
          .getByRole("dialog", { name: "Settings", exact: true })
          .getByRole("button", { name: "Install application", exact: true })
          .click()
        await installation.waitFor()

        await page.evaluate((result) => {
          const event = new Event("beforeinstallprompt", { cancelable: true })
          event.prompt = async () => {
            if (!navigator.userActivation.isActive) throw new Error("A user gesture is required")
            if (result === "error") throw new Error("Installation unavailable")
          }
          event.userChoice = Promise.resolve({ outcome: result })
          window.dispatchEvent(event)
        }, outcome)
        await install.waitFor()
        if (outcome === "dismissed") {
          for (const [width, text] of [
            [810, "100%"],
            [320, "200%"],
          ]) {
            await page.setViewportSize({ width, height: 900 })
            await page.evaluate((size) => (document.documentElement.style.fontSize = size), text)
            const actions = await installation.locator(".installation-actions > button").evaluateAll((buttons) =>
              buttons.map((button) => {
                const range = document.createRange()
                range.selectNodeContents(button)
                const label = range.getBoundingClientRect()
                const box = button.getBoundingClientRect()
                return {
                  width: box.width,
                  height: box.height,
                  row: box.top,
                  fits: range.getClientRects().length === 1 && label.left > box.left && label.right < box.right,
                }
              }),
            )
            assert.equal(actions.length, 2)
            const [close, open] = actions
            assert.equal(close.width, open.width)
            assert.equal(close.height, open.height)
            assert.equal(close.height, text === "100%" ? 46 : 90)
            assert.equal(Math.abs(close.row - open.row) < 1, width === 810)
            assert.ok(
              actions.every((action) => action.fits),
              JSON.stringify(actions),
            )
          }
        }
        await install.click()
        await page
          .locator(".header-feedback")
          .getByRole(outcome === "error" ? "alert" : "status")
          .waitFor()
        assert.match(
          await page
            .locator(".header-feedback")
            .getByRole(outcome === "error" ? "alert" : "status")
            .textContent(),
          outcome === "error"
            ? /Installation unavailable/
            : outcome === "accepted"
              ? /Installation requested/
              : /continue in this browser/,
        )
        assert.equal(await installation.getByRole("button", { name: "Install application", exact: true }).count(), 0)
        if (outcome === "accepted") {
          await page.clock.install()
          await page.clock.runFor(10001)
          await page
            .locator(".header-feedback [role=status]")
            .filter({ hasText: "Installation requested" })
            .waitFor({ state: "hidden" })
          assert.ok(await installation.isVisible(), "A completed notification expires without closing the dialog")
        }
        await installation.getByRole("button", { name: "Close installation help", exact: true }).click()
      }
    } finally {
      await context.close()
    }
  } finally {
    await browser?.close()
  }
})
