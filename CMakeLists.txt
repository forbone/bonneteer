cmake_minimum_required(VERSION 3.16)

# raylib / GLFW declare very old cmake_minimum_required versions, which CMake 4.x rejects unless
# we opt in to a minimum policy version.
set(CMAKE_POLICY_VERSION_MINIMUM 3.5 CACHE STRING "")

project(bonneteer VERSION 0.1.0 LANGUAGES C)

# bonneteer: roleplay text in, body-language commands out, and a stage that plays them on
# skinned characters.
#
#   cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
#   cmake --build build
#   ctest --test-dir build --output-on-failure
#
# Three libraries:
#   bonneteer         the parser and vocabulary. Plain C11, no dependencies. Link this from any engine.
#   bonneteer_stage   the reference realizer: characters (skeleton, animation, faces), props, a
#                    toon renderer and the stage that turns commands into motion. Needs raylib (the
#                    parent project's `raylib` target if it has one, otherwise raylib 5.5 is fetched).
#   bonneteer_chargen a character generator for the stage: body, face, hair, races and outfits from
#                    a description (or a seed), built as the CharacterParts the stage plays.
#
# Options:
#   BONNETEER_STAGE        build bonneteer_stage, the 3D viewer and the stage tests (ON)
#   BONNETEER_CHARGEN      build bonneteer_chargen, the character generator (ON; needs the stage)
#   BONNETEER_BUILD_TOOLS  tests, the command-line tool, the benchmark, the viewer (ON when this is
#                         the top-level project, OFF inside a game's build)
#   BONNETEER_SANITIZE     build everything with AddressSanitizer + UBSan (OFF; GCC/Clang, not MinGW)
#   BONNETEER_FUZZ         build the libFuzzer target fuzz/fuzz_parse.c (OFF; needs Clang)
#
# Using it from a game (see docs/INTEGRATING.md):
#   add_subdirectory(path/to/bonneteer bonneteer)
#   target_link_libraries(game PRIVATE bonneteer)          # the parser
#   target_link_libraries(game PRIVATE bonneteer_stage)    # ... and the stage (raylib)
#   target_link_libraries(game PRIVATE bonneteer_chargen)  # ... and generated characters

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    set(BONNETEER_TOP_LEVEL ON)
else()
    set(BONNETEER_TOP_LEVEL OFF)
endif()

option(BONNETEER_STAGE "Build the stage (raylib), the 3D viewer and the stage tests" ON)
option(BONNETEER_CHARGEN "Build the character generator (needs the stage)" ON)
option(BONNETEER_BUILD_TOOLS "Build tests, the CLI, the benchmark and the viewer" ${BONNETEER_TOP_LEVEL})
option(BONNETEER_SANITIZE "Build with AddressSanitizer and UndefinedBehaviorSanitizer" OFF)
option(BONNETEER_FUZZ "Build the libFuzzer target (Clang only)" OFF)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
if(BONNETEER_TOP_LEVEL AND NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release)
endif()

if(BONNETEER_SANITIZE AND NOT MSVC)
    add_compile_options(-fsanitize=address,undefined -fno-omit-frame-pointer -g)
    add_link_options(-fsanitize=address,undefined)
endif()

# Where data/ is (base.emote, jiggle.cfg). Programs look next to themselves first, so a shipped
# game can carry its own copy; this is the fallback, so a game built against a bonneteer checkout
# reads that checkout's files (and picks up a branch's changes without copying anything). Not in a
# WebAssembly build: data/ is embedded there, and the path would only end up in the .wasm.
set(BONNETEER_DATA_DIR "${CMAKE_CURRENT_SOURCE_DIR}/data/")
if(EMSCRIPTEN)
    set(BONNETEER_DATA_DIR_DEF "")
else()
    set(BONNETEER_DATA_DIR_DEF BONNETEER_DATA_DIR="${BONNETEER_DATA_DIR}")
endif()

function(bonneteer_warnings target)
    if(MSVC)
        target_compile_definitions(${target} PRIVATE _CRT_SECURE_NO_WARNINGS)
        target_compile_options(${target} PRIVATE /W3)
    else()
        target_compile_options(${target} PRIVATE -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers)
    endif()
