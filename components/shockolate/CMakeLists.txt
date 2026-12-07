# Shockolate (System Shock) as an ESP-IDF component.
#
# The engine sources come unmodified from the ss/ submodule. The source lists
# are read from upstream's own CMakeLists.txt files so that an upstream update
# picks up added or removed files. Upstream's SDL2 and SDL_mixer come from
# shim/ (the declarations) and port/ (the badge implementation) instead.

set(SS ${CMAKE_CURRENT_LIST_DIR}/ss)
set(SS_SRC ${SS}/src)

# Read a "set(NAME ... )" source list out of an upstream CMakeLists.txt.
function(ss_read_list out cmake_file list_name prefix)
    file(READ ${cmake_file} contents)
    string(REGEX MATCH "set\\(${list_name}[ \t\r\n]+([^)]*)\\)" _ "${contents}")
    string(REGEX REPLACE "[ \t\r\n]+" ";" items "${CMAKE_MATCH_1}")
    list(FILTER items INCLUDE REGEX "\\.(c|cc|cpp)$")
    list(TRANSFORM items PREPEND ${prefix}/)
    set(${out} ${items} PARENT_SCOPE)
endfunction()

set(engine_srcs "")
# The same libraries upstream links, except SND (upstream leaves it out too)
# and ADLMIDI: the music synthesizer comes from components/adlmidi, which
# the Descent port shares.
foreach(lib 2D GR 3D AFILE DSTRUCT FIX INPUT LG PALETTE RES RND UI FIXPP EDMS VOX)
    ss_read_list(lib_srcs ${SS_SRC}/Libraries/CMakeLists.txt ${lib}_SRC ${SS_SRC}/Libraries)
    list(APPEND engine_srcs ${lib_srcs})
endforeach()
ss_read_list(mac_srcs ${SS}/CMakeLists.txt MAC_SRC ${SS})
ss_read_list(game_srcs ${SS}/CMakeLists.txt GAME_SRC ${SS})
list(APPEND engine_srcs ${mac_srcs} ${game_srcs})
if(NOT game_srcs OR NOT mac_srcs)
    message(FATAL_ERROR "Could not read the Shockolate source lists. Run: git submodule update --init")
endif()
# No OpenGL renderer on the badge: MacSrc/OpenGL.h has stubs without USE_OPENGL.
list(FILTER engine_srcs EXCLUDE REGEX "OpenGL\\.cc$")

# Upstream's CMake writes the version header; do the same here.
set(PROJECT_VERSION "0.7.8")
set(PROJECT_REVERSION_STRING "-tanmatsu")
configure_file(${SS_SRC}/GameSrc/Headers/shockolate_version.h.in
               ${CMAKE_CURRENT_BINARY_DIR}/generated/shockolate_version.h)

set(port_srcs
    port/shock_tanmatsu.c
    port/sdl_audio.c
    port/sdl_input.c
    port/sdl_system.c
    port/sdl_video.c
    port/display.c
    port/audio.c
    port/sdlog.c
    port/crashlog.c
    port/movie_tanmatsu.c
    port/profiler.c
    port/fastmath.c
    port/fastmap.c
    port/fastper.c
    port/fastlin.c
    port/fastscl.c
    port/fastmono.c
    port/fastcopy.c
)

idf_component_register(
    SRCS ${engine_srcs} ${port_srcs}
    INCLUDE_DIRS port
    PRIV_INCLUDE_DIRS
        shim
        ${CMAKE_CURRENT_BINARY_DIR}/generated
        ${SS_SRC}/Libraries/2D/Source
        ${SS_SRC}/Libraries/2D/Source/GR
        ${SS_SRC}/Libraries/2D/Source/Clip
        ${SS_SRC}/Libraries/2D/Source/Flat8
        ${SS_SRC}/Libraries/2D/Source/Gen
        ${SS_SRC}/Libraries/2D/Source/RSD
        ${SS_SRC}/Libraries/3D/Source
        ${SS_SRC}/Libraries/AFILE/Source
        ${SS_SRC}/Libraries/DSTRUCT/Source
        ${SS_SRC}/Libraries/EDMS/Source
        ${SS_SRC}/Libraries/EDMS/Source/MODELS
        ${SS_SRC}/Libraries/FIX/Source
        ${SS_SRC}/Libraries/FIXPP/Source
        ${SS_SRC}/Libraries/INPUT/Source
        ${SS_SRC}/Libraries/PALETTE/Source
        ${SS_SRC}/Libraries/RES/Source
        ${SS_SRC}/Libraries/UI/Source
        ${SS_SRC}/Libraries/RND/Source
        ${SS_SRC}/Libraries/VOX/Source
        ${SS_SRC}/Libraries/SND/Source
        ${SS_SRC}/Libraries/H
        ${SS_SRC}/Libraries/LG/Source
        ${SS_SRC}/Libraries/LG/Source/LOG/src
        ${SS_SRC}/GameSrc/Headers
        ${SS_SRC}/MacSrc
        ${SS_SRC}/MusicSrc
    PRIV_REQUIRES adlmidi badge-bsp esp_driver_dma esp_driver_gptimer esp_driver_i2s esp_lcd esp_driver_ppa esp_mm esp_timer
    LDFRAGMENTS linker.lf
)

