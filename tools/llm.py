"""llm.py - a tiny OpenAI-compatible chat client, and helpers the other tools share.

No dependencies beyond the standard library. Works with OpenRouter (the default) or anything that
speaks the same API: a local llama.cpp / LM Studio / Ollama server, vLLM, OpenAI itself.

  EMOTE_API_KEY or OPENROUTER_API_KEY   the key (not needed for most local servers)
  EMOTE_API_BASE                        default https://openrouter.ai/api/v1
"""
import json
import os
import shutil
import subprocess
import sys
import time
import urllib.error
import urllib.request
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
API_BASE = os.environ.get("EMOTE_API_BASE", "https://openrouter.ai/api/v1").rstrip("/")
API_KEY = os.environ.get("EMOTE_API_KEY") or os.environ.get("OPENROUTER_API_KEY") or ""


def chat(model, system, user, temperature=0.9, max_tokens=500, retries=3):
    """One chat completion. Returns (text, seconds, cost_in_dollars_or_None)."""
    body = {
        "model": model,
        "messages": [{"role": "system", "content": system}, {"role": "user", "content": user}],
        "temperature": temperature,
        "max_tokens": max_tokens,
    }
    if "openrouter.ai" in API_BASE:
        body["usage"] = {"include": True}            # OpenRouter reports the cost
        body["reasoning"] = {"enabled": False}       # replies, not essays about them
    headers = {"Content-Type": "application/json"}
    if API_KEY:
        headers["Authorization"] = f"Bearer {API_KEY}"
    req = urllib.request.Request(f"{API_BASE}/chat/completions", data=json.dumps(body).encode(), headers=headers)
    for attempt in range(retries):
        t0 = time.monotonic()
        try:
            with urllib.request.urlopen(req, timeout=120) as r:
                data = json.load(r)
            secs = time.monotonic() - t0
            text = (data["choices"][0]["message"].get("content") or "").strip()
            cost = (data.get("usage") or {}).get("cost")
            return text, secs, cost
        except (urllib.error.URLError, KeyError, IndexError, json.JSONDecodeError) as e:
            if attempt == retries - 1:
                raise RuntimeError(f"{model}: {e}") from e
            time.sleep(2 * (attempt + 1))
    raise RuntimeError("unreachable")


def find_tool(name):
    """A built program: build/<name>(.exe), or build/Release/<name>.exe (Visual Studio)."""
    for rel in (f"build/{name}.exe", f"build/{name}", f"build/Release/{name}.exe"):
        p = ROOT / rel
        if p.exists():
            return str(p)
    found = shutil.which(name)
    if found:
        return found
    sys.exit(f"can't find {name}: build it first (cmake --build build)")


def run(args, stdin=None):
    """Runs a built tool from the repository root and returns its stdout."""
    r = subprocess.run(args, cwd=ROOT, input=stdin, capture_output=True, text=True, encoding="utf-8")
    if r.returncode != 0:
        sys.exit(f"{' '.join(args)} failed:\n{r.stderr}{r.stdout}")
    return r.stdout


def slug(model):
    return model.replace("/", "_").replace(":", "_")


def write_case(f, case_id, cast, speaker, model, text, expect=None):
    """One block in the corpus format (src/emote/emote_corpus.h)."""
    f.write(f"@case {case_id}\n")
    if cast:
        f.write(f"@cast {cast}\n")
    f.write(f"@speaker {speaker}\n@model {model}\n@text\n{text.strip()}\n")
    if expect is not None:
        f.write(f"@expect\n{expect.strip()}\n")
    f.write("@end\n\n")


def read_cases(path):
    """The blocks of a corpus file, as dicts (id, cast, speaker, conv, text, key...)."""
    cases, cur, section = [], None, None
    for line in Path(path).read_text(encoding="utf-8").splitlines():
        if line.startswith("@"):
            key, _, val = line[1:].partition(" ")
            if key == "case":
                cur = {"id": val.strip(), "cast": "", "speaker": "narrator", "conv": "", "text": "", "key": "", "expect": ""}
                section = None
            elif cur is None:
                continue
            elif key in ("cast", "speaker", "conv", "model"):
                cur[key] = val.strip()
            elif key in ("text", "key", "expect"):
                section = key
            elif key == "end":
                cases.append(cur)
                cur, section = None, None
            continue
        if cur is not None and section:
            cur[section] += ("\n" if cur[section] else "") + line
        # '#' lines outside a section are comments
    return cases
