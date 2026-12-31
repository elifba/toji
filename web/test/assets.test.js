// Checks package verification and complete asset publication before browser startup.

import assert from "node:assert/strict"
import { createHash } from "node:crypto"
import { copyFileSync, cpSync, mkdtempSync, mkdirSync, readdirSync, rmSync, symlinkSync, writeFileSync } from "node:fs"
import { join, resolve } from "node:path"
import { spawnSync } from "node:child_process"
import test from "node:test"

function uleb(value) {
  const out = []
  let n = value
  do {
    let byte = n & 0x7f
    n >>>= 7
    if (n) byte |= 0x80
    out.push(byte)
  } while (n)
  return out
}

function section(id, body) {
  return [id, ...uleb(body.length), ...body]
}

function nameBytes(text) {
  const encoded = Buffer.from(text, "utf8")
  return [...uleb(encoded.length), ...encoded]
}

function syntheticWasm(functions, tag = "") {
  const typeSection = section(1, [1, 0x60, 0, 0])
  const fnSection = section(3, [...uleb(functions.length), ...functions.map(() => 0)])
  const memSection = section(5, [1, 0, 1])
  const exports = [
    ...nameBytes("memory"),
    2,
    0,
    ...functions.flatMap((name, index) => [...nameBytes(name), 0, ...uleb(index)]),
  ]
  const exportSection = section(7, [...uleb(functions.length + 1), ...exports])
  const codeSection = section(10, [...uleb(functions.length), ...functions.flatMap(() => [2, 0, 0x0b])])
  const custom = tag ? section(0, [...nameBytes("tag"), ...Buffer.from(tag, "utf8")]) : []
  return Buffer.from([
    0,
    0x61,
    0x73,
    0x6d,
    1,
    0,
    0,
    0,
    ...typeSection,
    ...fnSection,
    ...memSection,
    ...exportSection,
    ...codeSection,
    ...custom,
  ])
}