endfunction()

# ------------------------------------------------------------------ the parser

add_library(bonneteer STATIC
    src/emote/emote_parse.c
    src/emote/emote_lexicon.c
    src/emote/emote_tree.c
    src/emote/emote_vocab.c
    src/emote/emote_format.c
    src/emote/emote_corpus.c
    src/emote/emote_prompt.c
    src/emote/emote_mods.c
    src/emote/emote_json.c)
target_include_directories(bonneteer PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_compile_definitions(bonneteer PRIVATE ${BONNETEER_DATA_DIR_DEF})
bonneteer_warnings(bonneteer)
if(NOT MSVC)
    target_link_libraries(bonneteer PUBLIC m)
endif()

# ------------------------------------------------------------------ the stage (raylib)

if(BONNETEER_STAGE)
    if(NOT TARGET raylib)
        include(FetchContent)
        set(BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
        set(BUILD_GAMES OFF CACHE BOOL "" FORCE)
        if(EMSCRIPTEN)
            set(PLATFORM Web CACHE STRING "" FORCE)
            set(OPENGL_VERSION "ES 3.0" CACHE STRING "" FORCE)   # WebGL 2: the outline pass needs two render targets
        endif()
        FetchContent_Declare(raylib
            GIT_REPOSITORY https://github.com/raysan5/raylib.git
            GIT_TAG 5.5
            GIT_SHALLOW TRUE)
        FetchContent_MakeAvailable(raylib)
    endif()

    add_library(bonneteer_stage STATIC
        src/emote/emote_stage.c
        src/emote/emote_stage_rig.c
        src/emote/emote_stage_feet.c
        src/emote/emote_stage_path.c
        src/character/anim_library.c
        src/character/animation.c
        src/character/character.c
        src/character/face.c
        src/character/jiggle.c
        src/character/meshbuilder.c
        src/character/parts.c
        src/character/skeleton.c
        src/world/props.c
        src/render/render.c
        src/core/mods.c
        src/core/rng.c)
    target_include_directories(bonneteer_stage PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
    target_compile_definitions(bonneteer_stage PRIVATE ${BONNETEER_DATA_DIR_DEF})
    target_link_libraries(bonneteer_stage PUBLIC bonneteer raylib)
    bonneteer_warnings(bonneteer_stage)
    # A game's own fields in every Character (character.h): set this to a header's full path
    # before add_subdirectory(bonneteer).
    if(DEFINED BONNETEER_CHARACTER_USER_H AND BONNETEER_CHARACTER_USER_H)
        target_compile_definitions(bonneteer_stage PUBLIC "BONNETEER_CHARACTER_USER_H=\"${BONNETEER_CHARACTER_USER_H}\"")
    endif()

    if(BONNETEER_CHARGEN)
        add_library(bonneteer_chargen STATIC src/character/chargen.c src/character/chargen_desc.c)
        target_link_libraries(bonneteer_chargen PUBLIC bonneteer_stage)
        bonneteer_warnings(bonneteer_chargen)
    endif()
endif()

if(NOT BONNETEER_BUILD_TOOLS)
    return()
endif()

function(bonneteer_tool name)
    add_executable(${name} ${ARGN})
    target_link_libraries(${name} PRIVATE bonneteer)
    bonneteer_warnings(${name})
    if(MINGW)
        target_link_options(${name} PRIVATE -static -static-libgcc)
    endif()
endfunction()

# ------------------------------------------------------------------ tests

enable_testing()
bonneteer_tool(emote_test tests/emote_test.c)
add_test(NAME emote_test COMMAND emote_test WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})
add_test(NAME emote_phrases COMMAND emote_test --every-phrase WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})

bonneteer_tool(api_test tests/api_test.c)
add_test(NAME api_test COMMAND api_test WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})

# ------------------------------------------------------------------ tools

bonneteer_tool(emote_cli tools/emote_cli.c)
bonneteer_tool(emote_bench bench/bench.c)
add_test(NAME emote_bench_smoke COMMAND emote_bench --rounds 1 WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})

