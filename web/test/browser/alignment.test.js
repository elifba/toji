// Checks shared frames, centered grips, and Page thumbnails across distinct card calibrations.

import {
  setup,
  selectPane,
  fixture,
  checkGrips,
  checkGridScroll,
  tab,
  gridPage,
  captureLayout,
} from "../support/browser.js"
import { engines, launch } from "../support/browsers.js"
import assert from "node:assert/strict"
import test from "node:test"
import { serve } from "../support/server.ts"
import { chromium } from "playwright"
import { measure } from "../support/measure.js"

test("View tabs align selected surfaces and visible icon edges with pane controls", { timeout: 180000 }, async () => {
  const server = await serve()
  for (const engine of engines) {
    const browser = await launch(engine)
    try {
      for (const touch of [false, true]) {
        const page = await browser.newPage({ hasTouch: touch, isMobile: touch, reducedMotion: "reduce" })
        await setup(page)
        await page.goto(`${server.resolvedUrls.local[0]}?demo=single&paint`)
        await page.locator(".composer[aria-busy=false]").waitFor()
        for (const width of [320, 375, 744, 940, 1440, 3840]) {
          await page.setViewportSize({ width, height: 1100 })
          for (const scale of [100, 200]) {
            await page.evaluate((value) => (document.documentElement.style.fontSize = `${value}%`), scale)
            await page.emulateMedia({ colorScheme: scale === 100 ? "dark" : "light" })
            for (const name of ["Input", "Output"]) {
              const switcher = page.locator(".mobile-workspace-tabs").getByRole("button", { name, exact: true })
              await selectPane(switcher)
              const pane = page.locator(name === "Input" ? ".selection-panel" : ".composition-output")
              let reference
              for (const view of name === "Input" ? ["Grid", "List", "Page", "Style"] : ["Grid", "List", "Page"]) {
                await tab(pane, view)
                const geometry = await pane.evaluate((section) => {
                  const toolbar = section.querySelector(".editing-toolbar")
                  const current = toolbar.querySelector('[role="tab"][aria-selected="true"]')
                  const first = toolbar.querySelector(".tabs > button:first-child")
                  const field = section.querySelector(".sequence-entry > .entry, .profile-choice")
                  // oxlint-disable-next-line unicorn/consistent-function-scoping -- Serialized by Playwright.
                  const ink = (node) => {
                    const path = node.querySelector("path"),
                      box = path.getBBox(),
                      matrix = path.getScreenCTM()
                    return {
                      left: new DOMPoint(box.x, box.y).matrixTransform(matrix).x,
                      right: new DOMPoint(box.x + box.width, box.y).matrixTransform(matrix).x,
                    }
                  }
                  const button = current.getBoundingClientRect(),
                    bounds = field.getBoundingClientRect()
                  const style = getComputedStyle(current, "::before"),
                    surface = button.left + parseFloat(style.left)
                  const compact = !!section.closest(".composer[data-compact]")
                  const iconOnly = getComputedStyle(current.querySelector("span")).display === "none"
                  const last = toolbar.querySelector(".page-destination > button, .style-actions > button:last-child")
                  return {
                    width: parseFloat(style.width),
                    tint: style.backgroundColor,
                    radius: parseFloat(style.borderRadius),
                    gap: parseFloat(getComputedStyle(first.parentElement).columnGap),
                    compact,
                    iconOnly,
                    centered:
                      Math.abs((ink(current).left + ink(current).right) / 2 - surface - parseFloat(style.width) / 2) <
                      1,
                    first: ink(first).left - bounds.left,
                    end: last ? ink(last).right - bounds.right : 0,
                    buttons: [...toolbar.querySelectorAll(".tabs > button")].map(
                      (el) => el.getBoundingClientRect().width,
                    ),
                  }
                })
                const label = `${engine.name()}, ${touch ? "touch" : "mouse"}, ${width}, ${scale}%, ${name}, ${view}: ${JSON.stringify(geometry)}`
                reference ??= geometry.width
                assert.ok(Math.abs(reference - geometry.width) < 1, label)
                assert.ok(geometry.radius >= 6 && !["transparent", "rgba(0, 0, 0, 0)"].includes(geometry.tint), label)
                if (geometry.compact && geometry.iconOnly) assert.ok(geometry.centered, label)
                if (geometry.compact && !geometry.iconOnly) assert.ok(geometry.gap >= 6, label)
                assert.ok(Math.abs(geometry.first) < 1 && Math.abs(geometry.end) < 1, label)
                assert.ok(
                  geometry.buttons.every((value) => Math.abs(value - geometry.buttons[0]) < 1 && value >= 44),
                  label,
                )
                assert.ok(await page.evaluate(() => document.documentElement.scrollWidth <= innerWidth), label)
                if (width === 375 && scale === 100 && view === "Grid") {
                  await page.keyboard.press("Tab")
                  const selected = pane.getByRole("tab", { name: view, exact: true })
                  await selected.focus()
                  assert.ok(
                    await selected.evaluate((el) => {
                      const focus = getComputedStyle(el, "::before")
                      return (
                        el.matches(":focus-visible") &&
                        focus.outlineStyle === "solid" &&
                        parseFloat(focus.outlineWidth) >= 2
                      )
                    }),
                    label,
                  )
                }
              }
            }
          }
        }
        await page.close()
      }
    } finally {
      await browser.close()
    }
  }
})

