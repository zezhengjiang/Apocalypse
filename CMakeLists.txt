cmake_minimum_required(VERSION 3.20)
project(Apocalypse LANGUAGES CXX)

# Keep the build working even when /tmp is full: point every temp file CMake /
# compilers / tools might create into the build tree instead. Must be set
# BEFORE project() so try_compile() checks inherit it.
set(CMAKE_BINARY_DIR_TMP "${CMAKE_BINARY_DIR}/tmp")
file(MAKE_DIRECTORY "${CMAKE_BINARY_DIR_TMP}")
set(ENV{TMPDIR} "${CMAKE_BINARY_DIR_TMP}")

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(SFML 3 REQUIRED COMPONENTS Graphics Audio)

# Strict-but-quiet baseline for this project's sources. The compiler guard
# keeps a future non-GNU toolchain (MSVC, and only there) from being handed
# flags it does not know — configure() would otherwise fail on /Wall alone,
# before a single line of game code compiled.
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang|AppleClang")
    add_compile_options(-Wall -Wextra -Wpedantic)

    # FIX: g++ without -pipe writes its intermediate assembly to /tmp/<pid>.s —
    # when /tmp is full the build dies with "fatal error: error writing to
    # /tmp/xxx.s: Disk quota exceeded". -pipe feeds cc1's output straight to
    # the assembler through a pipe, so compilation touches no /tmp files at all.
    add_compile_options(-pipe)
endif()

