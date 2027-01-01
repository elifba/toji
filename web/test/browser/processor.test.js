// Checks worker ownership, failure recovery, and immutable page and style reuse.

import { engines, launch } from "../support/browsers.js"
import assert from "node:assert/strict"
import test from "node:test"
import { crc32, deflateSync } from "node:zlib"
import { chromium } from "playwright"
import { createServer } from "vite"
import { serve } from "../support/server.ts"
import { fixture, trackWorkers } from "../support/browser.js"

const pngChunk = (name, payload) => {
  const bytes = Buffer.alloc(payload.length + 12)
  bytes.writeUInt32BE(payload.length)
  bytes.write(name, 4)
  payload.copy(bytes, 8)
  bytes.writeUInt32BE(crc32(bytes.subarray(4, -4)), bytes.length - 4)
  return bytes
}

test(
  "Recipe workers inspect display metadata and retain editing intent through resolution and recovery",
  { timeout: 60000 },
  async () => {
    const server = await serve()
    const browser = await launch(chromium)
    try {
      const page = await browser.newPage()
      await page.goto(server.resolvedUrls.local[0])
      const result = await page.evaluate(
        async (bytes) => {
          const { Processor } = await import("/src/processor.ts")
          const { openPDF } = await import("/src/renderer.ts")
          const { metadata, cover } = await import("/src/pdf.ts")
          const processor = new Processor()
          let task
          try {
            const original = await processor.run(new Uint8Array(bytes), 1)
            const set = original.description.profileSets.find((candidate) => candidate.profiles.length > 1)
            const profile = set.profiles[1]
            const parameter = Object.keys(profile.overrides)[0]
            const record = {
              version: 1,
              metadata: { title: "Collected & styled pages", coverPage: 2 },
              inputs: { book: { ...original.reference, title: "Saved book", xmp: { "dc:creator": "Fixture author" } } },
              sources: {
                styled: {
                  input: "book",
                  profiles: [{ set: set.id, id: profile.id }],
                  overrides: [{ id: parameter, value: profile.overrides[parameter] }],
                },
              },
              parts: [{ pages: [{ source: "styled", pages: "all" }], copies: 1, front: false }],
            }
            const text = JSON.stringify(record)
            const inspection = await processor.open(new Uint8Array(bytes), 2, { recipe: text, input: "book" })
            if (
              "bytes" in inspection ||
              JSON.stringify(inspection.description) !== JSON.stringify(original.description) ||
              JSON.stringify(inspection.reference) !== JSON.stringify(original.reference) ||
              JSON.stringify(inspection.check.reference) !== JSON.stringify(original.reference)
            )
              throw new Error("Opening must return metadata and assessment from the same Input without PDF bytes.")
            const definitions = await processor.inspect(text, 2)
            const inputs = [{ id: "book", bytes: new Uint8Array(bytes) }]
            const resolved = await processor.resolve(text, inputs, 3)
            const invalid = structuredClone(record)
            invalid.parts[0].pages = [{ source: "styled", page: 999 }]
            let failure
            try {
              await processor.resolve(JSON.stringify(invalid), inputs, 4)
            } catch (error) {
              failure = error.failure.record
            }
            const recovered = await processor.resolve(text, inputs, 5)
            const pdf = await processor.compose(recovered.plan, inputs, 6)
            task = await openPDF(new Uint8Array(pdf.bytes))
            const opened = await task.promise
            const { info, description } = await processor.open(new Uint8Array(pdf.bytes), 6)
            const identity = metadata(info, "output.pdf", description.pageCount)
            const image = await cover(opened, identity.coverPage)
            const pending = processor.resolve(text, inputs, 7).catch((error) => error.name)
            processor.cancel()
            const cancelled = await pending
            const after = await processor.resolve(text, inputs, 8)
            return {
              definitions,
              expectedDefinitions: record.inputs,
              resolved,
              recovered,
              after,
              failure,
              cancelled,
              expectedIntent: { styled: { profiles: { [set.id]: profile.id }, edits: [parameter] } },
              title: identity.title,
              coverPage: identity.coverPage,
              png: image.startsWith("data:image/png;base64,"),
              pages: pdf.description.pageCount,
            }
          } finally {
            processor.dispose()
            await task?.destroy()
          }
        },
        [...fixture({ grouped: true, profileCount: 2, family: "fixture", count: 3 })],
      )
      assert.deepEqual(result.definitions, result.expectedDefinitions)
      assert.deepEqual(result.resolved.intent, result.expectedIntent)
      assert.deepEqual(result.recovered, result.resolved)
      assert.deepEqual(result.after, result.resolved)
      assert.equal(result.failure.location, "/parts/0/pages/0")
      assert.equal(result.cancelled, "AbortError")
      assert.equal(result.title, "Collected & styled pages")
      assert.equal(result.coverPage, 2)
      assert.equal(result.png, true)
      assert.equal(result.pages, 3)
    } finally {
      await browser.close()
    }
  },
)