test("Style scrolling preserves its companion Grid geometry and Page frame", { timeout: 180000 }, async () => {
  const server = await serve()
  let browser, page
  try {
    browser = await launch(chromium, { channel: process.env.PLAYWRIGHT_CHANNEL || undefined })
    page = await browser.newPage({ reducedMotion: "reduce" })
    await setup(page)
    await page.goto(`${server.resolvedUrls.local[0]}?demo=single`)
    const input = page.locator(".selection-panel"),
      output = page.locator(".composition-output")
    await tab(input, "Grid")
    for (let copy = 0; copy < 6; copy++) {
      await input.getByRole("textbox", { name: "Page selection", exact: true }).fill("1-4")
      await input.getByRole("button", { name: "Add to Output", exact: true }).click()
    }
    await output.getByRole("textbox", { name: "Page selection", exact: true }).fill("19-24")
    for (const [width, height] of [
      [1920, 961],
      [2560, 1318],
      [3840, 2040],
    ]) {
      await page.setViewportSize({ width, height })
      for (const text of ["100%", "200%"]) {
        await page.evaluate((value) => (document.documentElement.style.fontSize = value), text)
        if (!(await input.isVisible()) || !(await output.isVisible())) continue
        for (const colorScheme of ["light", "dark"]) {
          await page.emulateMedia({ colorScheme })
          await tab(input, "Grid")
          await tab(output, "Grid")
          const before = await measure(output)
          await tab(input, "Style")
          const after = await measure(output)
          const label = `${width}×${height}, ${text}, ${colorScheme}`
          assert.deepEqual(after.matrix, before.matrix, `${label}: Style preserves visible Grid geometry`)
          assert.deepEqual(after.frame, before.frame, `${label}: Style preserves the Output frame`)
          const panel = input.locator(".control-list")
          const profile = input.locator(".style-profile").first()
          const profileBefore = await profile.boundingBox()
          assert.ok(profileBefore, `${label}: The profile selector stays visible`)
          await panel.locator("button:enabled:visible:not(.scroll-controls *)").last().focus()
          const scrolled = await panel.evaluate((element) => {
            const frame = element.getBoundingClientRect()
            const field = document.activeElement.getBoundingClientRect()
            const content = element.querySelector(".style-group").getBoundingClientRect()
            const tabs = element.closest(".selection-panel").querySelector(".source-tabs").getBoundingClientRect()
            const divider = document.querySelector(".composition-output").getBoundingClientRect().left
            return {
              overflow: element.scrollHeight - element.clientHeight,
              offset: element.scrollTop,
              visible: field.top >= frame.top && field.bottom <= frame.bottom,
              gap: frame.left + element.clientLeft + element.clientWidth - content.right,
              fits: element.scrollWidth <= element.clientWidth,
              outside:
                frame.left + element.clientLeft + element.clientWidth >= tabs.right && frame.right <= divider - 8,
            }
          })
          assert.ok(
            scrolled.visible && (scrolled.overflow <= 1 || scrolled.offset > 0),
            `${label}: ${JSON.stringify(scrolled)}`,
          )
          assert.ok(
            scrolled.fits && scrolled.gap >= 8 && scrolled.outside,
            `${label}: Style fields clear their scrollbar in the pane gutter`,
          )
          assert.deepEqual(
            await profile.boundingBox(),
            profileBefore,
            `${label}: The profile stays fixed above the fields`,
          )
          const tabs = await input.locator(".source-tabs").boundingBox()
          const fields = await panel.boundingBox()
          assert.ok(
            Math.abs(profileBefore.x + profileBefore.width - tabs.x - tabs.width) < 1,
            `${label}: The profile retains the full pane width`,
          )
          assert.ok(
            fields.y >= profileBefore.y + profileBefore.height,
            `${label}: Scrolling starts below the profile separator`,
          )
          assert.deepEqual((await measure(output)).frame, before.frame, `${label}: Form scrolling leaves Output fixed`)
          assert.equal(await page.evaluate(() => scrollY), 0, `${label}: Only Style fields scroll`)
          const contentBottom = await output
            .locator(".page-content")
            .evaluate((element) => element.getBoundingClientRect().bottom)
          assert.ok(after.frame.bottom <= contentBottom + 1, `${label}: Grid fits inside the Output content frame`)
          assert.equal(await output.getByRole("textbox", { name: "Page selection", exact: true }).inputValue(), "19-24")

          await tab(output, "Page")
          const styledPage = await output.locator(".page-view").boundingBox()
          await tab(input, "Grid")
          assert.deepEqual(
            await output.locator(".page-view").boundingBox(),
            styledPage,
            `${label}: Page shares the frame`,
          )
        }
      }
    }
  } catch (error) {
    if (page) await captureLayout(page, "style-companion")
    throw error
  } finally {
    await browser?.close()
  }
})

