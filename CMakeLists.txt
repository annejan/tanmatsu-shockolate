cmake_minimum_required(VERSION 3.10)
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
# make build RELEASE=1: leave out the debugging aids (see the Makefile)
if(SHOCK_RELEASE)
    idf_build_set_property(COMPILE_DEFINITIONS "SHOCK_RELEASE" APPEND)
endif()
# Music (components/adlmidi): the game plays its own XMI files note by note,
# so no file player, and only the two banks it asks for: 45 for the Sound
# Blaster music, 0 for General MIDI.
idf_build_set_property(ADLMIDI_BANKS "0;45")
idf_build_set_property(ADLMIDI_SEQUENCER OFF)
project(application)