test(
  "WASM rejects malformed semantic metadata and preserves demo families through composition",
  { timeout: 60000 },
  async () => {
    const server = await serve()
    const browser = await launch(chromium)
    try {
      const page = await browser.newPage()
      await page.goto(server.resolvedUrls.local[0])
      const result = await page.evaluate(
        async (malformed) => {
          const { Processor } = await import("/src/processor.ts")
          const processor = new Processor()
          try {
            let failure
            try {
              await processor.run(new Uint8Array(malformed), 1)
            } catch (error) {
              failure = error.failure?.record?.code
            }
            const bytes = new Uint8Array(await (await fetch("/dolor.pdf")).arrayBuffer())
            const input = (await processor.run(bytes, 2)).description
            const output = (
              await processor.compose(
                {
                  version: 1,
                  sources: { a: { input: "demo", overrides: {} }, b: { input: "demo", overrides: {} } },
                  parts: [
                    {
                      copies: 1,
                      front: false,
                      pages: [
                        { source: "a", page: 2 },
                        { source: "b", page: 2 },
                      ],
                    },
                  ],
                },
                [{ id: "demo", bytes }],
                3,
              )
            ).description
            return {
              failure,
              parameters: Object.values(input.parameters).map(({ parameter }) => [parameter.family, parameter.key]),
              profiles: input.profileSets.map((set) => set.family),
              output: Object.entries(output.parameters).map(([id, { parameter }]) => [
                id,
                parameter.family,
                parameter.key,
              ]),
              sets: output.profileSets.map((set) => set.family),
            }
          } finally {
            processor.dispose()
          }
        },
        [...fixture({ family: ["invalid"] })],
      )
      assert.equal(result.failure, "invalid-contract")
      assert.equal(result.parameters.length, 39)
      assert.ok(result.parameters.every(([family, key]) => family === "kata" && typeof key === "string" && key.length))
      assert.ok(result.profiles.every((family) => family === "kata"))
      assert.ok(result.output.every(([id, family, key]) => family === "kata" && key !== id))
      assert.equal(new Set(result.output.map(([id]) => id)).size, result.output.length)
      assert.ok(
        new Set(result.output.map(([, , key]) => key)).size < result.output.length,
        "Independent parameters retain repeated semantic keys",
      )
      assert.deepEqual(result.sets, ["kata", "kata"])
    } finally {
      await browser.close()
    }
  },
)

test("Processor failures remain recoverable in Chromium and WebKit", { timeout: 60000 }, async () => {
  const server = await serve()
  for (const engine of engines) {
    const browser = await launch(engine, { channel: engine === chromium ? process.env.PLAYWRIGHT_CHANNEL : undefined })
    try {
      const page = await browser.newPage()
      await page.goto(server.resolvedUrls.local[0])
      const result = await page.evaluate(
        async (buffer) => {
          const { Processor } = await import("/src/processor.ts")
          const processor = new Processor()
          const bytes = Uint8Array.from(buffer)
          try {
            const failures = []
            for (const [input, changes] of [
              [bytes.with(0, 0), undefined],
              [bytes, { overrides: { "guides-stroke-opacity": 2 }, reset: [] }],
            ]) {
              try {
                await processor.run(input, failures.length, changes)
              } catch (error) {
                failures.push(error.failure)
              }
            }
            const edited = await processor.run(bytes, 3, { overrides: { "guides-stroke-opacity": 0.65 }, reset: [] })
            return {
              failures: failures.map((failure) => [failure.kind, failure.record?.code ?? failure.message]),
              pages: edited.description.pageCount,
              opacity: edited.description.parameters["guides-stroke-opacity"].parameter.value,
            }
          } finally {
            processor.dispose()
          }
        },
        [...fixture({ count: 3 })],
      )
      assert.deepEqual(
        result,
        {
          failures: [
            ["processor", "pdf-syntax"],
            ["processor", "invalid-request"],
          ],
          pages: 3,
          opacity: 0.65,
        },
        engine.name(),
      )
    } finally {
      await browser.close()
    }
  }
})

function wasm(instance) {
  let opened = false
  let failOperation = false
  // oxlint-disable-next-line unicorn/consistent-function-scoping -- Serialized by Playwright.
  const encode = (value) => new TextEncoder().encode(JSON.stringify(value))
  // oxlint-disable-next-line unicorn/consistent-function-scoping -- Serialized by Playwright.
  const fail = (status, failure) => {
    const error = new Error(failure.kind === "processor" ? failure.record.message : failure.message)
    error.name = "ProcessorError"
    error.status = status
    error.failure = failure
    throw error
  }
  return {
    read(bytes) {
      if (opened) fail(2, { kind: "host", message: "Document remains open." })
      opened = true
      failOperation = bytes[0] === 1
      return 1
    },
    describe() {
      if (failOperation) fail(1, { kind: "processor", record: { code: "pdf-syntax", message: "Processing failed." } })
      return encode({ version: 1, pageCount: 1, pages: [{}], parameters: {} })
    },
    preview() {
      if (failOperation) fail(1, { kind: "processor", record: { code: "pdf-syntax", message: "Processing failed." } })
      return Uint8Array.of(7)
    },
    reference() {
      return encode({ sha256: "0".repeat(64), pageCount: 1 })
    },
    close() {
      if (instance === 1) fail(2, { kind: "host", message: "Close failed." })
      opened = false
    },
    clearInputs() {},
    destroy() {},
  }
}

