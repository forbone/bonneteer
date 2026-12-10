// stage.js - the 3D half of the demo, on web/bonneteer.mjs (the viewer, viewer/viewer.c, compiled
// to WebAssembly). app.js sends it the messages to act out ("bonneteer:play" events with a list,
// played one after another, each once the one before has finished); if the viewer isn't built
// (web/build.sh makes web/viewer.mjs), the stage shows a picture and says how to build it.
import { createStage } from "./bonneteer.mjs";

const $ = (s) => document.querySelector(s);
const STAGE_CAST = new Set(["You", "William", "Mira", "narrator"]);

let stage = null;
let last = [];       // the last list asked for, for Replay

function showStill(note) {
  $("#stage-canvas").hidden = true;
  $("#stage-still").hidden = false;
  const n = $("#stage-note");
  n.hidden = false;
  n.innerHTML = note;
}

// a list of { speaker, text }; fresh: everyone back to their places first
function play(msgs, fresh) {
  last = msgs;
  if (!stage) return;
  if (fresh) stage.reset();
  else stage.clear();
  for (const m of msgs) if (STAGE_CAST.has(m.speaker)) stage.play(m.text, m.speaker);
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
  }
}

window.addEventListener("bonneteer:play", (e) => play(e.detail.msgs, e.detail.fresh));
$("#stage-replay").addEventListener("click", () => play(last, last.length > 1));
$("#stage-reset").addEventListener("click", () => { if (stage) stage.reset(); });
load();
