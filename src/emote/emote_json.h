/* emote_json.h - a parsed script as JSON, for engines and tools that aren't written in C.
 *
 *   {
 *     "groups": 2,
 *     "delays": [0, 0.5],
 *     "commands": [
 *       { "group": 0, "actor": "Mira", "action": "place", "mode": "hold",
 *         "target": { "kind": "actor", "name": "William", "part": "shoulder" },
 *         "effector": "hand", "intensity": 1, "speed": 1, "implied": false, "clause": 1,
 *         "line": "Mira place eff=hand t=William.shoulder hold" }, ...
 *     ],
 *     "clauses": [ { "start": 0, "length": 38, "status": "speech", "actor": "Mira", "said": true,
 *                    "group": 0 }, ... ],
 *     "narration": [ ... ]
 *   }
 *
 * Optional fields are left out when they don't apply (no target, no expression...). "start" and
 * "length" are byte offsets into the UTF-8 text that was parsed. "line" is the command's text form
 * (emote_format_cmd), handy for logs. docs/COMMANDS.md describes every field.
 */
#ifndef EMOTE_EMOTE_JSON_H
#define EMOTE_EMOTE_JSON_H

#include "emote/emote.h"

/* Writes the script as one JSON object. Returns the length it needed (like snprintf: if that's
 * size or more, the output was cut short; call again with a bigger buffer). */
int emote_script_json(const EmoteScript *s, const EmoteCast *cast, char *buf, int size);

/* A clause status as a word: "speech", "ok", "no_actor", "negated", "unknown", "unreal". */
const char *emote_clause_status_name(EmoteClauseStatus s);

#endif