test("Processor workers pin their module and recover from failed document cleanup", { timeout: 30000 }, async () => {
  let unexpected = false
  const server = await createServer({
    server: { port: 0, host: "127.0.0.1" },
    plugins: [
      {
        name: "processor-failures",
        configureServer(value) {
          value.middlewares.use((request, response, next) => {
            if (!["/processor.mjs", "/unexpected.mjs"].includes(request.url)) return next()
            response.setHeader("Content-Type", "text/javascript")
            if (request.url === "/unexpected.mjs") {
              unexpected = true
              response.end('throw new Error("Unexpected processor module.")')
            } else response.end(`let instances = 0; export default () => (${wasm.toString()})(++instances);`)
          })
        },
      },
    ],
  })
  let browser
  try {
    await server.listen()
    browser = await launch(chromium, { channel: process.env.PLAYWRIGHT_CHANNEL || undefined })
    const page = await browser.newPage()
    await page.addInitScript(() => {
      const Original = Worker
      window.Worker = class extends Original {
        postMessage(message, options) {
          super.postMessage({ ...message, moduleUrl: window.workerModuleUrl }, options)
        }
      }
    })
    await page.goto(server.resolvedUrls.local[0])
    const results = await page.evaluate(async () => {
      const { Processor } = await import("/src/processor.ts")
      const replies = []
      for (const [flag, path, preview] of [
        [0, "processor.mjs"],
        [1, "processor.mjs"],
        [0, "unexpected.mjs"],
        [0, "processor.mjs", true],
        [1, "processor.mjs", true],
        [0, "unexpected.mjs", true],
      ]) {
        window.workerModuleUrl = new URL(path, location.href).href
        const processor = new Processor()
        const run = async (value, revision) => {
          try {
            if (preview) return { image: [...new Uint8Array(await processor.preview(Uint8Array.of(value), 0))] }
            const result = await processor.run(Uint8Array.of(value), revision)
            return { bytes: [...new Uint8Array(result.bytes)], description: result.description }
          } catch (error) {
            return { failure: error.failure ?? { message: error.message } }
          }
        }
        try {
          // A successful preview keeps the document open until the Input changes.
          const initial = preview && !flag ? await run(0, 0) : undefined
          replies.push({ flag, preview, initial, first: await run(flag, 1), retry: await run(0, 2) })
        } finally {
          processor.dispose()
        }
      }
      return replies
    })
    assert.equal(unexpected, false, "Request data cannot select the processor module")
    for (const { flag, preview, initial, first, retry } of results) {
      if (preview && !flag) assert.deepEqual(initial, { image: [7] })
      assert.deepEqual(first, {
        failure: flag
          ? { kind: "processor", record: { code: "pdf-syntax", message: "Processing failed." } }
          : { kind: "host", message: "Close failed." },
      })
      assert.deepEqual(
        retry,
        preview
          ? { image: [7] }
          : { bytes: [0], description: { version: 1, pageCount: 1, pages: [{}], parameters: {} } },
      )
    }
  } finally {
    await browser?.close()
    await server.close()
  }
})

test("Processors bound idle runtimes and reuse immutable page buffers across retries", { timeout: 60000 }, async () => {
  const server = await serve()
  let browser
  try {
    browser = await launch(chromium, { channel: process.env.PLAYWRIGHT_CHANNEL || undefined })
    const page = await browser.newPage()
    await page.addInitScript(trackWorkers)
    await page.addInitScript(() => {
      window.transferred = []
      const post = Worker.prototype.postMessage
      Worker.prototype.postMessage = function (message, transfers) {
        if ("bytes" in message) window.transferred.push(message.bytes.byteLength)
        return post.call(this, message, transfers)
      }
    })
    await page.route("**/sample.pdf", (route) =>
      route.fulfill({ contentType: "application/pdf", body: fixture({ count: 40 }) }),
    )
    await page.goto(server.resolvedUrls.local[0])
    const result = await page.evaluate(async () => {
      const { Processor } = await import("/src/processor.ts")
      const bytes = new Uint8Array(await (await fetch("/sample.pdf")).arrayBuffer())
      const original = bytes.slice()
      const processors = Array.from({ length: 8 }, () => new Processor())
      // oxlint-disable-next-line unicorn/consistent-function-scoping -- Serialized by Playwright.
      const alive = () => window.workers.filter((w) => w.url.includes("processor.worker") && !w.terminated).length
      const counts = []
      // oxlint-disable-next-line unicorn/consistent-function-scoping -- Serialized by Playwright.
      const equal = (a, b) => a.length === b.length && a.every((value, index) => value === b[index])
      try {
        for (const processor of processors) {
          await processor.run(bytes, 1)
          counts.push(alive())
        }
        const pair = await Promise.all(processors.slice(0, 2).map((processor) => processor.run(bytes, 2)))
        const concurrent = pair.every((reply) => reply.description.pageCount === 40)
        const processor = processors[0]
        const changes = { overrides: {}, reset: [], buffer: { input: "sample", pages: [0, 2] } }
        const first = await processor.run(bytes, 3, changes)
        const cached = await processor.run(bytes, 4, changes)
        const transfers = window.transferred.slice(-2)
        let failed = false
        try {
          await processor.run(bytes, 5, { ...changes, buffer: { input: "sample", pages: [] } })
        } catch {
          failed = true
        }
        const retry = await processor.run(bytes, 6, changes)
        const retryTransfer = window.transferred.at(-1)
        const pending = processor.run(bytes, 7, changes).catch((error) => error.name)
        const other = processors[1].run(bytes, 8)
        processor.cancel()
        const cancelled = await pending
        const independent = (await other).description.pageCount
        const reopened = await processor.run(bytes, 9, changes)
        return {
          counts,
          concurrent,
          transfers,
          retryTransfer,
          size: bytes.length,
          failed,
          equal: [cached, retry, reopened].every((reply) =>
            equal(new Uint8Array(first.bytes), new Uint8Array(reply.bytes)),
          ),
          immutable: equal(bytes, original),
          cancelled,
          independent,
        }
      } finally {
        for (const processor of processors) processor.dispose()
      }
    })
    assert.deepEqual(result.counts, Array(8).fill(1))
    assert.equal(result.concurrent, true)
    assert.deepEqual(result.transfers, [result.size, 0])
    assert.equal(result.retryTransfer, result.size)
    assert.equal(result.failed, true)
    assert.equal(result.equal, true)
    assert.equal(result.immutable, true)
    assert.equal(result.cancelled, "AbortError")
    assert.equal(result.independent, 40)
    assert.equal(await page.evaluate(() => window.workers.every((w) => w.terminated)), true)
  } finally {
    await browser?.close()
  }
})

