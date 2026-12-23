#!/usr/bin/env sh
# build.sh - compiles the demo page's two WebAssembly modules (needs Emscripten: emcc, emcmake).
#
#   sh web/build.sh            -> web/emote.mjs + .wasm   the parser (the conversation panel)
#                                 web/viewer.mjs + .wasm  the 3D stage (viewer/viewer.c + raylib)
#   sh web/build.sh --dist     -> also web/dist/: the whole page, ready for static hosting
#
# data/ and mods/ are embedded in both modules, so the page needs nothing else. The stage is built
# with CMake (it fetches raylib 5.5 and builds it for WebGL 2) into build-web/.
set -eu
cd "$(dirname "$0")/.."

emcc -O3 -std=c11 -Isrc \
  src/emote/emote_parse.c src/emote/emote_tree.c src/emote/emote_lexicon.c src/emote/emote_vocab.c src/emote/emote_format.c \
  src/emote/emote_corpus.c src/emote/emote_mods.c src/emote/emote_json.c web/emote_wasm.c \
  -sMODULARIZE=1 -sEXPORT_ES6=1 -sENVIRONMENT=web \
  -sALLOW_MEMORY_GROWTH=1 -sSTACK_SIZE=2MB \
  -sEXPORTED_FUNCTIONS=_malloc,_free,_ew_init,_ew_set_extra,_ew_parse,_ew_vocab \
  -sEXPORTED_RUNTIME_METHODS=UTF8ToString,stringToUTF8,lengthBytesUTF8 \
  --embed-file data@/data --embed-file mods@/mods \
  -o web/emote.mjs
echo "built web/emote.mjs and web/emote.wasm"

emcmake cmake -S . -B build-web -DCMAKE_BUILD_TYPE=Release -DBONNETEER_BUILD_TOOLS=ON
cmake --build build-web --target bonneteer_viewer -j 4
cp build-web/viewer.mjs build-web/viewer.wasm web/
echo "built web/viewer.mjs and web/viewer.wasm"

if [ "${1:-}" = "--dist" ]; then
  rm -rf web/dist
  mkdir -p web/dist/examples
  cp web/index.html web/app.js web/stage.js web/bonneteer.mjs web/style.css web/stage.png \
     web/emote.mjs web/emote.wasm web/viewer.mjs web/viewer.wasm web/dist/
  cp examples/props.txt web/dist/examples/
  echo "web/dist is ready to host"
fi
