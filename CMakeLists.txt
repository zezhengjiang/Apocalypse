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

# Strict-but-quiet baseline for this project's sources.
add_compile_options(-Wall -Wextra -Wpedantic)

# FIX: g++ without -pipe writes its intermediate assembly to /tmp/<pid>.s —
# when /tmp is full the build dies with "fatal error: error writing to
# /tmp/xxx.s: Disk quota exceeded". -pipe feeds cc1's output straight to the
# assembler through a pipe, so compilation touches no /tmp files at all.
add_compile_options(-pipe)

add_executable(Apocalypse
    src/main.cpp
    src/game.cpp           # ctor, run() main loop, startRun
    src/game_assets.cpp    # item artwork + Water's load-time bg strip
    src/game_input.cpp     # handleEvents / onKeyPressed / modal keys+clicks
    src/game_update.cpp    # updateGame and its ordered sub-steps
    src/game_render.cpp    # world draws, day/night, scene RT, HUD frame
    src/game_ui.cpp        # menus, slot browser, confirm dialog, badge
    src/game_fx.cpp        # attack VFX art load + spawn / update / draw
    src/game_save.cpp      # SaveState ⇄ run bridge + slot store wrappers
    src/game_selftest.cpp  # APOC_* self-test harnesses (see tests below)
    src/audio.cpp
    src/player.cpp
    src/player_sprites.cpp
    src/world.cpp
    src/district.cpp
    src/survival.cpp
    src/items.cpp
    src/enemy.cpp
    src/save.cpp
    src/resources.cpp
    src/display_check.cpp
    src/ui.cpp
    src/postfx.cpp
    src/sprite_selftest.cpp
)
target_include_directories(Apocalypse PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
# CMAKE_DL_LIBS: dlopen() for the pre-flight X11 display probe (empty where
# dlopen lives in libc, "dl" on platforms that still ship a separate libdl).
target_link_libraries(Apocalypse PRIVATE SFML::Graphics SFML::Audio ${CMAKE_DL_LIBS})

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