test("Style updates combine resets with overrides and preserve their immutable Input", { timeout: 30000 }, async () => {
  const server = await serve()
  let browser
  try {
    browser = await launch(chromium, { channel: process.env.PLAYWRIGHT_CHANNEL || undefined })
    const page = await browser.newPage()
    await page.route("**/sample.pdf", (route) =>
      route.fulfill({ contentType: "application/pdf", body: fixture({ count: 3 }) }),
    )
    await page.goto(server.resolvedUrls.local[0])
    const result = await page.evaluate(async () => {
      const { Processor } = await import("/src/processor.ts")
      const processor = new Processor()
      const bytes = new Uint8Array(await (await fetch("/sample.pdf")).arrayBuffer())
      try {
        const saved = await processor.run(bytes, 1, {
          overrides: { "guides-stroke-color": "#123456", "guides-stroke-opacity": 0.7 },
          reset: [],
        })
        const input = new Uint8Array(saved.bytes)
        const original = input.slice()
        const changes = {
          overrides: { "guides-stroke-color": "#ABCDEF", "guides-stroke-width": 0.4 },
          reset: ["guides-stroke-color", "guides-stroke-opacity"],
        }
        const changed = await processor.run(input, 2, changes)
        const repeated = await processor.run(input, 3, changes)
        new Uint8Array(repeated.bytes).fill(0)
        repeated.description.parameters["guides-stroke-color"].parameter.value = "#000000"
        const cached = await processor.run(input, 4, changes)
        const unchanged = await processor.run(new Uint8Array(changed.bytes), 5, {
          overrides: { "guides-stroke-color": "#ABCDEF" },
          reset: ["guides-stroke-color"],
        })
        let failure
        try {
          await processor.run(input, 6, { ...changes, reset: ["unknown"] })
        } catch (error) {
          failure = error.failure
        }
        const retry = await processor.run(input, 7, changes)
        const subset = await processor.run(input, 8, {
          ...changes,
          buffer: { input: "styled", pages: [0, 2] },
        })
        const reusedSubset = await processor.run(input, 9, {
          ...changes,
          buffer: { input: "styled", pages: [0, 2] },
        })
        const full = await processor.run(input, 10, changes)
        const tampered = input.slice()
        tampered[0] = 0
        let rejected = false
        try {
          await processor.run(tampered, 11, changes)
        } catch (error) {
          rejected = error.failure?.record?.code === "pdf-syntax"
        }
        const target = new Uint8Array(changed.bytes)
        return {
          parameters: cached.description.parameters,
          immutable: input.every((value, index) => value === original[index]),
          identical: [cached, unchanged, retry].every((reply) => {
            const candidate = new Uint8Array(reply.bytes)
            return candidate.length === target.length && candidate.every((value, index) => value === target[index])
          }),
          failure,
          rejected,
          pageCounts: [subset, reusedSubset, full].map((reply) => reply.description.pageCount),
        }
      } finally {
        processor.dispose()
      }
    })
    assert.equal(result.parameters["guides-stroke-color"].parameter.value, "#ABCDEF")
    assert.equal(result.parameters["guides-stroke-width"].parameter.value, 0.4)
    assert.equal(Object.hasOwn(result.parameters["guides-stroke-opacity"].parameter, "value"), false)
    assert.equal(result.immutable, true)
    assert.equal(result.identical, true)
    assert.equal(result.failure.kind, "processor")
    assert.equal(result.failure.record.code, "invalid-request")
    assert.equal(result.rejected, true)
    assert.deepEqual(result.pageCounts, [2, 2, 3])
  } finally {
    await browser?.close()
  }
})