test("Vite verifies Toji packages and publishes complete asset revisions", () => {
  const temporary = resolve("../.local/tmp/web")
  mkdirSync(temporary, { recursive: true })
  const directory = mkdtempSync(join(temporary, "assets-"))
  const packagePath = join(directory, "package")
  const build = () =>
    spawnSync(process.execPath, ["node_modules/vite/bin/vite.js", "build", "--outDir", join(directory, "dist")], {
      encoding: "utf8",
      env: { ...process.env, TOJI_WASM_DIR: packagePath },
      timeout: 30000,
    })
  try {
    let result = build()
    assert.notEqual(result.status, 0)
    assert.match(result.stderr, /Toji WASM package is required/)
    mkdirSync(packagePath)
    for (const name of ["processor.mjs", "processor.wasm"]) writeFileSync(join(packagePath, name), "test")
    writeFileSync(join(packagePath, "provenance.json"), JSON.stringify({ files: {} }))
    result = build()
    assert.notEqual(result.status, 0)
    assert.match(result.stderr, /Toji package digest mismatch/)
    const digest = createHash("sha256").update("test").digest("hex")
    writeFileSync(
      join(packagePath, "provenance.json"),
      JSON.stringify({ files: { "processor.mjs": digest, "processor.wasm": digest } }),
    )
    result = build()
    assert.notEqual(result.status, 0)
    assert.match(result.stderr, /Toji package license notice is required/)
    mkdirSync(join(packagePath, "notices"))
    for (const name of ["toji.txt", "blood.txt", "blood-notices.md", "unicode.txt", "lexer.txt"])
      writeFileSync(join(packagePath, "notices", name), "Test notice.")
    result = build()
    assert.notEqual(result.status, 0)
    assert.match(result.stderr, /invalid processor\.wasm/)
    const writePackage = (wasmBytes) => {
      writeFileSync(join(packagePath, "processor.wasm"), wasmBytes)
      writeFileSync(
        join(packagePath, "provenance.json"),
        JSON.stringify({
          files: {
            "processor.mjs": digest,
            "processor.wasm": createHash("sha256").update(wasmBytes).digest("hex"),
          },
        }),
      )
    }
    const base = [
      "blood_alloc",
      "blood_free",
      "toji_create",
      "toji_destroy",
      "toji_status",
      "toji_copy",
      "toji_read",
      "toji_close",
      "toji_describe",
      "toji_recent_describe",
      "toji_preview",
      "toji_reset",
      "toji_extract",
      "toji_reference",
      "toji_clear_inputs",
      "toji_compose",
      "toji_recipe_inputs",
      "toji_check_recipe_input",
      "toji_resolve_recipe",
    ]
    writePackage(syntheticWasm(base))
    result = build()
    assert.notEqual(result.status, 0)
    assert.match(result.stderr, /Toji WASM package is missing toji_style/)
    writePackage(syntheticWasm([...base, "toji_style"]))
    result = build()
    assert.notEqual(result.status, 0)
    assert.match(result.stderr, /Toji WASM package is missing toji_fingerprint/)
    writePackage(syntheticWasm([...base, "toji_style", "toji_fingerprint"]))
    result = build()
    assert.notEqual(result.status, 0)
    assert.match(result.stderr, /Toji WASM package is missing toji_input/)
    const fullExports = [...base, "toji_style", "toji_fingerprint", "toji_input"]
    const wasmMain = syntheticWasm(fullExports, "main")
    const wasmAlternate = syntheticWasm(fullExports, "alternate")
    writePackage(wasmMain)
    const alternate = `${packagePath}-alternate`
    cpSync(packagePath, alternate, { recursive: true })
    writeFileSync(join(alternate, "processor.wasm"), wasmAlternate)
    writeFileSync(
      join(alternate, "provenance.json"),
      JSON.stringify({
        files: {
          "processor.mjs": digest,
          "processor.wasm": createHash("sha256").update(wasmAlternate).digest("hex"),
        },
      }),
    )
    const project = join(directory, "project")
    mkdirSync(project)
    copyFileSync("../VERSION", join(directory, "VERSION"))
    for (const name of ["vite.config.ts", "package.json", "index.html", "help.html"])
      copyFileSync(name, join(project, name))
    cpSync("public", join(project, "public"), { recursive: true })
    writeFileSync(join(project, "public", "revision.txt"), "first")
    writeFileSync(join(project, "public", "retired.txt"), "first only")
    writeFileSync(join(project, "public", "processor.wasm"), "Unverified public input.")
    writeFileSync(join(project, "public", "provenance.json"), "Unverified public metadata.")
    mkdirSync(join(project, "test", "fixtures"), { recursive: true })
    copyFileSync("test/fixtures/dolor.pdf", join(project, "test", "fixtures", "dolor.pdf"))
    cpSync("test/fixtures/recipe", join(project, "test", "fixtures", "recipe"), { recursive: true })
    cpSync("test/fixtures/toc", join(project, "test", "fixtures", "toc"), { recursive: true })
    mkdirSync(join(project, "node_modules"))
    for (const name of readdirSync("node_modules"))
      if (name !== "pdfjs-dist") symlinkSync(resolve("node_modules", name), join(project, "node_modules", name))
    cpSync("node_modules/pdfjs-dist", join(project, "node_modules", "pdfjs-dist"), { recursive: true })
    writeFileSync(join(project, "node_modules", "pdfjs-dist", "LICENSE"), "First PDF.js test notice.")
    const refreshed = spawnSync(
      process.execPath,
      [
        "--input-type=module",
        "-e",
        `
      import assert from "node:assert/strict";
      import { existsSync, readFileSync, rmSync, statSync, writeFileSync } from "node:fs";
      import { spawn } from "node:child_process";
      import { createServer } from "vite";
      const expectedMain = Buffer.from(${JSON.stringify(wasmMain.toString("base64"))}, "base64");
      const expectedAlternate = Buffer.from(${JSON.stringify(wasmAlternate.toString("base64"))}, "base64");
      const server = await createServer();
      const assets = server.config.publicDir;
      await server.close();
      const identity = statSync(assets).ino;
      writeFileSync(assets + "/obsolete.txt", "Test residue.");
      const next = await createServer();
      await next.close();
      writeFileSync("public/revision.txt", "parallel");
      await Promise.all(Array.from({ length: 3 }, () => new Promise((resolve, reject) => {
        const child = spawn(process.execPath, ["--input-type=module", "-e", 'import assert from "node:assert/strict"; import { readFileSync } from "node:fs"; import { createServer } from "vite"; const expected = Buffer.from(' + JSON.stringify(expectedMain.toString("base64")) + ', "base64"); const server = await createServer(); const assets = server.config.publicDir; await server.close(); assert.equal(JSON.parse(readFileSync(assets + "/manifest.webmanifest")).name, "Toji"); assert.deepEqual(readFileSync(assets + "/processor.wasm"), expected); assert.equal(readFileSync(assets + "/revision.txt", "utf8"), "parallel");'], { stdio: ["ignore", "ignore", "pipe"] });
        let errors = "";
        child.stderr.on("data", (chunk) => errors += chunk);
        child.on("error", reject);
        child.on("exit", (code) => code === 0 ? resolve() : reject(new Error(errors)));
      })));
      writeFileSync("public/revision.txt", "first");
      assert.equal(statSync(assets).ino, identity);
      assert.equal(existsSync(assets + "/obsolete.txt"), false);
      assert.ok(existsSync(assets + "/logo.svg"));
      assert.ok(existsSync(assets + "/processor.wasm"));
      assert.ok(existsSync(assets + "/dolor.pdf"));
      assert.equal(readFileSync(assets + "/notices/alef.txt", "utf8"), readFileSync("node_modules/@elifba/alef/LICENSE", "utf8"));
      assert.equal(readFileSync(assets + "/notices/public-sans.txt", "utf8"), readFileSync("node_modules/@elifba/alef/dist/fonts/public-sans-ofl.txt", "utf8"));
      assert.equal(readFileSync(assets + "/notices/eb-garamond.txt", "utf8"), readFileSync("node_modules/@elifba/alef/dist/fonts/eb-garamond-ofl.txt", "utf8"));
      assert.equal(readFileSync(assets + "/provenance.json", "utf8"), readFileSync(process.env.TOJI_WASM_DIR + "/provenance.json", "utf8"));
      const manifest = JSON.parse(readFileSync(assets + "/manifest.webmanifest", "utf8"));
      assert.equal(manifest.name, "Toji");
      assert.equal(manifest.short_name, "Toji");
      assert.equal(manifest.description, "Select, copy, and arrange PDF pages. Style prepared PDFs on your device.");
      assert.deepEqual(manifest.icons, [
        { src: "icon-192.png", sizes: "192x192", type: "image/png", purpose: "any" },
        { src: "icon-512.png", sizes: "512x512", type: "image/png", purpose: "any maskable" },
      ]);
      assert.match(readFileSync("index.html", "utf8"), /rel="apple-touch-icon" sizes="180x180" href="%BASE_URL%apple-touch-icon.png"/);
      for (const [name, size] of [["apple-touch-icon.png", 180], ["icon-192.png", 192], ["icon-512.png", 512]]) {
        const png = readFileSync(assets + "/" + name);
        assert.equal(png.subarray(1, 4).toString(), "PNG");
        assert.equal(png.readUInt32BE(16), size);
        assert.equal(png.readUInt32BE(20), size);
      }
      const first = await createServer({ server: { host: "127.0.0.1", port: 0 } });
      const originalPackage = process.env.TOJI_WASM_DIR;
      let second;
      let third;
      let fourth;
      try {
        await first.listen();
        const url = first.resolvedUrls.local[0] + "processor.wasm";
        assert.deepEqual(Buffer.from(await (await fetch(url)).arrayBuffer()), expectedMain);
        process.env.TOJI_WASM_DIR += "-alternate";
        second = await createServer({ server: { host: "127.0.0.1", port: 0 } });
        await second.listen();
        assert.deepEqual(Buffer.from(await (await fetch(second.resolvedUrls.local[0] + "processor.wasm")).arrayBuffer()), expectedAlternate);
        assert.deepEqual(Buffer.from(await (await fetch(url)).arrayBuffer()), expectedMain, "A second package cannot replace a running server's WASM");
        process.env.TOJI_WASM_DIR = originalPackage;
        writeFileSync("public/revision.txt", "second");
        rmSync("public/retired.txt");
        writeFileSync("public/added.txt", "second only");
        third = await createServer({ server: { host: "127.0.0.1", port: 0 } });
        await third.listen();
        const previous = first.resolvedUrls.local[0];
        const current = third.resolvedUrls.local[0];
        assert.equal(await (await fetch(current + "revision.txt")).text(), "second");
        assert.equal(await (await fetch(current + "added.txt")).text(), "second only");
        assert.equal(await (await fetch(current + "pdfjs/LICENSE")).text(), "First PDF.js test notice.");
        assert.equal((await fetch(current + "retired.txt", { headers: { Accept: "text/plain" } })).status, 404);
        assert.equal(await (await fetch(previous + "revision.txt")).text(), "first", "A public revision cannot replace a running server's assets");
        assert.equal(await (await fetch(previous + "retired.txt")).text(), "first only");
        assert.equal(await (await fetch(previous + "pdfjs/LICENSE")).text(), "First PDF.js test notice.");
        assert.equal((await fetch(previous + "added.txt", { headers: { Accept: "text/plain" } })).status, 404);
        writeFileSync("node_modules/pdfjs-dist/LICENSE", "Second PDF.js test notice.");
        fourth = await createServer({ server: { host: "127.0.0.1", port: 0 } });
        await fourth.listen();
        assert.equal(await (await fetch(fourth.resolvedUrls.local[0] + "pdfjs/LICENSE")).text(), "Second PDF.js test notice.");
        assert.equal(await (await fetch(current + "pdfjs/LICENSE")).text(), "First PDF.js test notice.", "A PDF.js revision cannot replace a running server's resources");
      } finally {
        await fourth?.close();
        await third?.close();
        await second?.close();
        await first.close();
      }
    `,
      ],
      {
        cwd: project,
        encoding: "utf8",
        env: { ...process.env, TOJI_WASM_DIR: packagePath },
        timeout: 30000,
      },
    )
    assert.equal(refreshed.status, 0, refreshed.stderr)
  } finally {
    rmSync(directory, { recursive: true, force: true })
  }
})
