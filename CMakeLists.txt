# mkaudio: sound event runtime (MkAudio). Built standalone it includes tests and the authoring tool (tool/); added by another project with add_subdirectory, only the library.
#   cmake -S . -B build/linux && cmake --build build/linux && ctest --test-dir build/linux   (build/<os>: windows, linux, macos)
# Values the including side can set (defaults to this repo's third_party/):
#   MKAUDIO_MINIAUDIO_DIR   folder containing miniaudio.h
#   MKAUDIO_STB_DIR         folder containing stb_vorbis.c
# Optional, nothing without it:
#   MKAUDIO_STEAMAUDIO_DIR  MealKit's third_party/steamaudio: directions for headphones, target mkaudio_steam (mkaudio/SteamSpatializer.h)
#   MKAUDIO_OPUS_DIR        source folder of libopus 1.5.2 with a config.h: Ogg Opus clips, target mkaudio_opus (mkaudio/Opus.h)
#   MKAUDIO_OPUS_TARGET     a target that is built from it already (MealKit has one)
cmake_minimum_required(VERSION 3.25)
project(mkaudio VERSION 0.31.0 LANGUAGES C CXX)

# Built on its own with clang or GCC: compiles through ccache and links with lld, where they are installed. A host project sets its own.
# Objects fit any folder this repository is checked out to (a git worktree, another machine), so paths are hashed relative to it and no
# precompiled headers are used (SDL's): those hold full paths
if(PROJECT_IS_TOP_LEVEL AND NOT MSVC AND NOT EMSCRIPTEN)
    find_program(MK_CCACHE_PROGRAM ccache)
    if(MK_CCACHE_PROGRAM AND (NOT CMAKE_CXX_COMPILER_LAUNCHER OR CMAKE_CXX_COMPILER_LAUNCHER MATCHES "(^|/)ccache$"))
        execute_process(COMMAND ${MK_CCACHE_PROGRAM} --version OUTPUT_VARIABLE mk_ccache_version ERROR_QUIET)
        if(mk_ccache_version MATCHES "version ([0-9]+\\.[0-9]+)" AND CMAKE_MATCH_1 VERSION_GREATER_EQUAL 4.8) # takes settings as arguments
            set(CMAKE_C_COMPILER_LAUNCHER ${MK_CCACHE_PROGRAM} "base_dir=${CMAKE_SOURCE_DIR}" "hash_dir=false")
            set(CMAKE_CXX_COMPILER_LAUNCHER ${CMAKE_C_COMPILER_LAUNCHER})
            set(CMAKE_DISABLE_PRECOMPILE_HEADERS ON)
        endif()
    endif()
    find_program(MK_LLD_PROGRAM ld.lld)
    if(MK_LLD_PROGRAM AND CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
        add_link_options(-fuse-ld=lld)
    endif()
endif()

if(NOT MKAUDIO_MINIAUDIO_DIR)
    set(MKAUDIO_MINIAUDIO_DIR ${CMAKE_CURRENT_SOURCE_DIR}/third_party/miniaudio)
endif()
if(NOT MKAUDIO_STB_DIR)
    set(MKAUDIO_STB_DIR ${CMAKE_CURRENT_SOURCE_DIR}/third_party/stb)
endif()
option(MKAUDIO_BUILD_TESTS "Build mkaudio tests" ${PROJECT_IS_TOP_LEVEL})
option(MKAUDIO_BUILD_TOOL "Build the MkAudio authoring tool (SDL3 + Dear ImGui)" ${PROJECT_IS_TOP_LEVEL})

add_library(mkaudio STATIC
    include/mkaudio/Mixer.h
    include/mkaudio/EventParts.h
    include/mkaudio/Events.h
    include/mkaudio/Golden.h
    include/mkaudio/Loudness.h
    include/mkaudio/Check.h
    include/mkaudio/Names.h
    include/mkaudio/Capture.h
    include/mkaudio/Clips.h
    include/mkaudio/Csv.h
    include/mkaudio/Spatializer.h
    include/mkaudio/Session.h
    include/mkaudio/Decoders.h
    include/mkaudio/PlayedNames.h
    include/mkaudio/Synth.h
    src/Mixer.cpp
    src/SharedFile.cpp
    src/MixerImpl.h
    src/MixerVoices.cpp
    src/MixerActions.cpp
    src/MixerParts.cpp
    src/Timeline.cpp
    src/MixerBuses.cpp
    src/MixerMusic.cpp
    src/MixerSections.cpp # tracks with sections and jumps
    src/MusicGraph.h
    src/MusicGraph.cpp # their rules, without sound
    src/Random.h
    src/Notices.h
    src/MixerNotices.cpp # listeners
    src/MixerDialogue.cpp
    src/BankLoads.cpp # banks beside the game
    src/OutputRing.h
    src/Session.cpp # recordings
    src/PlayedNames.cpp # names in code
    src/SynthDefs.h
    src/SynthDefs.cpp # sounds without files
    src/SynthVoice.h
    src/Synth.cpp
    src/SynthSource.h
    src/MixerTools.cpp
    src/Fft.h
    src/Clips.cpp
    src/BusEffects.h
    src/Effects.h
    src/Effects.cpp # chains of effects in a free order
    src/Convolver.h
    src/Tap.h
    src/Tap.cpp # the node sends and the effects of a sound go through
    src/MixerSpace.cpp # listeners, size, cones, walls
    src/Rooms.h
    src/Rooms.cpp # the way of a sound from one room to another
    src/SpatialNode.h # 3D sounds on headphones
    src/Surround.h
    src/Surround.cpp # 3D sounds on 5.1 and 7.1
    src/Hdr.cpp
    src/MixerSends.cpp
    src/MixerSnapshots.cpp
    src/Program.h
    src/Program.cpp
    src/Slice.h
    src/Slice.cpp
    src/Vowels.cpp
    src/Vowels.h
    src/Lowpass.h
    src/Lowpass.cpp
    src/Check.cpp
    src/CheckMusic.h
    src/CheckMusic.cpp
    src/CheckDialogue.h
    src/CheckDialogue.cpp
    src/Csv.cpp
    src/Names.cpp # the header of names
    src/Golden.cpp
    src/Loudness.cpp
    src/Events.cpp
    src/EventText.h
    src/EventItems.h
    src/EventItems.cpp
    src/Vorbis.h
    src/Vorbis.cpp # Ogg out of memory: its length and fast seeks
    src/MusicItems.h
    src/MusicItems.cpp # lines of music blocks
    src/EffectDefs.h
    src/EffectDefs.cpp # the table of effect values and their lines
    src/Capture.cpp
    src/MiniaudioConfig.h
    src/MiniaudioImpl.cpp)
target_include_directories(mkaudio PUBLIC include)
target_include_directories(mkaudio SYSTEM PRIVATE ${MKAUDIO_MINIAUDIO_DIR} ${MKAUDIO_STB_DIR})
target_compile_features(mkaudio PUBLIC cxx_std_20)
target_compile_definitions(mkaudio PUBLIC MKAUDIO_VERSION="${PROJECT_VERSION}")
if(MSVC)
    target_compile_options(mkaudio PRIVATE /permissive- /utf-8 /Zc:__cplusplus)
    set_source_files_properties(src/Mixer.cpp src/SharedFile.cpp src/MixerVoices.cpp src/MixerActions.cpp src/MixerParts.cpp src/Timeline.cpp src/MixerBuses.cpp src/MixerMusic.cpp src/MixerTools.cpp src/Clips.cpp src/Program.cpp src/Slice.cpp src/Vowels.cpp src/Lowpass.cpp src/Events.cpp src/EventItems.cpp src/EffectDefs.cpp src/Effects.cpp src/Tap.cpp src/Hdr.cpp src/MixerSends.cpp src/MixerSnapshots.cpp src/MixerNotices.cpp src/Names.cpp src/MixerSections.cpp src/MusicGraph.cpp src/MusicItems.cpp src/CheckMusic.cpp src/MixerSpace.cpp src/Surround.cpp src/Vorbis.cpp src/MixerDialogue.cpp src/CheckDialogue.cpp src/Csv.cpp src/Rooms.cpp src/BankLoads.cpp src/Session.cpp src/PlayedNames.cpp src/SynthDefs.cpp src/Synth.cpp PROPERTIES COMPILE_OPTIONS "/W4")
    set_source_files_properties(src/MiniaudioImpl.cpp PROPERTIES COMPILE_OPTIONS "/W0") # external library implementation
else()
    target_compile_options(mkaudio PRIVATE -Wall -Wextra)
    set_source_files_properties(src/MiniaudioImpl.cpp PROPERTIES COMPILE_OPTIONS "-w")
    find_package(Threads REQUIRED)
    target_link_libraries(mkaudio PRIVATE Threads::Threads ${CMAKE_DL_LIBS})
    if(NOT APPLE)
        target_link_libraries(mkaudio PRIVATE m)
    else()
        target_link_libraries(mkaudio PRIVATE "-framework CoreFoundation" "-framework CoreAudio" "-framework AudioToolbox")
        if(CMAKE_SYSTEM_NAME STREQUAL "iOS") # miniaudio talks to AVAudioSession there, which is Objective-C
            target_link_libraries(mkaudio PRIVATE "-framework AVFoundation" "-framework Foundation")
            set_source_files_properties(src/MiniaudioImpl.cpp PROPERTIES COMPILE_OPTIONS "-w;-xobjective-c++")
        endif()
    endif()
endif()

# Directions for headphones by Steam Audio, only when its sources are there
if(MKAUDIO_STEAMAUDIO_DIR AND EXISTS "${MKAUDIO_STEAMAUDIO_DIR}/core/phonon.h")
    if(NOT TARGET mkaudio_phonon)
        add_subdirectory(${MKAUDIO_STEAMAUDIO_DIR} ${CMAKE_CURRENT_BINARY_DIR}/steamaudio EXCLUDE_FROM_ALL)
    endif()
    add_library(mkaudio_steam STATIC src/steam/SteamSpatializer.cpp include/mkaudio/SteamSpatializer.h)
    target_link_libraries(mkaudio_steam PUBLIC mkaudio PRIVATE mkaudio_phonon)
    if(MSVC)
        target_compile_options(mkaudio_steam PRIVATE /W4 /permissive- /utf-8 /Zc:__cplusplus)
    else()
        target_compile_options(mkaudio_steam PRIVATE -Wall -Wextra)
    endif()
endif()

# Ogg Opus clips (mkaudio/Opus.h), only when there is an Opus library: MKAUDIO_OPUS_DIR is its source folder (1.5.2, with a config.h), and
# MKAUDIO_OPUS_TARGET a target that is built from it already
if(MKAUDIO_OPUS_DIR AND EXISTS "${MKAUDIO_OPUS_DIR}/include/opus.h")
    if(NOT MKAUDIO_OPUS_TARGET)
        set(MKAUDIO_OPUS_TARGET mkaudio_libopus)
        file(GLOB mkaudio_opus_sources CONFIGURE_DEPENDS ${MKAUDIO_OPUS_DIR}/celt/*.c ${MKAUDIO_OPUS_DIR}/silk/*.c ${MKAUDIO_OPUS_DIR}/silk/float/*.c ${MKAUDIO_OPUS_DIR}/src/*.c)
        set_source_files_properties(${mkaudio_opus_sources} PROPERTIES LANGUAGE CXX) # as MealKit builds it
        add_library(mkaudio_libopus STATIC EXCLUDE_FROM_ALL ${mkaudio_opus_sources})
        target_include_directories(mkaudio_libopus SYSTEM PUBLIC ${MKAUDIO_OPUS_DIR}/include)
        target_include_directories(mkaudio_libopus PRIVATE ${MKAUDIO_OPUS_DIR} ${MKAUDIO_OPUS_DIR}/celt ${MKAUDIO_OPUS_DIR}/silk ${MKAUDIO_OPUS_DIR}/silk/float ${MKAUDIO_OPUS_DIR}/src)
        target_compile_definitions(mkaudio_libopus PRIVATE HAVE_CONFIG_H)
        if(MSVC)
            target_compile_options(mkaudio_libopus PRIVATE /W0)
        else()
            target_compile_options(mkaudio_libopus PRIVATE -w -fno-fast-math)
        endif()
    endif()
    add_library(mkaudio_opus STATIC src/opus/OpusClips.cpp include/mkaudio/Opus.h)
    target_link_libraries(mkaudio_opus PUBLIC mkaudio PRIVATE ${MKAUDIO_OPUS_TARGET})
    target_include_directories(mkaudio_opus SYSTEM PRIVATE ${MKAUDIO_MINIAUDIO_DIR} ${MKAUDIO_STB_DIR})
    if(MSVC)
        target_compile_options(mkaudio_opus PRIVATE /W4 /permissive- /utf-8 /Zc:__cplusplus)
    else()
        target_compile_options(mkaudio_opus PRIVATE -Wall -Wextra)
    endif()
endif()

if(MKAUDIO_BUILD_TESTS)
    enable_testing()
    add_executable(mkaudio_tests tests/MixerTests.cpp tests/ActionTests.cpp tests/FormatTests.cpp tests/ParamTests.cpp tests/StructureTests.cpp tests/WorkflowTests.cpp tests/EditTests.cpp tests/TapTests.cpp tests/EffectTests.cpp tests/MixingTests.cpp tests/NoticeTests.cpp tests/NamesTests.cpp tests/MusicGraphTests.cpp tests/MusicTests.cpp tests/SpatialTests.cpp tests/DialogueTests.cpp tests/CsvTests.cpp tests/RoomsTests.cpp tests/BankTests.cpp tests/SessionTests.cpp tests/PlayedNamesTests.cpp tests/SynthTests.cpp tests/SynthMixTests.cpp tests/ToolStateTests.cpp tests/ValueMixTests.cpp tests/Format2Golden.h tests/TestKit.h)
    target_link_libraries(mkaudio_tests PRIVATE mkaudio)
    target_include_directories(mkaudio_tests SYSTEM PRIVATE ${MKAUDIO_MINIAUDIO_DIR} ${MKAUDIO_STB_DIR}) # some look inside
    target_compile_definitions(mkaudio_tests PRIVATE MKAUDIO_TESTS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests")
    if(TARGET mkaudio_steam)
        target_sources(mkaudio_tests PRIVATE tests/SteamTests.cpp)
        target_link_libraries(mkaudio_tests PRIVATE mkaudio_steam)
        target_compile_definitions(mkaudio_tests PRIVATE MKAUDIO_TESTS_STEAM MKAUDIO_TESTS_SOFA="${MKAUDIO_STEAMAUDIO_DIR}/data/cipic_124.sofa")
    endif()
    if(TARGET mkaudio_opus)
        target_sources(mkaudio_tests PRIVATE tests/OpusTests.cpp)
        target_link_libraries(mkaudio_tests PRIVATE mkaudio_opus ${MKAUDIO_OPUS_TARGET})
        target_compile_definitions(mkaudio_tests PRIVATE MKAUDIO_TESTS_OPUS)
    endif()
    if(MSVC)
        target_compile_options(mkaudio_tests PRIVATE /W4 /permissive- /utf-8)
        target_compile_definitions(mkaudio_tests PRIVATE _CRT_SECURE_NO_WARNINGS)
    endif()
    add_test(NAME mkaudio_tests COMMAND mkaudio_tests WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
    # Broken files (mkcontract/Fuzz.h, MealKit-Contract docs/CONTRACT.md "Fuzzing")
    add_executable(mkaudio_fuzz tests/FuzzTests.cpp)
    target_link_libraries(mkaudio_fuzz PRIVATE mkaudio)
    target_include_directories(mkaudio_fuzz PRIVATE third_party/mkcontract/include)
    target_compile_definitions(mkaudio_fuzz PRIVATE MKAUDIO_TESTS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests")
    if(MSVC)
        target_compile_options(mkaudio_fuzz PRIVATE /W4 /permissive- /utf-8)
        target_compile_definitions(mkaudio_fuzz PRIVATE _CRT_SECURE_NO_WARNINGS)
    endif()
    add_test(NAME mkaudio_fuzz COMMAND mkaudio_fuzz --fuzz-runs 300 WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
    if(TARGET mkaudio_steam) # what Steam Audio adds to a program, and whether it works on this system
        add_executable(mkaudio_probe tests/HeadphonesProbe.cpp)
        target_link_libraries(mkaudio_probe PRIVATE mkaudio)
        add_executable(mkaudio_probe_steam tests/HeadphonesProbe.cpp)
        target_link_libraries(mkaudio_probe_steam PRIVATE mkaudio_steam)
        target_compile_definitions(mkaudio_probe_steam PRIVATE MKAUDIO_PROBE_STEAM)
        foreach(probe mkaudio_probe mkaudio_probe_steam)
            if(MSVC)
                target_compile_options(${probe} PRIVATE /W4 /permissive- /utf-8)
            elseif(APPLE)
                target_link_options(${probe} PRIVATE -Wl,-dead_strip -Wl,-S -Wl,-x)
            elseif(EMSCRIPTEN)
                target_link_options(${probe} PRIVATE -sALLOW_MEMORY_GROWTH -sSTACK_SIZE=2MB -sNODERAWFS -sEXIT_RUNTIME)
            else()
                target_link_options(${probe} PRIVATE -Wl,--gc-sections -s)
            endif()
        endforeach()
        add_test(NAME mkaudio_probe COMMAND mkaudio_probe)
        add_test(NAME mkaudio_probe_steam COMMAND mkaudio_probe_steam ${MKAUDIO_STEAMAUDIO_DIR}/data/cipic_124.sofa)
    endif()
endif()

if(MKAUDIO_BUILD_TOOL)
    add_subdirectory(tool)
endif()