test("Style and extraction reuse stay with the original Input", async () => {
  const server = await serve()
  const browser = await launch(chromium)
  try {
    const page = await browser.newPage()
    await page.route("**/small.pdf", (route) => route.fulfill({ body: fixture({ count: 2 }) }))
    await page.route("**/large.pdf", (route) =>
      route.fulfill({ body: fixture({ count: 3, xmp: "<x>" + " ".repeat(16 * 1024 * 1024) + "</x>" }) }),
    )
    await page.goto(server.resolvedUrls.local[0])
    const result = await page.evaluate(async () => {
      const { Processor } = await import("/src/processor.ts")
      const processor = new Processor()
      try {
        const small = new Uint8Array(await (await fetch("/small.pdf")).arrayBuffer())
        const large = new Uint8Array(await (await fetch("/large.pdf")).arrayBuffer())
        const changes = { overrides: { "guides-stroke-width": 0.4 }, reset: [] }
        await processor.run(small, 1, changes)
        await processor.open(large, 2)
        const styled = await processor.run(large, 3, changes)
        const subset = { overrides: {}, reset: [], buffer: { input: "book", pages: [2] } }
        await processor.run(large, 4, subset)
        let failure
        try {
          await processor.run(small, 5, subset)
        } catch (error) {
          failure = error.failure.record.code
        }
        return { count: styled.description.pageCount, failure }
      } finally {
        processor.dispose()
      }
    })
    assert.deepEqual(result, { count: 3, failure: "invalid-request" })
  } finally {
    await browser.close()
  }
})

test("Composition reuse preserves bytes, Provenance, and exact Input bindings", { timeout: 30000 }, async () => {
  const server = await serve()
  let browser
  try {
    browser = await launch(chromium, { channel: process.env.PLAYWRIGHT_CHANNEL || undefined })
    const page = await browser.newPage()
    await page.route("**/sample.pdf", (route) =>
      route.fulfill({ contentType: "application/pdf", body: fixture({ count: 3 }) }),
    )
    await page.goto(server.resolvedUrls.local[0])
    const result = await page.evaluate(async () => {
      const { Processor } = await import("/src/processor.ts")
      const processor = new Processor()
      const bytes = new Uint8Array(await (await fetch("/sample.pdf")).arrayBuffer())
      const request = {
        version: 1,
        sources: { book: { input: "input", overrides: { "guides-stroke-width": 0.04 } } },
        parts: [
          {
            pages: [
              { source: "book", page: 0 },
              { source: "book", page: 2 },
            ],
            copies: 1,
            front: false,
          },
        ],
      }
      const run = (id, buffer, revision) => processor.compose(request, [{ id, bytes: buffer }], revision)
      try {
        await processor.run(bytes, 0)
        const first = await run("input", bytes, 1)
        const second = await run("input", bytes, 2)
        new Uint8Array(second.bytes).fill(0)
        second.provenance.pages[0].page = 99
        const reused = await run("input", bytes, 3)
        const failures = []
        for (const [id, candidate] of [
          ["other", bytes],
          ["input", bytes.with(0, 0)],
        ]) {
          try {
            await run(id, candidate, 4)
          } catch (error) {
            failures.push(error.failure.record.code)
          }
        }
        const retry = await run("input", bytes, 5)
        return {
          identical: [reused, retry].every((reply) =>
            new Uint8Array(reply.bytes).every((value, index) => value === new Uint8Array(first.bytes)[index]),
          ),
          provenance: reused.provenance,
          failures,
          count: reused.description.pageCount,
        }
      } finally {
        processor.dispose()
      }
    })
    assert.equal(result.identical, true)
    assert.equal(result.count, 2)
    assert.deepEqual(result.provenance.pages, [
      { source: "book", page: 0, part: 0, copy: 0 },
      { source: "book", page: 2, part: 0, copy: 0 },
    ])
    assert.deepEqual(result.failures, ["invalid-request", "pdf-syntax"])
  } finally {
    await browser?.close()
  }
})

