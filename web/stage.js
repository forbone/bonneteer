// stage.js - the 3D half of the demo, on web/bonneteer.mjs (the viewer, viewer/viewer.c, compiled
// to WebAssembly). app.js sends it the messages to act out ("bonneteer:play" events: the people,
// the messages to play one after another, each once the one before has finished, and the ones
// before them); if the viewer isn't built (web/build.sh makes web/viewer.mjs), the stage shows a
// picture and says how to build it.
import { createStage } from "./bonneteer.mjs";

const $ = (s) => document.querySelector(s);

let stage = null;
let castKey = "";    // who the stage was set up with
let last = null;     // the last thing asked for: replayed by Replay, and played once the stage is up

function showStill(note) {
  $("#stage-canvas").hidden = true;
  $("#stage-still").hidden = false;
  const n = $("#stage-note");
  n.hidden = false;
  n.innerHTML = note;
}

// the people the parser has, with their other names ("the guard"), so the stage reads a line the
// way the conversation panel does
function setCast(cast) {
  const key = JSON.stringify(cast || []);
  if (!cast || !cast.length || key === castKey) return;
  castKey = key;
  stage.setup(cast);
}

const speaks = (cast, name) => name === "narrator" || (cast || []).some((p) => p.name === name);

// { msgs: [{ speaker, text }], fresh, before, cast }. fresh: everyone back to their places, the
// messages before caught up with at once, then msgs played; else msgs are queued after what's playing.
function play(detail, replay) {
  if (!replay) last = detail;
  if (!stage) return;
  const { msgs, fresh, before = [], cast } = detail;
  setCast(cast);
  if (fresh || replay) stage.restore(before.filter((m) => speaks(cast, m.speaker)));
  for (const m of msgs) if (speaks(cast, m.speaker)) stage.play(m.text, m.speaker);
}

async function load() {
  try {
    stage = await createStage($("#stage-canvas"), { catchUp: false });   // the demo plays every message out
  } catch (e) {
    console.error(e);
    const built = !/viewer\.mjs|Failed to fetch|import/i.test(String(e && e.message));
    showStill(built
      ? "The stage couldn't start here (it needs WebGL 2). This is a picture of it."
      : "This is a picture: the live stage is the WebAssembly build of <code>viewer/viewer.c</code>. " +
        "Build it with <code>sh web/build.sh</code> (needs Emscripten), or run <code>build/bonneteer_viewer</code> natively.");
    return;
  }
  // the page may have asked for something before the stage was ready: everything it asked so far
  if (last) play(last, true);
}

window.addEventListener("bonneteer:play", (e) => play(e.detail, false));
// the last message (or example) again, from where the room was before it
$("#stage-replay").addEventListener("click", () => { if (last) play(last, true); });
$("#stage-reset").addEventListener("click", () => { if (stage) stage.reset(); });
load();