for (const hasTouch of [false, true])
  test(
    `Grid grips and Page thumbnail references stay aligned for ${hasTouch ? "touch" : "mouse"}`,
    { timeout: 600000 },
    async (t) => {
      const server = await serve()
      let browser, page, label
      try {
        browser = await launch(chromium, { channel: process.env.PLAYWRIGHT_CHANNEL || undefined })
        page = await browser.newPage({ hasTouch, isMobile: hasTouch, reducedMotion: "reduce" })
        page.setDefaultTimeout(45000)
        // Grid scroll boundaries belong to grid.test.js; alignment checks representative columns.
        await page.route("**/magna.pdf", (route) =>
          route.fulfill({ contentType: "application/pdf", body: fixture({ count: 32 }) }),
        )
        await setup(page)
        await page.goto(`${server.resolvedUrls.local[0]}?demo=grid`)
        await page.waitForFunction(
          () =>
            document.querySelector(".mobile-workspace-tabs > button:last-child .composition-totals strong")
              ?.textContent === "32 pages",
        )
        for (const [width, height] of hasTouch
          ? [
              [320, 568],
              [360, 672],
              [392, 764],
              [402, 900],
              [412, 924],
              [427, 952],
              [440, 956],
              [960, 1440],
              [390, 844],
              [667, 250],
              [744, 1047],
              [744, 1133],
              [768, 1024],
              [810, 1080],
              [820, 1080],
              [1024, 768],
              [1080, 810],
              [1180, 730],
              [1000, 1200],
              [1024, 1300],
              [1360, 980],
              [1133, 744],
              [750, 1144],
              [1006, 481],
              [876, 1280],
              [1400, 756],
            ]
          : [
              [390, 844],
              [810, 1080],
              [1440, 1100],
              [1920, 961],
              [2560, 1310],
              [2560, 1318],
              [2560, 1417],
              [2560, 1440],
              [2200, 1100],
              [2960, 1500],
              [3840, 1900],
              [3840, 2050],
            ]) {
          t.diagnostic(`${hasTouch ? "Touch" : "Mouse"} ${width}×${height}`)
          await page.setViewportSize({ width, height })
          for (const text of ["100%", "200%"]) {
            await page.evaluate((value) => (document.documentElement.style.fontSize = value), text)
            for (const name of ["Input", "Output"]) {
              const views = page.locator(".mobile-workspace-tabs")
              await selectPane(views.getByRole("button", { name, exact: true }))
              const pane = page.locator(name === "Input" ? ".selection-panel" : ".composition-output")
              label = `${hasTouch ? "Touch" : "Mouse"} ${name}, ${width}×${height}, ${text} text`
              await checkGrips(pane, `${name}, ${width}×${height}, ${text} text`)
              if (await views.isVisible()) await checkGridScroll(pane, label)
              const grid = await pane.locator(".composition-grid").evaluate((element) => ({
                columns: getComputedStyle(element).gridTemplateColumns.split(" ").length,
                width: element.firstElementChild.getBoundingClientRect().width,
              }))
              await pane.getByRole("tab", { name: "Page", exact: true }).dispatchEvent("click")
              const reference = await pane.locator(".page-reference").evaluate((element) => ({
                columns: getComputedStyle(element).gridTemplateColumns.split(" ").length,
                width: element.firstElementChild.getBoundingClientRect().width,
              }))
              assert.equal(reference.columns, grid.columns, "Page retains Grid's column count")
              assert.ok(
                Math.abs(reference.width - grid.width) <= 1,
                `Page and Grid thumbnail widths differ: ${JSON.stringify({ reference, grid })}`,
              )
              await tab(pane, "Grid")
              assert.equal(await page.evaluate(() => document.documentElement.scrollWidth <= innerWidth), true)
            }
          }
          await page.evaluate(() => (document.documentElement.style.fontSize = "100%"))
        }
        await page.close()
      } catch (error) {
        if (page) await captureLayout(page, "alignment", { label, error: error.message })
        error.message += `\nLayout: ${label}`
        throw error
      } finally {
        await browser?.close()
      }
    },
  )