test(
  "Distinct PNG requests transfer an immutable Input once and clear reuse after replacement, failure, and eviction",
  { timeout: 60000 },
  async () => {
    const count = 32
    const header = Buffer.from([0, 0, 0, 1, 0, 0, 0, 1, 8, 2, 0, 0, 0])
    const pngs = Array.from({ length: count }, (_, index) =>
      Buffer.concat([
        Buffer.from("89504e470d0a1a0a", "hex"),
        pngChunk("IHDR", header),
        pngChunk("IDAT", deflateSync(Buffer.from([0, index, 255 - index, 40]))),
        pngChunk("IEND", Buffer.alloc(0)),
      ]),
    )
    const bytes = fixture({
      prepared: false,
      count,
      preview: pngs,
      metadata: Array.from({ length: count }, (_, index) => ({ preview: `preview${index || ""}.png` })),
    })
    const replacement = fixture({ prepared: false, count: 1 })
    const server = await serve()
    const browser = await launch(chromium)
    try {
      const page = await browser.newPage()
      await page.addInitScript(() => {
        window.previewTransfers = []
        const post = Worker.prototype.postMessage
        Worker.prototype.postMessage = function (message, transfers) {
          if (message.preview) window.previewTransfers.push(message.preview.bytes.byteLength)
          return post.call(this, message, transfers)
        }
      })
      await page.route("**/previews.pdf", (route) => route.fulfill({ contentType: "application/pdf", body: bytes }))
      await page.route("**/replacement.pdf", (route) =>
        route.fulfill({ contentType: "application/pdf", body: replacement }),
      )
      await page.goto(server.resolvedUrls.local[0])
      const result = await page.evaluate(async (pageCount) => {
        const { Processor } = await import("/src/processor.ts")
        const processor = new Processor()
        const input = new Uint8Array(await (await fetch("/previews.pdf")).arrayBuffer())
        const otherInput = new Uint8Array(await (await fetch("/replacement.pdf")).arrayBuffer())
        const images = []
        try {
          for (let index = 0; index < pageCount; index++)
            images.push([...new Uint8Array(await processor.preview(input, index))])
          const initial = window.previewTransfers.slice()
          const empty = (await processor.preview(otherInput, 0)).byteLength
          const restored = [...new Uint8Array(await processor.preview(input, 1))]
          let failure
          try {
            await processor.preview(input, pageCount)
          } catch (error) {
            failure = error.failure.record.code
          }
          await processor.preview(input, 0)
          const retry = window.previewTransfers.at(-1)
          const other = new Processor()
          await other.run(otherInput, 1)
          await processor.preview(input, 0)
          const evicted = window.previewTransfers.at(-1)
          other.dispose()
          processor.dispose()
          await processor.preview(input, 0)
          return {
            images,
            initial,
            empty,
            restored,
            failure,
            retry,
            evicted,
            disposed: window.previewTransfers.at(-1),
            size: input.length,
          }
        } finally {
          processor.dispose()
        }
      }, count)
      assert.deepEqual(result.initial, [result.size, ...Array(count - 1).fill(0)])
      assert.ok(result.images.every((image, index) => Buffer.from(image).equals(pngs[index])))
      assert.deepEqual(result.restored, [...pngs[1]])
      assert.equal(result.empty, 0)
      assert.equal(result.failure, "invalid-request")
      assert.equal(result.retry, result.size)
      assert.equal(result.evicted, result.size)
      assert.equal(result.disposed, result.size)
    } finally {
      await browser.close()
    }
  },
)

test("Processor recovers from uncaught worker error and messageerror events", { timeout: 60000 }, async () => {
  const server = await serve()
  const browser = await launch(chromium)
  try {
    const page = await browser.newPage()
    await page.addInitScript(() => {
      window.workerEvents = []
      const Original = Worker
      window.Worker = class extends Original {
        constructor(url, options) {
          super(url, options)
          window.lastWorker = this
        }
        postMessage(message, transfers) {
          const eventName = window.workerEvents.shift()
          if (eventName) {
            queueMicrotask(() => {
              this.dispatchEvent(
                eventName === "error"
                  ? new ErrorEvent("error", { message: "Simulated crash", cancelable: true })
                  : new MessageEvent("messageerror"),
              )
            })
            return
          }
          return super.postMessage(message, transfers)
        }
      }
    })
    await page.goto(server.resolvedUrls.local[0])
    const result = await page.evaluate(
      async (bytes) => {
        const { Processor } = await import("/src/processor.ts")
        const processor = new Processor()
        const input = new Uint8Array(bytes)
        try {
          window.workerEvents.push("error", "messageerror")
          const errors = []
          for (const revision of [1, 2]) {
            try {
              await processor.run(input, revision)
            } catch (error) {
              errors.push(error.message)
            }
          }
          const recovered = await processor.run(input, 3)
          return { errors, pageCount: recovered.description.pageCount }
        } finally {
          processor.dispose()
        }
      },
      [...fixture({ prepared: false, count: 2 })],
    )
    assert.deepEqual(result.errors, [
      "PDF processing failed. Reload Toji and try again.",
      "PDF processing returned an unreadable result. Try the action again.",
    ])
    assert.equal(result.pageCount, 2)
  } finally {
    await browser.close()
  }
})