target_compile_definitions(${COMPONENT_LIB} PRIVATE
    SVGA_SUPPORT
    USE_SDL_MIXER=1
    __STDC_LIMIT_MACROS
)

target_compile_options(${COMPONENT_LIB} PRIVATE
    -fsigned-char       # the engine was written for compilers with signed char
    -fno-strict-aliasing
    -O2
)
# Options for upstream's sources:
#  - no warnings: upstream code is not ours to fix;
#  - -fpermissive: GCC 14 made old C sloppiness (implicit declarations,
#    int/pointer mixes) errors; upstream's desktop compilers still accept it;
#  - int32_t as int: on riscv32-esp-elf int32_t is long, so upstream's
#    "int f()" definitions of "int32_t f()" prototypes conflict. Same size,
#    same calling convention;
#  - fgetc/fputc without the stream lock: copy_file() (GameSrc/gamewrap.c)
#    copies the saved game byte by byte for a new game, a save and a load,
#    and only the game task uses the engine's files.
set(engine_opts
    -w
    "$<$<COMPILE_LANGUAGE:C>:-fpermissive>"
    -U__INT32_TYPE__ -D__INT32_TYPE__=int
    -U__UINT32_TYPE__ "-D__UINT32_TYPE__=unsigned int"
    "$<$<COMPILE_LANGUAGE:C>:-Dfgetc=getc_unlocked;-Dfputc=putc_unlocked>"
)
# fix_mul() and fix_mul_asm_safe() inline (port/fix_inline.h), except in fix.c,
# which keeps the out-of-line definitions.
set(fix_inline -include ${CMAKE_CURRENT_LIST_DIR}/port/fix_inline.h)
set_source_files_properties(${engine_srcs} PROPERTIES COMPILE_OPTIONS "${engine_opts};${fix_inline}")
# Port code that uses the engine's own headers is built like the engine.
set_source_files_properties(port/movie_tanmatsu.c port/fastmath.c port/fastmap.c port/fastper.c port/fastlin.c port/fastscl.c port/fastmono.c port/fastcopy.c PROPERTIES COMPILE_OPTIONS "${engine_opts}")
# Upstream builds the game and Mac sources with a precompiled header, and some of
# them rely on what it includes.
set_source_files_properties(${game_srcs} ${mac_srcs} PROPERTIES COMPILE_OPTIONS
    "${engine_opts};${fix_inline};-include;${SS_SRC}/GameSrc/Headers/precompiled.h")
set_source_files_properties(${SS_SRC}/Libraries/FIX/Source/fix.c PROPERTIES COMPILE_OPTIONS "${engine_opts}")

# exit() and critical_error() go back to the launcher, and relative paths are taken from the
# game folder on the SD card (port/shock_tanmatsu.c). Movies are opened with one
# copy in memory (port/movie_tanmatsu.c). fix_div() and g3_vec_mag() get exact
# faster versions (port/fastmath.c), and the lit wall and floor texture mappers
# exact faster loops (port/fastmap.c, through their init functions), as do the lit
# perspective (port/fastper.c) and linear (port/fastlin.c) mappers. So do the
# bitmap scaler (port/fastscl.c) and transparent mono bitmaps, which draw the
# text (port/fastmono.c). The copy of the 3D view to the screen writes the
# next frame's clear behind it (port/fastcopy.c).
foreach(sym exit fopen open opendir stat access unlink remove rename mkdir critical_error AfilePrepareRes
        fix_div fix_mul_div fix_div_16_16_3 fix_sqrt g3_vec_mag g3_vec_normalize
        gri_opaque_lit_wall1d_umap_init gri_opaque_lit_wall_umap_init gri_trans_lit_wall_umap_init
        gri_opaque_lit_floor_umap_init gri_trans_lit_floor_umap_init
        gri_opaque_lit_per_umap_hscan_init gri_opaque_lit_per_umap_vscan_init
        gri_trans_lit_per_umap_hscan_init gri_trans_lit_per_umap_vscan_init
        gri_opaque_lit_lin_umap_init gri_trans_lit_lin_umap_init
        gri_opaque_scale_umap_init gri_trans_scale_umap_init gri_trans_solid_scale_umap_init
        gri_opaque_clut_scale_umap_init gri_trans_clut_scale_umap_init flat8_mono_ubitmap
        flat8_clear flat8_flat8_ubitmap Fast_Slot_Copy Fast_FullScreen_Copy SDL_FreeSurface)
    target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=${sym}")
endforeach()
# Keep a crash report for the next run (port/crashlog.c), and log the
# resource files the engine opens (port/shock_tanmatsu.c)
if(NOT SHOCK_RELEASE)
    target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=esp_panic_handler" "-Wl,--wrap=ResOpenResFile")
endif()