test("App header uses available width before wrapping its actions", { timeout: 45000 }, async () => {
  const server = await serve()
  let browser
  try {
    browser = await launch(chromium, { channel: process.env.PLAYWRIGHT_CHANNEL || undefined })
    const page = await browser.newPage({ hasTouch: true, isMobile: true, reducedMotion: "reduce" })
    await setup(page)
    await page.route("**/magna.pdf", (route) =>
      route.fulfill({ contentType: "application/pdf", body: fixture({ count: 240 }) }),
    )
    await page.goto(`${server.resolvedUrls.local[0]}?demo=grid`)
    await page.locator(".composer[aria-busy=false]").waitFor()
    for (const colorScheme of ["light", "dark"]) {
      await page.emulateMedia({ colorScheme })
      for (const width of [785, 810, 820, 834, 900, 1024]) {
        await page.setViewportSize({ width, height: 1094 })
        for (const text of ["100%", "200%"]) {
          await page.evaluate((value) => (document.documentElement.style.fontSize = value), text)
          const bounds = await page.locator(".header-inner").evaluate((header) => {
            const brand = header.querySelector(".brand").getBoundingClientRect()
            const actions = [...header.querySelector(".header-actions").children]
              .map((element) => element.getBoundingClientRect())
              .filter((rect) => rect.width && rect.height)
            return {
              brand: brand.right,
              actions: actions.map((rect) => ({ left: rect.left, y: rect.y + rect.height / 2 })),
              overflow: document.documentElement.scrollWidth > innerWidth,
            }
          })
          assert.equal(bounds.overflow, false)
          assert.ok(bounds.actions.every((rect) => rect.left > bounds.brand))
          assert.ok(
            bounds.actions.every((rect) => Math.abs(rect.y - bounds.actions[0].y) < 1),
            `${width}px, ${text}, ${colorScheme}: Header actions share one row`,
          )
        }
      }
    }
  } finally {
    await browser?.close()
  }
})