test(
  "Processor recovers preview state after dispose, accepts unaligned slices, and clears partial extracts",
  { timeout: 30000 },
  async () => {
    const server = await serve()
    let browser
    try {
      browser = await launch(chromium, { channel: process.env.PLAYWRIGHT_CHANNEL || undefined })
      const pngs = Array.from({ length: 3 }, (_, index) =>
        Buffer.concat([
          Buffer.from("89504e470d0a1a0a", "hex"),
          pngChunk("IHDR", Buffer.from([0, 0, 0, 1, 0, 0, 0, 1, 8, 2, 0, 0, 0])),
          pngChunk("IDAT", deflateSync(Buffer.from([0, index, 255 - index, 40]))),
          pngChunk("IEND", Buffer.alloc(0)),
        ]),
      )
      const body = fixture({
        count: 3,
        preview: pngs,
        metadata: Array.from({ length: 3 }, (_, index) => ({ preview: `preview${index || ""}.png` })),
      })
      const page = await browser.newPage()
      await page.route("**/sample.pdf", (route) => route.fulfill({ contentType: "application/pdf", body }))
      await page.goto(server.resolvedUrls.local[0])
      const result = await page.evaluate(async () => {
        const { Processor } = await import("/src/processor.ts")
        const bytes = new Uint8Array(await (await fetch("/sample.pdf")).arrayBuffer())
        const processor = new Processor()
        const peer = new Processor()
        try {
          const abortedPreview = processor.preview(bytes, 0)
          processor.dispose()
          let abortName = ""
          try {
            await abortedPreview
          } catch (error) {
            abortName = error instanceof Error ? error.name : ""
          }
          const firstPreview = await processor.preview(bytes, 0)
          await peer.run(bytes, 1)
          const afterEviction = await processor.preview(bytes, 1)

          const backing = new Uint8Array(bytes.byteLength + 5)
          backing.set(bytes, 3)
          const unaligned = backing.subarray(3, 3 + bytes.byteLength)
          const firstUnaligned = await processor.run(unaligned, 2)
          const secondUnaligned = await processor.run(unaligned, 3, { overrides: {}, reset: [] })
          const unalignedPreview = await processor.preview(unaligned, 2)

          const partial = await processor.run(bytes, 4, {
            overrides: {},
            reset: [],
            buffer: { input: "book", pages: [0] },
          })
          const full = await processor.run(bytes, 5)
          const thirdPreview = await processor.preview(bytes, 2)
          return {
            abortName,
            firstPreview: firstPreview.byteLength,
            afterEviction: afterEviction.byteLength,
            firstCount: firstUnaligned.description.pageCount,
            secondCount: secondUnaligned.description.pageCount,
            unalignedPreview: unalignedPreview.byteLength,
            partialCount: partial.description.pageCount,
            fullCount: full.description.pageCount,
            thirdPreview: thirdPreview.byteLength,
          }
        } finally {
          peer.dispose()
          processor.dispose()
        }
      })
      assert.equal(result.abortName, "AbortError")
      assert.ok(result.firstPreview > 0)
      assert.ok(result.afterEviction > 0)
      assert.equal(result.firstCount, 3)
      assert.equal(result.secondCount, 3)
      assert.ok(result.unalignedPreview > 0)
      assert.equal(result.partialCount, 1)
      assert.equal(result.fullCount, 3)
      assert.ok(result.thirdPreview > 0)
    } finally {
      await browser.close()
    }
  },
)

test(
  "Kept-open Input handle supports repeated style edits and recentDescribe survives compose",
  { timeout: 60000 },
  async () => {
    const server = await serve()
    const browser = await launch(chromium)
    try {
      const page = await browser.newPage()
      await page.goto(server.resolvedUrls.local[0])
      const result = await page.evaluate(async () => {
        const { Processor } = await import("/src/processor.ts")
        const bytes = new Uint8Array(await (await fetch("/dolor.pdf")).arrayBuffer())
        const processor = new Processor()
        try {
          const opened = await processor.open(bytes, 1)
          const allIds = Object.keys(opened.description.parameters)
          const prof = opened.description.profileSets[0].profiles.find((p) => p.id === "inkjet")
          const alt = opened.description.profileSets[0].profiles.find((p) => p.id !== "inkjet")
          const [sampleKey] = Object.keys(prof.overrides)
          const first = await processor.run(bytes, 2, {
            overrides: prof.overrides,
            reset: allIds,
          })
          const second = await processor.run(bytes, 3, {
            overrides: alt.overrides,
            reset: allIds,
          })
          const unchanged = await processor.run(bytes, 4, { overrides: {}, reset: [] })
          const composed = await processor.compose(
            {
              version: 1,
              sources: { book: { input: "input", overrides: prof.overrides } },
              parts: [{ pages: [{ source: "book", page: 1 }], copies: 1, front: false }],
            },
            [{ id: "input", bytes }],
            5,
          )
          return {
            openedCount: opened.description.pageCount,
            matchesFirst: first.description.parameters[sampleKey]?.parameter?.value === prof.overrides[sampleKey],
            matchesSecond: second.description.parameters[sampleKey]?.parameter?.value === alt.overrides[sampleKey],
            unchangedCount: unchanged.description.pageCount,
            unchangedBytes:
              unchanged.bytes.byteLength === bytes.length &&
              new Uint8Array(unchanged.bytes).every((b, i) => b === bytes[i]),
            composedCount: composed.description.pageCount,
            matchesComposed:
              (composed.description.parameters[`s0:${sampleKey}`] ?? composed.description.parameters[sampleKey])
                ?.parameter?.value === prof.overrides[sampleKey],
          }
        } finally {
          processor.dispose()
        }
      })
      assert.deepEqual(result, {
        openedCount: 4,
        matchesFirst: true,
        matchesSecond: true,
        unchangedCount: 4,
        unchangedBytes: true,
        composedCount: 1,
        matchesComposed: true,
      })
    } finally {
      await browser.close()
    }
  },
)

