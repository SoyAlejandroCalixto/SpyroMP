cmake_minimum_required(VERSION 3.20)
set(PSXRECOMP_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/psxrecomp" CACHE PATH
    "Path to psxrecomp")
if(NOT EXISTS "${PSXRECOMP_ROOT}/runtime/runtime.cmake")
    message(FATAL_ERROR
        "PSXRecomp runtime is missing: ${PSXRECOMP_ROOT}/runtime/runtime.cmake\n"
        "This project expects the psxrecomp framework checkout at ${PSXRECOMP_ROOT}.\n"
        "Run: git submodule update --init --recursive\n"
        "If psxrecomp/ is not a submodule, set -DPSXRECOMP_ROOT=<path-to-psxrecomp>.")
endif()

project(Spyro2NTSCRecomp LANGUAGES C CXX)

# --- Opt-in product surfaces (OFF by default in the framework) -------------
# Scaffold prompts / flags fill these. Without recomp-ui, PSX_RECOMP_UI is OFF.
# The wizard (WIZARD_CMAKE_BLOCK / ENABLE_SETUP_WIZARD) is the first-run disc
# picker; releases are compiled from the committed generated/ C, so it never
# needs to generate or rebuild anything on a player's machine.
# recomp-ui submodule present (PSX_RECOMP_UI defaults ON).
# Full netplay UI — enable after adding recomp-ui + testing:
# if(EXISTS "${PSXRECOMP_ROOT}/lib/recomp-net/CMakeLists.txt")
#     set(PSX_NETPLAY ON CACHE BOOL "…" FORCE)
# endif()
set(PSX_SETUP_WIZARD ON CACHE BOOL
    "Advertise first-run setup wizard + Generate & rebuild in recomp-ui" FORCE)
include("${PSXRECOMP_ROOT}/runtime/runtime.cmake")

# This project's own mod catalog. The FRAMEWORK stages it -- together with its
# builtin psx.* packages -- into <exe-dir>/mods/bundled, and refuses to
# configure if a catalog exists here but is not declared. Shared Internal
# Resolution is included even with a builtin allowlist, enabled at 4x on fresh
# profiles, with 1x..32x choices; do not supply a title-local copy of that id.
# Never copy the catalog by hand: five titles did, and framework 4cc04be3's rename of the staged
# directory broke all five silently (bead beads-eio.3.101).
set(PSX_PRELOADED_MODS "${CMAKE_CURRENT_SOURCE_DIR}/mods/preloaded")
if(NOT IS_DIRECTORY "${PSX_PRELOADED_MODS}")
    set(PSX_PRELOADED_MODS "NONE")
endif()

psxrecomp_add_game_runtime(psx-runtime
    PRELOADED_MODS_DIR "${PSX_PRELOADED_MODS}"
    # ENABLE_NETPLAY_IF_PRESENT
    # NETPLAY_LOBBY_URL "ws://netplay.retcomm.net:8765"
    ENABLE_SETUP_WIZARD
    WINDOW_TITLE "Spyro 2: Ripto's Rage!"
    EXE_NAME "Spyro2NTSC"
    DEFAULT_GAME_CONFIG_PATH "game.toml"
    MAX_PLAYERS 1
    # LAUNCHER_BOXART "${CMAKE_CURRENT_SOURCE_DIR}/launcher_assets/img/boxart.tga"
    APP_ICON "${CMAKE_CURRENT_SOURCE_DIR}/assets/psxrecomp.ico"
    LAUNCHER_THEME "${CMAKE_CURRENT_SOURCE_DIR}/assets/spyro/theme_game.ini"
    # Committed game C (psxrecomp_cli.py generate; git add generated). Release
    # CI configures with -DPSXRECOMP_REQUIRE_GAME_C=ON so a checkout without
    # it fails instead of building a setup host.
    GEN_MARKER "generated/SCUS_944.25_dispatch.c"
    GEN_FULL_GLOB "generated/SCUS_944.25_full_*.c"
    CODEGEN_SETUP_SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/codegen_setup.c"
    EXTRAS_SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/spyro_mp.c" "${CMAKE_CURRENT_SOURCE_DIR}/spyro_mp_net.cpp" "${CMAKE_CURRENT_SOURCE_DIR}/spyro_mp_world.c" "${CMAKE_CURRENT_SOURCE_DIR}/spyro_title.c" "${CMAKE_CURRENT_SOURCE_DIR}/spyro_widescreen.c" "${CMAKE_CURRENT_SOURCE_DIR}/spyro_crop.c" "${CMAKE_CURRENT_SOURCE_DIR}/spyro_menu.cpp" "${CMAKE_CURRENT_SOURCE_DIR}/spyro_menu_ui.cpp" "${CMAKE_CURRENT_SOURCE_DIR}/spyro_savestate_ui.cpp" "${CMAKE_CURRENT_SOURCE_DIR}/spyro_pixel_ui.cpp" "${CMAKE_CURRENT_SOURCE_DIR}/spyro_controls.cpp" "${CMAKE_CURRENT_SOURCE_DIR}/spyro_mp_page.cpp"
)

set_source_files_properties("${CMAKE_CURRENT_SOURCE_DIR}/spyro_widescreen.c"
    PROPERTIES COMPILE_DEFINITIONS "SPYRO_WS_CAMERA_HOOK=0x80015784u;SPYRO_WS_CAMERA_WORD=0x2604FFF0u;SPYRO_WS_CAMERA_REG=16;SPYRO_WS_MATRIX_A=-0x30;SPYRO_WS_MATRIX_B=-0x44;SPYRO_WS_STATE_ADDR=0x800681C8u;SPYRO_WS_STATES=0x179Fu;SPYRO_WS_LEVEL_ADDR=0x80066F90u")

# Which game the in-game menu belongs to (title, gem colours).
set_source_files_properties("${CMAKE_CURRENT_SOURCE_DIR}/spyro_crop.c"
    PROPERTIES COMPILE_DEFINITIONS "SPYRO_CROP_ROWS=12")
set_source_files_properties("${CMAKE_CURRENT_SOURCE_DIR}/spyro_menu_ui.cpp"
    PROPERTIES COMPILE_DEFINITIONS "SPYRO_GAME=2")

# Stage runtime configs next to the exe for direct build/ launches. Only copy
# files that exist — never fail POST_BUILD when game_options.toml is absent.
foreach(_PSX_RUNTIME_CONFIG game.toml game_options.toml)
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/${_PSX_RUNTIME_CONFIG}")
        add_custom_command(TARGET psx-runtime POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${CMAKE_CURRENT_SOURCE_DIR}/${_PSX_RUNTIME_CONFIG}"
                "$<TARGET_FILE_DIR:psx-runtime>/${_PSX_RUNTIME_CONFIG}"
            COMMENT "Staging ${_PSX_RUNTIME_CONFIG}"
            VERBATIM)
    endif()
endforeach()

# Spyro Recomp Trilogy assets (in-game menu font) next to the executable.
add_custom_command(TARGET psx-runtime POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${CMAKE_CURRENT_SOURCE_DIR}/assets/spyro"
        "$<TARGET_FILE_DIR:psx-runtime>/assets/spyro"
    COMMENT "Staging Spyro Recomp Trilogy assets"
    VERBATIM)

# Multiplayer rooms talk HTTPS to the room finder Worker (spyro_mp_net.cpp).
if(WIN32)
    target_link_libraries(psx-runtime PRIVATE winhttp)
endif()
