// dev_server.mjs - serves the demo page locally, without Emscripten.
//
//   cmake --build build --target emote_webhost
//   node web/dev_server.mjs                                         ->  http://localhost:8642
//
// The page looks for the WebAssembly build first (web/emote.mjs, made by web/build.sh). When it
// isn't there it asks this server instead, which runs the same C code (web/emote_wasm.c) natively
// through build/emote_webhost. No dependencies beyond Node 18.
import { createServer } from "node:http";
import { readFile } from "node:fs/promises";
import { existsSync } from "node:fs";
import { spawn } from "node:child_process";
import { dirname, extname, join, normalize, resolve } from "node:path";
import { fileURLToPath } from "node:url";

const root = resolve(dirname(fileURLToPath(import.meta.url)), "..");
const webDir = join(root, "web");
const port = Number(process.env.PORT || 8642);
const candidates = ["build/emote_webhost.exe", "build/emote_webhost", "build/Release/emote_webhost.exe"];
const host = candidates.map((p) => join(root, p)).find((p) => existsSync(p));
if (!host) {
  console.error("build/emote_webhost not found: run  cmake --build build --target emote_webhost  first");
  process.exit(1);
}

const types = { ".html": "text/html", ".js": "text/javascript", ".mjs": "text/javascript", ".css": "text/css",
  ".wasm": "application/wasm", ".json": "application/json", ".txt": "text/plain", ".svg": "image/svg+xml", ".png": "image/png" };

function arg(s) {
  const b = Buffer.from(s ?? "", "utf8");
  return Buffer.concat([Buffer.from(`${b.length}\n`), b]);
}

function runHost(request) {
  return new Promise((ok, fail) => {
    const p = spawn(host, [], { cwd: root });
    const out = [];
    p.stdout.on("data", (d) => out.push(d));
    p.on("error", fail);
    p.on("close", (code) => (code === 0 ? ok(Buffer.concat(out)) : fail(new Error(`webhost exited ${code}`))));
    p.stdin.end(request);
  });
}

async function api(name, body) {
  if (name === "init" || name === "vocab") return runHost(Buffer.from(`${name}\n`));
  if (name === "extra") {
    const { extra } = JSON.parse(body || "{}");
    return runHost(Buffer.concat([Buffer.from("extra\n"), arg(extra)]));
  }
  if (name === "parse") {
    const { extra, cast, props, conv } = JSON.parse(body || "{}");
    return runHost(Buffer.concat([Buffer.from("parse\n"), arg(extra), arg(cast), arg(props), arg(conv)]));
  }
  return null;
}

createServer(async (req, res) => {
  try {
    const url = new URL(req.url, "http://localhost");
    if (url.pathname.startsWith("/api/")) {
      const chunks = [];
      for await (const c of req) chunks.push(c);
      const out = await api(url.pathname.slice(5), Buffer.concat(chunks).toString("utf8"));
      if (!out) { res.writeHead(404).end(); return; }
      res.writeHead(200, { "content-type": "application/json" }).end(out);
      return;
    }
    // the page, and the example files it shows
    let rel = url.pathname === "/" ? "/index.html" : url.pathname;
    let file = normalize(join(webDir, rel));
    if (rel.startsWith("/examples/")) file = normalize(join(root, rel));
    if (!file.startsWith(webDir) && !file.startsWith(join(root, "examples"))) { res.writeHead(403).end(); return; }
    const data = await readFile(file);
    res.writeHead(200, { "content-type": types[extname(file)] || "application/octet-stream" }).end(data);
  } catch (e) {
    res.writeHead(e.code === "ENOENT" ? 404 : 500, { "content-type": "text/plain" }).end(String(e.message || e));
  }
}).listen(port, () => console.log(`bonneteer demo: http://localhost:${port}  (native parser: ${host})`));