test("Calibrations keep five-digit numbers clear of centered grips", { timeout: 180000 }, async () => {
  const server = await serve()
  let browser, page, label
  try {
    browser = await launch(chromium, { channel: process.env.PLAYWRIGHT_CHANNEL || undefined })
    for (const hasTouch of [true, false]) {
      page = await browser.newPage({
        viewport: { width: 744, height: 1047 },
        hasTouch,
        isMobile: hasTouch,
        reducedMotion: "reduce",
      })
      await setup(page)
      await page.goto(server.resolvedUrls.local[0])
      await page
        .locator("input[type=file]")
        .first()
        .setInputFiles({
          name: "Prepared pages with a very long descriptive input filename.pdf",
          mimeType: "application/pdf",
          buffer: fixture({ prepared: false }),
        })
      await page.locator(".composer[aria-busy=false]").waitFor()
      const input = page.locator(".selection-panel"),
        output = page.locator(".composition-output")
      await input.getByRole("textbox", { name: "Page selection", exact: true }).fill(Array(10).fill("1").join(","))
      await input.getByLabel("Input page actions", { exact: true }).click()
      await input.getByRole("textbox", { name: "Repetitions", exact: true }).fill("1000")
      await page.keyboard.press("Escape")
      await input.getByRole("button", { name: "Add to Output", exact: true }).click()
      await page.waitForFunction(
        () =>
          document.querySelector(".mobile-workspace-tabs > button:last-child .composition-totals strong")
            ?.textContent === "10000 pages",
      )
      await selectPane(page.locator(".mobile-workspace-tabs").getByRole("button", { name: "Output", exact: true }))
      for (const [width, height] of hasTouch
        ? [
            [360, 672],
            [744, 1047],
          ]
        : [
            [1280, 700],
            [2560, 1440],
          ]) {
        await page.setViewportSize({ width, height })
        for (const text of ["100%", "200%"]) {
          await page.evaluate((value) => (document.documentElement.style.fontSize = value), text)
          label = `${hasTouch ? "Touch" : "Mouse"} Output, ${width}×${height}, ${text}, five digits`
          await measure(output)
          await checkGrips(output, `${width}×${height}, ${text}, five digits`)
          const thumbnail = await gridPage(output, 10000)
          const gap = await thumbnail.evaluate((button) => {
            const card = button.closest(".composition-card")
            const number = card.querySelector(".page-origin > :is(button,.card-number) strong").getBoundingClientRect()
            const grip = card.querySelector(".page-grip svg").getBoundingClientRect()
            return grip.left - number.right
          })
          assert.ok(gap >= 2, `${width}×${height}, ${text}: five digits keep clear of the grip (${gap}px)`)
          assert.equal(await page.evaluate(() => document.documentElement.scrollWidth <= innerWidth), true)
        }
      }
      await page.close()
    }
  } catch (error) {
    if (page) await captureLayout(page, "alignment-five-digits", { label, error: error.message })
    error.message += `\nLayout: ${label}`
    throw error
  } finally {
    await browser?.close()
  }
})