add_executable(Apocalypse
    src/main.cpp
    src/game.cpp           # ctor, run() main loop, startRun
    src/game_assets.cpp    # item artwork + Water's load-time bg strip
    src/game_input.cpp     # handleEvents / onKeyPressed / modal keys+clicks
    src/game_update.cpp    # updateGame and its ordered sub-steps
    src/game_buildings.cpp # buildings: enter/exit, interior walls, interior loot
    src/game_render.cpp       # world draws: drawWorld/GroundItems/Entities
    src/game_world_night.cpp # day/night helpers + RT + lantern + renderGameAndPause
    src/game_ui.cpp        # menus, slot browser, confirm dialog, badge
    src/game_fx.cpp        # attack VFX art load + spawn / update / draw
    src/game_save.cpp      # SaveState ⇄ run bridge + slot store wrappers
    src/game_selftest.cpp  # APOC_* self-test harnesses (see tests below)
    src/game_selftest_night.cpp # APOC_NIGHT_TEST harness
    src/game_selftest_slots.cpp # APOC_SLOTS_TEST harness
    src/game_selftest_items.cpp # APOC_ITEMS_TEST harness part 1 (step B)
    src/game_selftest_content.cpp # APOC_ITEMS_TEST part 2 (content batch)
    src/game_selftest_torch.cpp # APOC_TORCH_TEST harness (3e)
    src/game_selftest_debug.cpp # APOC_DEBUG_TEST harness (task 6)
    src/game_selftest_render.cpp # APOC_RENDER_TEST harness (text sharpness)
    src/audio.cpp
    src/player.cpp
    src/player_sprites.cpp
    src/world.cpp
    src/district.cpp
    src/survival.cpp
    src/items.cpp
    src/enemy.cpp
    src/save.cpp         # payload codec: saveWrite/saveRead + value gates
    src/save_store.cpp   # slot store: filename keys, scans, prune, migrate
    src/options.cpp      # player options file (settings persistence)
    src/resources.cpp
    src/display_check.cpp
    src/ui.cpp           # menus/browser/confirm + shared UI helpers
    src/ui_craft.cpp     # craft + debug panels (split from ui.cpp)
    src/story.cpp        # opening narration + death epilogue (pure data)
    src/game_craft.cpp   # craft+debug panel lifecycles (split from game_ui)
    src/ui_hud.cpp        # HUD layer split out of ui.cpp (see ui.hpp file map)
    src/postfx.cpp
    src/sprite_selftest.cpp
)
target_include_directories(Apocalypse PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
# CMAKE_DL_LIBS: dlopen() for the pre-flight X11 display probe (empty where
# dlopen lives in libc, "dl" on platforms that still ship a separate libdl).
target_link_libraries(Apocalypse PRIVATE SFML::Graphics SFML::Audio ${CMAKE_DL_LIBS})

# Portable-build RPATH (off by default: it belongs to `make_portable.py`, not
# to a developer's build).
#
# Why it exists: a package that ships its own libs in lib/ next to the
# executable must tell the loader where to find them. $ORIGIN is expanded by
# the *dynamic loader* at run time, so the game keeps working no matter where
# the player unpacks the tarball. Without this the binary would silently pick
# up the system's SFML instead of the bundled one — or refuse to start.
#
# Why it is an option: writing an RPATH into the developer's binary changes
# nothing here (no lib/ exists, so the path resolves to nothing) but it would
# make `ldd build/Apocalypse` lie about which libraries are in use, and the
# portability script reads ldd to decide what to bundle. So: opt-in, and the
# packager turns it on when it builds.
option(APOC_PORTABLE_RPATH
       "Embed $ORIGIN/lib in the executable's RPATH (for make_portable.py)" OFF)
# ELF-only: $ORIGIN is the dynamic loader's own token on Linux/BSD, and
# --disable-new-dtags is a GNU-ld flag. macOS uses @executable_path and picks
# rpath up from the dylib install names instead (see make_portable.py), so
# guarding this with UNIX AND NOT APPLE keeps `cmake` green there without
# changing a single line of the Linux packaging behaviour above.
if(APOC_PORTABLE_RPATH AND UNIX AND NOT APPLE)
    # Two properties, one purpose — the loader's rules differ in a way that
    # decides whether the game starts at all:
    #
    #   DT_RUNPATH (the modern default) applies ONLY to the executable's own
    #   direct dependencies. libharfbuzz.so.0 is a dependency of libfreetype,
    #   not of the game, so a RUNPATH-only binary cannot find the bundled
    #   copy and dies with "error while loading shared libraries:
    #   libharfbuzz.so.0" — even though the file IS in lib/. Only run.sh's
    #   LD_LIBRARY_PATH (which does apply transitively) rescues it, so the
    #   game only works if the player launches it the documented way.
    #
    #   DT_RPATH (the old tag) IS applied transitively, so $ORIGIN/lib is
    #   consulted for every library in the whole graph. --disable-new-dtags
    #   asks for it; without that flag CMake emits RUNPATH and the bare
    #   executable breaks for anyone who double-clicks it instead of run.sh.
    #
    # Both flavours are still written: CMake 3.20 writes RPATH where
    # BUILD_RPATH is empty, newer CMake prefers RUNPATH, and a loader honours
    # whichever tag it finds. Belt and braces, because "it works when you use
    # run.sh" is a weaker promise than "it works".
    set_target_properties(Apocalypse PROPERTIES
        BUILD_RPATH "\$ORIGIN/lib"
        BUILD_RPATH_USE_ORIGIN TRUE
        INSTALL_RPATH "\$ORIGIN/lib")
    target_link_options(Apocalypse PRIVATE -Wl,--disable-new-dtags)
endif()

# 可选：构建后把资源拷贝到可执行文件目录，避免依赖相对路径
# Use a custom target (not POST_BUILD) so asset-only changes still sync
# without relinking the executable.
add_custom_target(copy_assets ALL
    COMMAND ${CMAKE_COMMAND} -E copy_directory
            "${CMAKE_CURRENT_SOURCE_DIR}/models"
            "$<TARGET_FILE_DIR:Apocalypse>/models"
    COMMAND ${CMAKE_COMMAND} -E copy_directory
            "${CMAKE_CURRENT_SOURCE_DIR}/fonts"
            "$<TARGET_FILE_DIR:Apocalypse>/fonts"
    COMMAND ${CMAKE_COMMAND} -E copy_directory
            "${CMAKE_CURRENT_SOURCE_DIR}/sounds"
            "$<TARGET_FILE_DIR:Apocalypse>/sounds"
    COMMAND ${CMAKE_COMMAND} -E copy_directory
            "${CMAKE_CURRENT_SOURCE_DIR}/shaders"
            "$<TARGET_FILE_DIR:Apocalypse>/shaders"
    COMMENT "Copying models/, fonts/, sounds/ and shaders/ next to executable"
    VERBATIM)
add_dependencies(copy_assets Apocalypse)

# ── CTest: one `ctest` runs every APOC_* self-test harness ────────────────
# Each harness is an env-var hook inside the game binary (the established
# APOC_* pattern, game_selftest.cpp): it runs BEFORE the main loop and
# exits 0 = pass / 1 = fail. main.cpp probes the display first (display_check)
# and exits 77 when none is reachable — CTest's SKIP_RETURN_CODE, so a
# display-gated test SKIPS instead of failing on a headless machine
# (SKIP_REGULAR_EXPRESSION stays as a belt-and-braces for the message).
enable_testing()
set(_APOC_SKIP_NO_DISPLAY "Cannot open a window")   # display_check.cpp wording
foreach(_t SAVE SLOTS AUDIO COLLISION NIGHT ITEMS TORCH DEBUG RENDER)
    string(TOLOWER "${_t}" _tlow)
    add_test(NAME ${_tlow}
             COMMAND Apocalypse
             WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
    set_tests_properties(${_tlow} PROPERTIES
        ENVIRONMENT "APOC_${_t}_TEST=1"
        SKIP_RETURN_CODE 77
        SKIP_REGULAR_EXPRESSION "${_APOC_SKIP_NO_DISPLAY}"
        # These harnesses finish in well under a second; a two-minute ceiling
        # turned a hang into a two-minute silence. A hang is a bug, so make it
        # fail like one.
        TIMEOUT 45)
endforeach()

# UI font coverage gate (rule 4): every Chinese/English string literal must
# have a glyph in fonts/NotoSansCJKsc-Regular.otf. The script re-runs itself
# under `uv run --with fonttools` when the interpreter lacks fontTools, and
# exits 77 (SKIP) when neither is available — a missing checker SKIPS, it
# never fakes a pass. Exits 1 on a real missing glyph.
find_package(Python3 COMPONENTS Interpreter)

# A cached interpreter path goes stale whenever the system Python moves (a
# mise/uv shim bump is enough): the gates then report "Could not find
# executable ... python3.14" and, worse, count as FAILED rather than skipped
# even though nothing is wrong with the code. Re-resolve once instead.
if(NOT Python3_Interpreter_FOUND)
    # The cached path may simply be stale (the system Python moved): drop both
    # the public and the internal cache entries and search ONCE more before
    # concluding that Python is missing.
    unset(Python3_EXECUTABLE CACHE)
    unset(Python3_EXECUTABLE)
    unset(_Python3_EXECUTABLE CACHE)
    find_package(Python3 COMPONENTS Interpreter)
endif()
if(Python3_Interpreter_FOUND)
    # Hoisted so the COMMAND lines stay within the 100-col format width
    # (.cmake-format.yaml) — the paths are long enough to blow past it inline.
    set(_font_gate "${CMAKE_CURRENT_SOURCE_DIR}/tools/check_font_coverage.py")
    set(_lint_gate "${CMAKE_CURRENT_SOURCE_DIR}/tools/lint_python.py")
    set(_art_gate "${CMAKE_CURRENT_SOURCE_DIR}/tools/verify_art.py")

    add_test(NAME font
             COMMAND "${Python3_EXECUTABLE}" "${_font_gate}"
             WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
    set_tests_properties(font PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 120)

    # Python lint gate: tools/*.py against the committed tools/ruff.toml.
    # Same 0/1/77 convention as `font` — passes through a real finding, and
    # SKIPs (not fails) when ruff/uv cannot be obtained, so an offline or
    # sandboxed machine reports "did not run" instead of a red build.
    add_test(NAME lint
             COMMAND "${Python3_EXECUTABLE}" "${_lint_gate}"
             WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
    set_tests_properties(lint PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 300)

    # Art gate: item icons (models/things) AND the world sprites
    # (models/npc, models/chests) — sizes, transparency, and the ANCHOR
    # contract the renderer relies on (NPC feet on the bottom edge). See the
    # script's docstring for why each property is measurable. Pillow is pulled
    # through uv; the usual 0/1/77 convention applies.
    add_test(NAME art
             COMMAND "${Python3_EXECUTABLE}" "${_art_gate}"
             WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
    set_tests_properties(art PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 300)
endif()
