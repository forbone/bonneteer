// app.js - the demo page. Talks to the parser through a backend: the WebAssembly build
// (emote.mjs, made by web/build.sh) when it's there, else web/dev_server.mjs's /api.

const $ = (sel) => document.querySelector(sel);
const esc = (s) => String(s).replace(/[&<>"]/g, (c) => ({ "&": "&amp;", "<": "&lt;", ">": "&gt;", '"': "&quot;" })[c]);

// ------------------------------------------------------------------ backends

async function wasmBackend() {
  const mod = await import("./emote.mjs");
  const M = await mod.default();
  // strings go through the heap, not the stack: a long conversation won't fit on the stack
  const call = (name, ...args) => {
    const ptrs = args.map((s) => {
      const n = M.lengthBytesUTF8(s) + 1;
      const p = M._malloc(n);
      M.stringToUTF8(s, p, n);
      return p;
    });
    try {
      return JSON.parse(M.UTF8ToString(M["_" + name](...ptrs)));
    } finally {
      ptrs.forEach((p) => M._free(p));
    }
  };
  return {
    name: "WebAssembly, in this page",
    init: async () => call("ew_init"),
    vocab: async () => call("ew_vocab"),
    setExtra: async (t) => call("ew_set_extra", t),
    parse: async (cast, props, conv) => call("ew_parse", cast, props, conv),
  };
}

async function httpBackend() {
  const post = async (name, body) => {
    const r = await fetch(`/api/${name}`, { method: "POST", body: JSON.stringify(body || {}) });
    if (!r.ok) throw new Error(`${name}: ${r.status}`);
    return r.json();
  };
  let extra = "";
  const report = await post("init");
  return {
    name: "the native parser, through web/dev_server.mjs",
    init: async () => report,
    vocab: async () => post("vocab"),
    setExtra: async (t) => { extra = t; return post("extra", { extra }); },
    parse: async (cast, props, conv) => post("parse", { extra, cast, props, conv }),
  };
}

async function loadBackend() {
  try { return await wasmBackend(); } catch (e) { /* not built: try the dev server */ }
  return httpBackend();
}

// ------------------------------------------------------------------ the scene

const state = {
  cast: [
    { name: "You", pron: "they", aliases: "adventurer", player: true },
    { name: "William", pron: "he", aliases: "the guard", player: false },
    { name: "Mira", pron: "she", aliases: "the elf, warden", player: false },
  ],
  props: "crate | box | seat surface\nmug | cup | hold\n",   // examples/props.txt, once fetched
  messages: [],   // { speaker, text }
  results: [],
};

const EXAMPLES = [
  { label: "Greeting", msgs: [["Mira", `"Hello, William!" *She waves at him, then hops up onto the crate and crosses her arms.*`]] },
  {
    label: "A conversation",
    msgs: [
      ["narrator", `William leans against the pillar, arms folded. Mira picks up a mug and takes a long drink.`],
      ["You", `*I walk over to William and clap him on the shoulder.* "Rough day?"`],
      ["William", `*He shrugs, then glances at the door.* "You could say that."`],
      ["You", `*I drop onto the bench with a sigh and stretch out my legs.*`],
      ["narrator", `Mira sets her mug down and sits beside you on the bench.`],
    ],
  },
  {
    label: "What isn't happening",
    msgs: [["Mira", `*She wants to hug him, but doesn't.* "If you touch that chest, I'll slap you." *Her eyes narrow.*`]],
  },
  {
    label: "Props",
    msgs: [["narrator", `William picks up the small box and carries it to the table. Mira opens the chest, then picks up the bottle and tosses it to him.`]],
  },
  {
    label: "Manner and speed",
    msgs: [["narrator", `Mira slowly turns toward the door. William storms across the room and kicks the barrel angrily.`]],
  },
];

function castSpec() {
  const word = (s) => s.trim().replace(/\s+/g, "_");
  return state.cast
    .filter((a) => a.name.trim())
    .map((a) => {
      const aliases = a.aliases.split(",").map(word).filter(Boolean).join("|");
      return `${word(a.name)}${a.player ? " player" : ""} ${a.pron}${aliases ? ` aliases=${aliases}` : ""}`;
    })
    .join("; ");
}

function convText() {
  return state.messages.map((m) => `${m.speaker.replace(/\s+/g, "_")}: ${m.text}`).join("\n---\n");
}

function renderSpeakers() {
  const sel = $("#speaker");
  const cur = sel.value;
  const names = ["narrator", ...state.cast.map((a) => a.name.trim()).filter(Boolean)];
  sel.innerHTML = names.map((n) => `<option value="${esc(n)}">${n === "narrator" ? "Narrator" : esc(n)}</option>`).join("");
  sel.value = names.includes(cur) ? cur : names.includes("Mira") ? "Mira" : names[0];
}

// ------------------------------------------------------------------ showing a parse

// byte offsets (UTF-8, from C) -> string indices
function byteToIndex(text) {
  const map = [];
  let b = 0;
  for (let i = 0; i < text.length; i++) {
    const cp = text.codePointAt(i);
    const n = cp < 0x80 ? 1 : cp < 0x800 ? 2 : cp < 0x10000 ? 3 : 4;
    for (let k = 0; k < n; k++) map[b + k] = i;
    b += n;
    if (cp > 0xffff) i++;
  }
  map[b] = text.length;
  return (off) => (off >= b ? text.length : map[off] ?? text.length);
}

function clauseClass(c) {
  if (c.status === "speech") return c.said ? "c-said" : "";
  return { ok: "c-ok", unknown: "c-unknown", no_actor: "c-other", negated: "c-unreal", unreal: "c-unreal" }[c.status] || "";
}

function clauseTitle(c) {
  const what = {
    speech: c.said ? `said${c.actor ? ` by ${c.actor}` : ""}` : "speech",
    ok: "understood",
    unknown: "about someone, but not understood",
    no_actor: "not about anyone (scenery)",
    negated: "negated: not acted out",
    unreal: "not happening now (a wish, a threat, a question...)",
  }[c.status];
  return c.pattern ? `${what}\nmatched: ${c.pattern}` : what;
}

function highlight(text, clauses) {
  const at = byteToIndex(text);
  const spans = clauses
    .map((c, i) => ({ i, s: at(c.start), e: at(c.start + c.length), c }))
    .filter((x) => x.e > x.s)
    .sort((a, b) => a.s - b.s);
  let out = "", pos = 0;
  for (const x of spans) {
    if (x.s < pos) continue;   // overlapping clause: the first one wins
    out += esc(text.slice(pos, x.s));
    out += `<span data-clause="${x.i}" class="${clauseClass(x.c)}" title="${esc(clauseTitle(x.c))}">${esc(text.slice(x.s, x.e))}</span>`;
    pos = x.e;
  }
  return out + esc(text.slice(pos));
}

const isPlayer = (name) => state.cast.some((a) => a.player && a.name.trim().replace(/\s+/g, " ") === name);

function refText(r) {
  if (!r) return "";
  if (r.kind === "actor") {
    if (!r.part) return r.name;
    const whose = isPlayer(r.name) && r.name === "You" ? "your" : `${r.name}'s`;
    return `${whose} ${r.side && r.side !== "both" ? r.side + " " : ""}${r.part.replace(/_/g, " ")}`;
  }
  if (r.kind === "prop") return `the ${r.name}`;
  if (r.kind === "surface") return `the ${r.name}`;
  if (r.kind === "direction") return r.name;
  return "?";
}

function describe(c) {
  const bits = [];
  if (c.expression) bits.push(c.expression);
  if (c.arms) bits.push(c.arms.replace(/_/g, " "));
  if (c.effector) bits.push(`with ${c.side && c.side !== "both" ? c.side + " " : ""}${c.effector}`);
  else if (c.side) bits.push(`${c.side} side`);
  const posture = ["sit", "kneel", "lie", "crouch", "lean", "stand"].includes(c.action);
  if (c.object && !posture) bits.push(refText(c.object));
  if (c.relation && c.relation !== "to") bits.push(c.relation.replace(/_/g, " "));
  if (c.target) bits.push(`&rarr; ${esc(refText(c.target))}`);
  if (c.object && posture) bits.push(`on ${refText(c.object)}`);
  if (c.axis) bits.push(c.axis.replace(/_/g, " "));
  if (c.intensity !== 1) bits.push(c.intensity > 1 ? "hard" : "lightly");
  if (c.speed !== 1) bits.push(c.speed > 1 ? "quickly" : "slowly");
  if (c.near) bits.push(`${c.near} m away`);
  if (c.count) bits.push(`&times;${c.count}`);
  return `<span class="actor">${esc(c.actor ?? "?")}</span> <span class="verb">${esc(c.action.replace(/_/g, " "))}</span> ${bits.map((b) => (b.startsWith("&") ? b : esc(b))).join(" ")}<span class="mode">${c.mode}${c.kind ? ` &middot; ${c.kind}` : ""}</span>`;
}

function renderMessages() {
  const list = $("#messages");
  list.innerHTML = "";
  const showJson = $("#show-json").checked;
  state.messages.forEach((m, i) => {
    const r = state.results[i];
    const li = document.createElement("li");
    li.className = "msg";
    const script = r?.script;
    let steps = "";
    if (script && script.commands.length) {
      const groups = [];
      script.commands.forEach((c) => (groups[c.group] ||= []).push(c));
      steps = groups
        .map((g, gi) => g ? `<div class="step"><span class="step-label">step ${gi + 1}${script.delays[gi] ? ` &middot; after a ${script.delays[gi]} s pause` : ""}</span>${g
          .map((c) => `<div class="cmd${c.implied ? " implied" : ""}" data-clause="${c.clause}" title="${esc(c.line)}${c.implied ? "\n(implied by another command)" : ""}">${describe(c)}</div>`)
          .join("")}</div>` : "")
        .join("");
    } else if (script) {
      steps = `<p class="none">Nothing to act out.</p>`;
    }
    li.innerHTML = `
      <div class="msg-head"><span><span class="who">${esc(m.speaker === "narrator" ? "Narrator" : m.speaker)}</span> &middot; message ${i + 1}</span>
        <button type="button" aria-label="Remove message">remove</button></div>
      <div class="msg-text">${script ? highlight(r.text, script.clauses) : esc(m.text)}</div>
      <div class="steps">${steps}</div>
      ${showJson && script ? `<pre class="json">${esc(JSON.stringify(script, null, 2))}</pre>` : ""}`;
    li.querySelector("button").addEventListener("click", () => {
      state.messages.splice(i, 1);
      reparse();
      stagePlay([], true, state.messages);   // the room as the messages left would have it
    });
    // a clause and the commands it made light up together
    li.querySelectorAll("[data-clause]").forEach((el) => {
      const k = el.dataset.clause;
      const all = () => li.querySelectorAll(`[data-clause="${k}"]`);
      el.addEventListener("mouseenter", () => all().forEach((x) => x.classList.add("hot")));
      el.addEventListener("mouseleave", () => all().forEach((x) => x.classList.remove("hot")));
    });
    list.appendChild(li);
  });
  list.scrollTop = list.scrollHeight;
}

// ------------------------------------------------------------------ wiring

let backend;
let parseSeq = 0;

async function reparse() {
  if (!backend) return;
  const seq = ++parseSeq;
  try {
    const res = state.messages.length ? await backend.parse(castSpec(), state.props, convText()) : [];
    if (seq !== parseSeq) return;
    state.results = res;
  } catch (e) {
    setStatus(`Parse failed: ${e.message}`, true);
  }
  renderMessages();
}

function setStatus(text, error) {
  const s = $("#status");
  s.textContent = text;
  s.classList.toggle("error", !!error);
}

// the stage (stage.js) acts out messages, one after another, with the same people (and the same
// other names for them) the parser has. fresh: everyone back to their places, the messages in
// `before` caught up with at once, unseen, and then msgs played; else msgs follow what's playing.
function stagePlay(msgs, fresh, before = []) {
  const cast = state.cast
    .filter((a) => a.name.trim())
    .map((a) => ({
      name: a.name.trim(),
      pronoun: a.pron,
      player: a.player,
      aliases: a.aliases.split(",").map((s) => s.trim()).filter(Boolean),
      body: a.name.trim().toLowerCase(),   // You, William and Mira have saved bodies; anyone else gets one made
    }));
  window.dispatchEvent(new CustomEvent("bonneteer:play", { detail: { msgs, fresh, before, cast } }));
}

function loadExample(ex) {
  state.messages = ex.msgs.map(([speaker, text]) => ({ speaker, text }));
  reparse();
  stagePlay(state.messages, true);
}

async function main() {
  renderSpeakers();
  const ex = $("#examples");
  EXAMPLES.forEach((e) => {
    const b = document.createElement("button");
    b.type = "button";
    b.textContent = e.label;
    b.addEventListener("click", () => loadExample(e));
    ex.appendChild(b);
  });

  try {
    const r = await fetch("examples/props.txt");
    if (r.ok) state.props = await r.text();
  } catch { /* keep the short list */ }

  try {
    backend = await loadBackend();
    const rep = await backend.init();
    setStatus(`Ready: ${rep.phrases} phrases, ${rep.pieces} pieces, ${rep.behaviours} behaviours; running on ${backend.name}.`);
  } catch (e) {
    setStatus("The parser isn't built. Run web/build.sh (Emscripten), or serve this page with node web/dev_server.mjs.", true);
    return;
  }

  $("#composer").addEventListener("submit", (e) => {
    e.preventDefault();
    const text = $("#input").value.trim();
    if (!text) return;
    state.messages.push({ speaker: $("#speaker").value, text });
    $("#input").value = "";
    reparse();
    stagePlay(state.messages.slice(-1), false, state.messages.slice(0, -1));
  });
  $("#input").addEventListener("keydown", (e) => {
    if (e.key === "Enter" && !e.shiftKey && !e.isComposing) { e.preventDefault(); $("#composer").requestSubmit(); }
  });
  $("#clear").addEventListener("click", () => { state.messages = []; reparse(); stagePlay([], true); });
  $("#show-json").addEventListener("change", renderMessages);
  loadExample(EXAMPLES[1]);
}

main();