# a mutation fuzzer that runs anywhere (libFuzzer below is stronger, but needs Clang)
bonneteer_tool(emote_fuzz fuzz/fuzz_standalone.c fuzz/fuzz_parse.c)
add_test(NAME emote_fuzz_smoke COMMAND emote_fuzz --iterations 5000 WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})

# ------------------------------------------------------------------ fuzzing (Clang + libFuzzer)

if(BONNETEER_FUZZ)
    if(NOT CMAKE_C_COMPILER_ID MATCHES "Clang")
        message(FATAL_ERROR "BONNETEER_FUZZ needs Clang (libFuzzer)")
    endif()
    add_executable(fuzz_parse fuzz/fuzz_parse.c)
    target_link_libraries(fuzz_parse PRIVATE bonneteer)
    target_compile_options(fuzz_parse PRIVATE -fsanitize=fuzzer,address,undefined -g)
    target_link_options(fuzz_parse PRIVATE -fsanitize=fuzzer,address,undefined)
    target_compile_options(bonneteer PRIVATE -fsanitize=fuzzer-no-link,address,undefined -g)
    target_link_options(bonneteer PUBLIC -fsanitize=address,undefined)
endif()

# ------------------------------------------------------------------ the web demo's parser, natively

# web/emote_wasm.c is what the browser build runs (web/build.sh, with Emscripten). Built natively
# here, web/dev_server.mjs serves the page against it, so the page works without Emscripten.
if(NOT EMSCRIPTEN)
    bonneteer_tool(emote_webhost web/webhost.c web/emote_wasm.c)
endif()

# ------------------------------------------------------------------ examples

bonneteer_tool(minimal examples/minimal.c)
add_test(NAME example_minimal COMMAND minimal WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})

# ------------------------------------------------------------------ the stage: viewer and tests