function largeBufferWasm(state) {
  // oxlint-disable-next-line unicorn/consistent-function-scoping -- Serialized by Playwright.
  const encode = (value) => new TextEncoder().encode(JSON.stringify(value))
  // oxlint-disable-next-line unicorn/consistent-function-scoping -- Serialized by Playwright.
  const fail = (status, failure) => {
    const error = new Error(failure.kind === "processor" ? failure.record.message : failure.message)
    error.name = "ProcessorError"
    error.status = status
    error.failure = failure
    throw error
  }
  const big = new Uint8Array(17 * 1024 * 1024)
  big[0] = 0x25
  const desc = { version: 1, pageCount: 1, pages: [{}], parameters: {} }
  let active = false
  let last = new Uint8Array(0)
  return {
    read(bytes) {
      state.reads.push(bytes.length)
      if (bytes.length === 0) fail(1, { kind: "processor", record: { code: "pdf-syntax", message: "Empty input." } })
      active = true
      last = bytes
      return 1
    },
    extract() {
      state.extracts++
      return big.slice()
    },
    style() {
      state.styles++
      return big.slice()
    },
    describe() {
      if (last[0] === 9) fail(1, { kind: "processor", record: { code: "pdf-syntax", message: "Clean error." } })
      return encode(desc)
    },
    inspect() {
      return encode({ sizes: [{ width: 210, height: 297 }], outline: [] })
    },
    recentDescribe() {
      return encode(desc)
    },
    reference() {
      return encode({ sha256: "0".repeat(64), pageCount: 1 })
    },
    close() {
      active = false
    },
    clearInputs() {},
    destroy() {
      state.destroys++
      active = false
    },
    get active() {
      return active
    },
  }
}

test(
  "Processor preserves WASM across clean status-1 errors and reuses uncached >16 MiB buffers safely",
  { timeout: 30000 },
  async () => {
    const server = await createServer({
      server: { port: 0, host: "127.0.0.1" },
      plugins: [
        {
          name: "large-buffer-and-clean-error",
          configureServer(value) {
            value.middlewares.use((request, response, next) => {
              if (request.url !== "/processor.mjs") return next()
              response.setHeader("Content-Type", "text/javascript")
              response.end(`
                let instances = 0;
                const state = { reads: [], extracts: 0, styles: 0, destroys: 0 };
                export default () => {
                  instances++;
                  const mod = (${largeBufferWasm.toString()})(state);
                  const origDesc = mod.describe;
                  mod.describe = () => {
                    const out = origDesc();
                    if (state.extracts === 0 && state.reads.length === 2) {
                      return new TextEncoder().encode(JSON.stringify({
                        version: 1,
                        pageCount: instances,
                        pages: [{}],
                        parameters: {},
                      }));
                    }
                    return out;
                  };
                  const origRef = mod.reference;
                  mod.reference = () => origRef();
                  const origRecent = mod.recentDescribe;
                  mod.recentDescribe = () => new TextEncoder().encode(JSON.stringify({
                    version: 1,
                    pageCount: state.extracts * 100 + state.styles * 10 + state.reads.filter((n) => n === 0).length,
                    pages: [{}],
                    parameters: {},
                  }));
                  const origExtract = mod.extract;
                  mod.extract = () => origExtract();
                  const origStyle = mod.style;
                  mod.style = () => origStyle();
                  return mod;
                };
              `)
            })
          },
        },
      ],
    })
    let browser
    try {
      await server.listen()
      browser = await launch(chromium, { channel: process.env.PLAYWRIGHT_CHANNEL || undefined })
      const page = await browser.newPage()
      await page.addInitScript(() => {
        const Original = Worker
        window.Worker = class extends Original {
          postMessage(message, options) {
            super.postMessage({ ...message, moduleUrl: new URL("/processor.mjs", location.href).href }, options)
          }
        }
      })
      await page.goto(server.resolvedUrls.local[0])
      const result = await page.evaluate(async () => {
        const { Processor } = await import("/src/processor.ts")
        const processor = new Processor()
        try {
          let errCode = ""
          try {
            await processor.run(Uint8Array.of(9), 1)
          } catch (error) {
            errCode = error.failure?.record?.code ?? error.message
          }
          const okAfterErr = await processor.run(Uint8Array.of(1), 2)
          const input = Uint8Array.of(2, 3, 4)
          const buf = { input: "big", pages: [0] }
          const first = await processor.run(input, 3, { overrides: {}, reset: [], buffer: buf })
          const styled = await processor.run(input, 4, { overrides: { w: 1 }, reset: [], buffer: buf })
          const third = await processor.run(input, 5, { overrides: {}, reset: [], buffer: buf })
          return {
            errCode,
            instancesAfterErr: okAfterErr.description.pageCount,
            firstLen: first.bytes.byteLength,
            styledLen: styled.bytes.byteLength,
            styledStats: styled.description.pageCount,
            thirdLen: third.bytes.byteLength,
          }
        } finally {
          processor.dispose()
        }
      })
      assert.deepEqual(result, {
        errCode: "pdf-syntax",
        instancesAfterErr: 1,
        firstLen: 17 * 1024 * 1024,
        styledLen: 17 * 1024 * 1024,
        styledStats: 110,
        thirdLen: 17 * 1024 * 1024,
      })
    } finally {
      await browser?.close()
      await server.close()
    }
  },
)
