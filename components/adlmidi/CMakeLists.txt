# libADLMIDI (https://github.com/Wohlstand/libADLMIDI), the OPL3 FM MIDI
# synthesizer, as an ESP-IDF component for the ESP32-P4 badges.
#
# The sources come unmodified from the libADLMIDI/ submodule. Only the DOSBox
# OPL3 emulator is built: it sounds close to the real chip at a fraction of
# the CPU time of Nuked OPL3. Asking for another emulator fails, and the
# player keeps DOSBox.
#
# Embedded banks: all of them by default (about 500 KB of source). A project
# can embed only the banks it uses, by libADLMIDI's bank numbers, before
# project() in its top-level CMakeLists.txt:
#
#   idf_build_set_property(ADLMIDI_BANKS "0;45")
#
# The bank database is then generated at configure time with libADLMIDI's
# gen_adldata, built for the host. adl_setBank() keeps taking the original
# bank numbers (adlmidi_tanmatsu.c maps them).
#
# The emulator's sample generation runs from IRAM, and the emulated chips
# live in internal RAM (adlmidi_internal_new.h), so neither competes with
# the game for the flash and PSRAM cache. Turn that off with
#   idf_build_set_property(ADLMIDI_IRAM OFF)
#
# adl_setRunAtPcmRate() is fixed to work in any order (adlmidi_pcm_rate.c).
# With it, a chip runs at the player's sample rate instead of its own
# 49716 Hz: adl_init(22050) then costs less than half of the CPU time.
#
# Smaller builds:
#   idf_build_set_property(ADLMIDI_SEQUENCER OFF)
#     No file player (adl_openData(), adl_play()): only the real-time API
#     (adl_rt_*() and adl_generate()), for a game with its own sequencer.
#   idf_build_set_property(ADLMIDI_XMI OFF)
#     The file player reads MIDI, MUS and HMI/HMP, but not XMI.

set(A ${CMAKE_CURRENT_LIST_DIR}/libADLMIDI)
if(NOT EXISTS ${A}/src/adlmidi.cpp)
    message(FATAL_ERROR "libADLMIDI is missing. Run: git submodule update --init")
endif()

idf_build_get_property(adlmidi_banks ADLMIDI_BANKS)
idf_build_get_property(adlmidi_iram ADLMIDI_IRAM)
idf_build_get_property(adlmidi_sequencer ADLMIDI_SEQUENCER)
idf_build_get_property(adlmidi_xmi ADLMIDI_XMI)
foreach(opt adlmidi_iram adlmidi_sequencer adlmidi_xmi)
    if("${${opt}}" STREQUAL "")
        set(${opt} ON)
    endif()
endforeach()

set(gen ${CMAKE_CURRENT_BINARY_DIR}/instdb)
set(inst_db ${A}/src/inst_db.cpp)
set(extra_srcs "")
set(extra_defs "")