if(BONNETEER_STAGE)
    function(bonneteer_stage_tool name)
        bonneteer_tool(${name} ${ARGN})
        target_link_libraries(${name} PRIVATE bonneteer_stage)
    endfunction()

    # The 3D viewer: a room, furniture and up to six people; type a line and watch them act it out.
    # Natively it's a window; with Emscripten it's the 3D half of the web demo (web/build.sh).
    bonneteer_stage_tool(bonneteer_viewer viewer/viewer.c viewer/bubbles.c viewer/voice.c)
    if(BONNETEER_CHARGEN)   # people built from descriptions, and the character editor's calls
        target_link_libraries(bonneteer_viewer PRIVATE bonneteer_chargen)
        target_compile_definitions(bonneteer_viewer PRIVATE VIEWER_CHARGEN)
    endif()
    if(EMSCRIPTEN)
        set_target_properties(bonneteer_viewer PROPERTIES OUTPUT_NAME viewer SUFFIX ".mjs")
        target_link_options(bonneteer_viewer PRIVATE
            -sUSE_GLFW=3 -sMIN_WEBGL_VERSION=2 -sMAX_WEBGL_VERSION=2 -sGL_ENABLE_GET_PROC_ADDRESS=1 -sALLOW_MEMORY_GROWTH=1
            -sSTACK_SIZE=4MB -sMODULARIZE=1 -sEXPORT_ES6=1 -sEXPORT_NAME=createViewer
            "-sEXPORTED_FUNCTIONS=['_main','_viewer_setup','_viewer_play','_viewer_play_as','_viewer_option','_viewer_reset','_viewer_reset_poses','_viewer_direct','_viewer_status','_viewer_resize','_viewer_busy','_viewer_pause','_viewer_hurry','_viewer_setup_looks','_viewer_scene','_viewer_preview','_viewer_chargen_schema','_viewer_chargen_read','_viewer_chargen_restyle','_viewer_chargen_summary','_viewer_chargen_describe']"
            "-sEXPORTED_RUNTIME_METHODS=['ccall','cwrap','UTF8ToString']"
            "SHELL:--embed-file ${CMAKE_CURRENT_SOURCE_DIR}/data@/data"
            "SHELL:--embed-file ${CMAKE_CURRENT_SOURCE_DIR}/mods@/mods")
    else()
        # Plays a chat log in a furnished room, headless, and reports bodies inside furniture,
        # inside each other or through walls. Opens a hidden window (characters build meshes).
        bonneteer_stage_tool(stage_test tests/stage_test.c)
        if(BONNETEER_CHARGEN)   # people built from their looks ("# Look of Mira: ...")
            target_link_libraries(stage_test PRIVATE bonneteer_chargen)
            target_compile_definitions(stage_test PRIVATE STAGE_TEST_CHARGEN)
        endif()
        add_test(NAME stage_test COMMAND stage_test tests/stage_bed.txt --check WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})
        set_tests_properties(stage_test PROPERTIES LABELS stage)
        # How people move on the way there: feet that slide, joints that snap, bodies through the
        # furniture, loops that jerk (stage_test only sees where everyone ends up).
        bonneteer_stage_tool(motion_test tests/motion_test.c)
        add_test(NAME motion_test COMMAND motion_test WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})
        set_tests_properties(motion_test PROPERTIES LABELS stage)
        # tests/scenes: what should be true after each message, scored; the floor keeps the score
        # from silently falling (it's a measure of what's still wrong, not a list that must pass)
        file(GLOB BONNETEER_SCENES ${CMAKE_CURRENT_SOURCE_DIR}/tests/scenes/*.txt)
        add_test(NAME stage_scenes COMMAND stage_test ${BONNETEER_SCENES} --score --floor 85 WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})
        set_tests_properties(stage_scenes PROPERTIES LABELS stage)
        # tests/chats: whole chats played with the SillyTavern plug-in (tools/st_chat.py imports them).
        # The shared ones are scored against a floor, as the scenes are: raise it when they do better.
        # tests/chats/local holds your own (git ignores it): each fails if fewer of its expectations
        # hold than ever did (minimum.tsv there, which st_chat.py run raises). Rerun CMake after adding
        # a case.
        file(GLOB BONNETEER_CHATS CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/tests/chats/*.txt)
        if(BONNETEER_CHATS)
            add_test(NAME stage_chats COMMAND stage_test ${BONNETEER_CHATS} --score --floor 0 WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})
            set_tests_properties(stage_chats PROPERTIES LABELS stage)
        endif()
        file(GLOB BONNETEER_LOCAL_CHATS CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/tests/chats/local/*.txt)
        if(BONNETEER_LOCAL_CHATS)
            add_test(NAME stage_chats_local COMMAND stage_test ${BONNETEER_LOCAL_CHATS} --score
                     --minimum ${CMAKE_CURRENT_SOURCE_DIR}/tests/chats/local/minimum.tsv WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})
            set_tests_properties(stage_chats_local PROPERTIES LABELS "stage;local")
        endif()

        if(BONNETEER_CHARGEN)
            # Generates many characters and checks the body never pokes through skirts, coat tails
            # or capes, in the bind pose and across the idle animation (and seated).
            bonneteer_stage_tool(clip_test tests/clip_test.c)
            target_link_libraries(clip_test PRIVATE bonneteer_chargen)
            add_test(NAME clip_test COMMAND clip_test --seeds 400)
            add_test(NAME clip_test_seated COMMAND clip_test --sit --seeds 300 --tolerance 50)
            # Writes the viewer's three people (You, William, Mira) to data/characters/*.chr. Run it
            # after changing how they're generated:  build/export_characters data/characters
            # Descriptions as text: written, read back and written again the same; restyling keeps
            # what was changed by hand.
            bonneteer_stage_tool(chargen_desc_test tests/chargen_desc_test.c)
            target_link_libraries(chargen_desc_test PRIVATE bonneteer_chargen)
            add_test(NAME chargen_desc_test COMMAND chargen_desc_test)
            bonneteer_stage_tool(export_characters tools/export_characters.c)
            target_link_libraries(export_characters PRIVATE bonneteer_chargen)
        endif()
    endif()
endif()