test(
  "Detail layers, compact footers, tab surfaces, and Help lists retain their visible controls",
  { timeout: 60000 },
  async () => {
    const server = await serve()
    for (const engine of engines) {
      const browser = await launch(engine)
      try {
        for (const [width, touch, theme] of [
          [1440, false, "dark"],
          [810, true, "dark"],
          [390, true, "light"],
        ]) {
          const page = await browser.newPage({
            viewport: { width, height: 1080 },
            hasTouch: touch,
            colorScheme: theme,
            reducedMotion: "reduce",
          })
          page.setDefaultTimeout(8000)
          const warnings = []
          page.on("console", (message) => {
            if (message.type() === "warning" && message.text().includes("beforetoggle")) warnings.push(message.text())
          })
          await page.goto(`${server.resolvedUrls.local[0]}?demo=toc`)
          const input = page.locator(".selection-panel")
          await tab(input, "Grid")
          for (const card of await input.locator(".composition-card:not([inert])").all()) {
            const center = await card.evaluate((element) => {
              const frame = element.getBoundingClientRect(),
                footer = element.querySelector(".input-footer"),
                bounds = footer.getBoundingClientRect(),
                icon = footer.querySelector("svg"),
                glyph = icon.getBBox(),
                point = new DOMPoint(glyph.x + glyph.width / 2, glyph.y + glyph.height / 2).matrixTransform(
                  icon.getScreenCTM(),
                )
              return {
                x: point.x - frame.x - frame.width / 2,
                y: point.y - bounds.y - footer.clientTop - footer.clientHeight / 2,
              }
            })
            assert.ok(Math.abs(center.x) < 1 && Math.abs(center.y) < 1, JSON.stringify(center))
          }
          const current = input.getByRole("tab", { name: "Grid", exact: true })
          const surface = () =>
            current.evaluate((element) => ({
              base: getComputedStyle(element).backgroundColor,
              color: getComputedStyle(element, "::before").backgroundColor,
              width: getComputedStyle(element, "::before").width,
              height: getComputedStyle(element, "::before").height,
            }))
          await current.evaluate((element) => element.blur())
          const resting = await surface()
          assert.ok(["transparent", "rgba(0, 0, 0, 0)"].includes(resting.base), JSON.stringify(resting))
          if (!touch) {
            await current.hover()
            assert.deepEqual(await surface(), resting)
          }
          await input.getByLabel("Details for Input page 4", { exact: true }).click()
          const panel = input.locator(".page-origin-info:visible")
          await panel.waitFor()
          assert.deepEqual(
            await panel.evaluate((element) => {
              const box = element.getBoundingClientRect(),
                misses = []
              for (let y = box.top + 4; y < box.bottom - 4; y += 8)
                for (let x = box.left + 4; x < box.right - 4; x += 8) {
                  const target = document.elementFromPoint(x, y)
                  if (!element.contains(target)) misses.push({ x, y, tag: target?.className })
                }
              return misses
            }),
            [],
          )
          await page.keyboard.press("Escape")
          await page.getByRole("button", { name: "Help", exact: true }).click()
          const help = page.getByRole("dialog", { name: "Help", exact: true })
          await help.getByRole("tab", { name: touch ? "Touch" : "Mouse", exact: true }).click()
          if (touch) {
            const list = help.locator('[role="tabpanel"][aria-hidden="false"] .help-body > ul').first()
            assert.equal(await list.evaluate((element) => getComputedStyle(element).listStyleType), "disc")
            assert.ok((await list.locator("li").count()) >= 3)
          } else {
            const actions = help.getByRole("table", { name: "Mouse actions", exact: true })
            assert.deepEqual(await actions.locator("th").allTextContents(), ["Action", "Result"])
            assert.ok((await actions.locator("tbody tr").count()) >= 3)
          }
          if (width === 810 && engine.name() === "chromium")
            await help.screenshot({ path: "../.local/tmp/web/help-touch.png" })
          await page.keyboard.press("Escape")
          const outputSwitch = page
            .locator(".mobile-workspace-tabs")
            .getByRole("button", { name: "Output", exact: true })
          if (await outputSwitch.isVisible()) await outputSwitch.click()
          const output = page.locator(".composition-output")
          await tab(output, "Grid")
          await output.getByRole("button", { name: "Fold all Output sections", exact: true }).click()
          const card = output.locator(".composition-card:not([inert])").first()
          const controls = card.locator(".occurrence-actions button")
          const boxes = await controls.evaluateAll((elements) =>
            elements
              .filter((element) => element.checkVisibility())
              .map((element) => element.getBoundingClientRect().toJSON()),
          )
          assert.equal(boxes.length, 4)
          const bounds = await card.boundingBox()
          for (const [index, box] of boxes.entries()) {
            assert.ok(box.x >= bounds.x && box.right <= bounds.x + bounds.width, JSON.stringify({ bounds, boxes }))
            assert.equal(box.y, boxes[0].y)
            if (index) assert.ok(box.x >= boxes[index - 1].right)
          }
          if (width === 810 && engine.name() === "chromium")
            await card.screenshot({ path: "../.local/tmp/web/output-footer.png" })
          assert.deepEqual(warnings, [])
          await page.close()
        }
      } finally {
        await browser.close()
      }
    }
  },
)