if(adlmidi_banks AND NOT CMAKE_BUILD_EARLY_EXPANSION)
    idf_build_get_property(python PYTHON)
    file(MAKE_DIRECTORY ${gen})

    # gen_adldata, for the host. It renders each instrument with the DOSBox
    # emulator to measure how long its notes sound.
    set(gen_srcs
        ${A}/utils/gen_adldata/gen_adldata.cc
        ${A}/utils/gen_adldata/progs_cache.cpp
        ${A}/utils/gen_adldata/measurer.cpp
        ${A}/utils/gen_adldata/ini/ini_processing.cpp
        ${A}/src/chips/dosbox_opl3.cpp
        ${A}/src/chips/dosbox/dbopl.cpp
    )
    set(gen_tool ${gen}/gen_adldata)
    set(gen_tool_stamp ${gen}/gen_adldata.rev)
    execute_process(COMMAND git -C ${A} rev-parse HEAD OUTPUT_VARIABLE adlmidi_rev
                    OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
    set(old_rev "")
    if(EXISTS ${gen_tool_stamp})
        file(READ ${gen_tool_stamp} old_rev)
    endif()
    if(NOT EXISTS ${gen_tool} OR NOT "${old_rev}" STREQUAL "${adlmidi_rev}")
        find_program(host_cxx NAMES c++ g++ clang++ NO_CMAKE_FIND_ROOT_PATH)
        if(NOT host_cxx)
            message(FATAL_ERROR "ADLMIDI_BANKS needs a C++ compiler for the host (c++, g++ or clang++)")
        endif()
        message(STATUS "adlmidi: building gen_adldata with ${host_cxx}")
        execute_process(
            COMMAND ${host_cxx} -O2 -std=c++11 -w -DADLMIDI_DISABLE_NUKED_EMULATOR -DADL_GENDATA_MINIFY
                    -I${A}/src ${gen_srcs} -o ${gen_tool} -lpthread -lm
            RESULT_VARIABLE res)
        if(NOT res EQUAL 0)
            message(FATAL_ERROR "adlmidi: building gen_adldata failed")
        endif()
        file(WRITE ${gen_tool_stamp} "${adlmidi_rev}")
    endif()

    # A banks.ini with only the wanted banks, and the database made from it.
    # Made again when the list or libADLMIDI changes.
    set(gen_stamp ${gen}/banks.list)
    set(want "${adlmidi_banks} ${adlmidi_rev}")
    set(have "")
    if(EXISTS ${gen_stamp})
        file(READ ${gen_stamp} have)
    endif()
    if(NOT EXISTS ${gen}/inst_db.cpp OR NOT EXISTS ${gen}/adlmidi_bank_map.h OR NOT "${have}" STREQUAL "${want}")
        message(STATUS "adlmidi: embedding banks ${adlmidi_banks}")
        string(REPLACE ";" " " banks_args "${adlmidi_banks}")
        separate_arguments(banks_args)
        execute_process(
            COMMAND ${python} ${CMAKE_CURRENT_LIST_DIR}/tools/subset_banks.py
                    ${A}/banks.ini ${gen}/banks.ini ${gen}/adlmidi_bank_map.h ${banks_args}
            RESULT_VARIABLE res)
        if(NOT res EQUAL 0)
            message(FATAL_ERROR "adlmidi: ADLMIDI_BANKS lists a bank that libADLMIDI does not have")
        endif()
        # The measurements of all banks come with libADLMIDI; start from them.
        file(COPY_FILE ${A}/fm_banks/adldata-cache.dat ${gen}/adldata-cache.dat)
        execute_process(
            COMMAND ${gen_tool} ${gen}/banks.ini ${gen}/inst_db.cpp ${gen}/adldata-cache.dat
            WORKING_DIRECTORY ${gen}
            OUTPUT_FILE ${gen}/gen_adldata.log ERROR_FILE ${gen}/gen_adldata.log
            RESULT_VARIABLE res)
        if(NOT res EQUAL 0)
            message(FATAL_ERROR "adlmidi: gen_adldata failed, see ${gen}/gen_adldata.log")
        endif()
        file(WRITE ${gen_stamp} "${want}")
    endif()
    set(inst_db ${gen}/inst_db.cpp)
    list(APPEND extra_srcs adlmidi_tanmatsu.c)
    list(APPEND extra_defs ADLMIDI_TANMATSU_BANK_SUBSET)
endif()

set(srcs
    ${A}/src/adlmidi.cpp
    ${A}/src/adlmidi_load.cpp
    ${A}/src/adlmidi_midiplay.cpp
    ${A}/src/adlmidi_opl3.cpp
    ${A}/src/adlmidi_private.cpp
    ${A}/src/wopl/wopl_file.c
    ${A}/src/chips/dosbox_opl2.cpp
    ${A}/src/chips/dosbox_opl3.cpp
    ${A}/src/chips/dosbox/dbopl.cpp
    ${A}/src/models/model_ail.c
    ${A}/src/models/model_apogee.c
    ${A}/src/models/model_dmx.c
    ${A}/src/models/model_generic.c
    ${A}/src/models/model_hmi_sos.c
    ${A}/src/models/model_msadlib.c
    ${A}/src/models/model_oconnell.c
    ${A}/src/models/model_win9x.c
    ${inst_db}
    adlmidi_pcm_rate.c
)

set(public_defs "")
if(adlmidi_sequencer)
    list(APPEND srcs ${A}/src/adlmidi_sequencer.cpp)
    list(APPEND extra_defs ENABLE_END_SILENCE_SKIPPING)
    if(NOT adlmidi_xmi)
        list(APPEND public_defs BWMIDI_DISABLE_XMI_SUPPORT)
    endif()
else()
    list(APPEND public_defs ADLMIDI_DISABLE_MIDI_SEQUENCER BWMIDI_DISABLE_XMI_SUPPORT)
endif()

set(ldfragments "")
if(adlmidi_iram)
    set(ldfragments linker.lf)
    list(APPEND extra_srcs adlmidi_alloc.cpp)
endif()

idf_component_register(
    SRCS ${srcs} ${extra_srcs}
    INCLUDE_DIRS libADLMIDI/include
    PRIV_INCLUDE_DIRS ${A}/src ${gen}
    LDFRAGMENTS ${ldfragments}
)

target_compile_definitions(${COMPONENT_LIB}
    PUBLIC
        # Only the DOSBox emulator
        ADLMIDI_DISABLE_NUKED_EMULATOR
        ADLMIDI_DISABLE_OPAL_EMULATOR
        ADLMIDI_DISABLE_JAVA_EMULATOR
        ADLMIDI_DISABLE_ESFMU_EMULATOR
        ADLMIDI_DISABLE_MAME_OPL2_EMULATOR
        ADLMIDI_DISABLE_YMFM_EMULATOR
        ${public_defs}
    PRIVATE
        ${extra_defs}
)
target_compile_options(${COMPONENT_LIB} PRIVATE -O2 -w)
if(adlmidi_iram)
    # The files that create the chips allocate them in internal RAM.
    set_property(SOURCE ${A}/src/adlmidi_opl3.cpp ${A}/src/chips/dosbox_opl3.cpp APPEND PROPERTY
        COMPILE_OPTIONS -include ${CMAKE_CURRENT_LIST_DIR}/adlmidi_internal_new.h)
endif()
# libADLMIDI throws std::bad_alloc (structures/pl_list.tcc), so it needs
# exceptions even in an app without CONFIG_COMPILER_CXX_EXCEPTIONS. There,
# ESP-IDF's __cxa_throw aborts, which is fine for running out of memory.
target_compile_options(${COMPONENT_LIB} PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:-fexceptions>")

# adl_setRunAtPcmRate() works in any order (adlmidi_pcm_rate.c).
target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=adl_setRunAtPcmRate")
if(adlmidi_banks)
    # adl_setBank() takes libADLMIDI's bank numbers (adlmidi_tanmatsu.c).
    target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=adl_setBank")
endif()