test(
  "Modified tabs, selected Page contours, and Output menu labels fit inside their controls",
  { timeout: 90000 },
  async () => {
    const server = await serve()
    for (const engine of engines) {
      const browser = await launch(engine)
      try {
        const page = await browser.newPage({
          viewport: { width: 810, height: 1080 },
          hasTouch: true,
          reducedMotion: "reduce",
        })
        await setup(page)
        await page.goto(`${server.resolvedUrls.local[0]}?demo=single&paint`)
        await page.locator(".composer[aria-busy=false]").waitFor()
        const input = page.locator(".selection-panel"),
          output = page.locator(".composition-output")
        const modified = input.getByRole("tab", { name: "Style", exact: true })
        assert.equal(await modified.getAttribute("data-modified"), "true")
        for (const theme of ["light", "dark"])
          for (const text of ["100%", "200%"]) {
            await page.emulateMedia({ colorScheme: theme })
            await page.evaluate((value) => (document.documentElement.style.fontSize = value), text)
            await tab(input, "Page")
            const frame = input.locator(".page-view.selected")
            const contour = await frame.evaluate((element) => {
              const border = getComputedStyle(element),
                overlay = getComputedStyle(element, "::before")
              return {
                border: border.borderLeftWidth,
                inset: overlay.left,
                stroke: overlay.borderLeftWidth,
                z: overlay.zIndex,
                hit: overlay.pointerEvents,
              }
            })
            assert.deepEqual(contour, { border: "1px", inset: "0px", stroke: "1px", z: "3", hit: "none" })
            await selectPane(
              page.locator(".mobile-workspace-tabs").getByRole("button", { name: "Output", exact: true }),
            )
            await output.getByLabel("Page selection", { exact: true }).fill("")
            await output.getByLabel("Output page actions", { exact: true }).click()
            const button = output.getByRole("button", { name: "Blank after this", exact: true })
            const insets = await button.evaluate((element) => {
              const range = document.createRange()
              range.selectNodeContents(element)
              const label = range.getBoundingClientRect(),
                box = element.getBoundingClientRect()
              return {
                start: label.left - box.left,
                end: box.right - label.right,
                font: parseFloat(getComputedStyle(element).fontSize),
              }
            })
            assert.ok(insets.start >= insets.font * 0.7 && insets.end >= insets.font * 0.7, JSON.stringify(insets))
            await page.keyboard.press("Escape")
            await selectPane(page.locator(".mobile-workspace-tabs").getByRole("button", { name: "Input", exact: true }))
          }
      } finally {
        await browser.close()
      }
    }
  },
)
