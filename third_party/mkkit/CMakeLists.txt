# MkKit: the shared tool kit of the MealKit suite (look, widgets, language, window shell). Tools and the editor copy a tag into
# third_party/mkkit (tools/vendor.ps1) and add it with add_subdirectory, after the targets it builds on:
#   mkcontract            the host's copy (MealKit-Contract)
#   MKKIT_IMGUI_TARGET    the host's Dear ImGui library (with the SDL3 backend and SDL3); without it only mkkit_strings
# Targets:
#   mkkit_strings         language files, the suite language, fuzzy matching (no window, for data libraries and tests)
#   mkkit_jobs            background jobs: running programs, progress, stop, queue (no window, built only where linked)
#   mkkit_core            theme, fonts, widgets, commands and palette (Dear ImGui)
#   mkkit_nodes           the canvas of a node graph editor; only with MKKIT_IMNODES_DIR, the host's imnodes sources
#   mkkit                 mkkit_core plus the title bar and the Dear ImGui context (SDL3)
#   mkkit_sdl_app         the window and frame loop of apps on SDL_Renderer (also needs imgui_impl_sdlrenderer3)
# Functions: mkkit_golden_test(...) (cmake/Golden.cmake), compares a tool's window with an approved picture
#            mkkit_embed_file(<target> <file> <symbol>) (cmake/EmbedFile.cmake), for the app icon PNG
#            mkkit_app_strings(<target> <folder>) (cmake/AppStrings.cmake), the language files beside the program
# Standalone (the kit's own tests): cmake -S . -B build/linux -G Ninja && cmake --build build/linux && ctest --test-dir build/linux
cmake_minimum_required(VERSION 3.25)
project(mkkit VERSION 0.21.0 LANGUAGES CXX)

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

option(MKKIT_BUILD_TESTS "Build MkKit tests" ${PROJECT_IS_TOP_LEVEL})
set(MKKIT_IMGUI_VERSION "1.92.9b")
include(${CMAKE_CURRENT_SOURCE_DIR}/cmake/EmbedFile.cmake)
include(${CMAKE_CURRENT_SOURCE_DIR}/cmake/AppStrings.cmake)
include(${CMAKE_CURRENT_SOURCE_DIR}/cmake/Golden.cmake)

if(NOT TARGET mkcontract)
    set(MKKIT_MKCONTRACT_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../MealKit-Contract" CACHE PATH "mkcontract sources (standalone builds)")
    set(MKCONTRACT_BUILD_TESTS OFF)
    add_subdirectory(${MKKIT_MKCONTRACT_DIR} ${CMAKE_CURRENT_BINARY_DIR}/mkcontract)
endif()
# Projects.h reads projects through mkcontract/Project.h (0.13.0)
get_target_property(mkkit_contract_dir mkcontract SOURCE_DIR)
if(NOT EXISTS "${mkkit_contract_dir}/include/mkcontract/Project.h")
    message(FATAL_ERROR "MkKit needs mkcontract 0.13.0 or later (MealKit-Contract tools/vendor.ps1)")
endif()

# STATIC for the tools; the engine takes OBJECT libraries into its own shared library (-> one copy of the language and fonts)
set(MKKIT_LIBRARY_TYPE STATIC CACHE STRING "Type of mkkit_strings and mkkit_core: STATIC or OBJECT")

add_library(mkkit_strings ${MKKIT_LIBRARY_TYPE}
    include/mkkit/Strings.h
    include/mkkit/Language.h
    include/mkkit/StringsTest.h
    include/mkkit/FuzzyMatch.h
    include/mkkit/UndoStack.h
    include/mkkit/KitText.h
    include/mkkit/Crash.h
    include/mkkit/TextChange.h
    src/Crash.cpp
    src/TextChange.cpp
    include/mkkit/Recovery.h
    src/Recovery.cpp
    src/Strings.cpp
    src/Language.cpp
    src/KitText.cpp)
target_include_directories(mkkit_strings PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_compile_features(mkkit_strings PUBLIC cxx_std_20)
target_link_libraries(mkkit_strings PUBLIC mkcontract ${CMAKE_DL_LIBS})
if(APPLE)
    target_link_libraries(mkkit_strings PUBLIC "-framework CoreFoundation") # the system's languages
endif()
set(mkkit_targets mkkit_strings mkkit_jobs)

find_package(Threads REQUIRED)
add_library(mkkit_jobs STATIC EXCLUDE_FROM_ALL include/mkkit/Jobs.h src/Jobs.cpp src/Process.cpp)
target_include_directories(mkkit_jobs PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_compile_features(mkkit_jobs PUBLIC cxx_std_20)
target_link_libraries(mkkit_jobs PUBLIC mkcontract Threads::Threads)

# The kit's own tests bring the sources they need (tests/third_party), so a checkout of MkKit and MealKit-Contract is enough
if(MKKIT_BUILD_TESTS AND PROJECT_IS_TOP_LEVEL AND NOT MKKIT_IMGUI_TARGET)
    set(mkkit_test_imgui_dir "${CMAKE_CURRENT_SOURCE_DIR}/tests/third_party/imgui")
    add_library(mkkit_test_imgui STATIC ${mkkit_test_imgui_dir}/imgui.cpp ${mkkit_test_imgui_dir}/imgui_draw.cpp ${mkkit_test_imgui_dir}/imgui_tables.cpp
        ${mkkit_test_imgui_dir}/imgui_widgets.cpp)
    target_include_directories(mkkit_test_imgui SYSTEM PUBLIC ${mkkit_test_imgui_dir})
    target_compile_features(mkkit_test_imgui PUBLIC cxx_std_20)
    set(MKKIT_IMGUI_TARGET mkkit_test_imgui)
    set(MKKIT_IMNODES_DIR "${CMAKE_CURRENT_SOURCE_DIR}/tests/third_party/imnodes")
endif()

if(MKKIT_IMGUI_TARGET)
    # Every suite app uses the same Dear ImGui (README "Versions the host provides")
    get_target_property(mkkit_imgui_dirs ${MKKIT_IMGUI_TARGET} INTERFACE_INCLUDE_DIRECTORIES)
    set(mkkit_imgui_found "")
    foreach(dir ${mkkit_imgui_dirs})
        if(EXISTS ${dir}/imgui.h)
            file(STRINGS ${dir}/imgui.h mkkit_line REGEX "^#define IMGUI_VERSION +\"")
            string(REGEX REPLACE ".*\"(.*)\".*" "\\1" mkkit_imgui_found "${mkkit_line}")
        endif()
    endforeach()
    if(NOT mkkit_imgui_found STREQUAL MKKIT_IMGUI_VERSION)
        message(FATAL_ERROR "MkKit needs Dear ImGui ${MKKIT_IMGUI_VERSION}, ${MKKIT_IMGUI_TARGET} has '${mkkit_imgui_found}'")
    endif()

    # Dear ImGui only (no SDL): the engine editor links this one
    add_library(mkkit_core ${MKKIT_LIBRARY_TYPE}
        include/mkkit/Tokens.h
        include/mkkit/Style.h
        include/mkkit/Form.h
        include/mkkit/ColorPicker.h
        include/mkkit/Controls.h
        include/mkkit/Fonts.h
        include/mkkit/Commands.h
        include/mkkit/Palette.h
        include/mkkit/Shell.h
        include/mkkit/Status.h
        include/mkkit/List.h
        include/mkkit/Projects.h
        include/mkkit/StatusBar.h
        include/mkkit/Dialogs.h
        include/mkkit/Dock.h
        include/mkkit/HistoryPanel.h
        include/mkkit/KeyPoints.h
        include/mkkit/Curve.h
        include/mkkit/Gradient.h
        include/mkkit/Timeline.h
        include/mkkit/PropertyGrid.h
        include/mkkit/Appearance.h
        include/mkkit/Settings.h
        include/mkkit/Table.h
        include/mkkit/Thumbnails.h
        include/mkkit/AssetPicker.h
        include/mkkit/AssetDrag.h
        src/MealKitLogo.h
        include/mkkit/IdleLoop.h
        src/IdleLoop.cpp
        src/Style.cpp
        src/Controls.cpp
        src/Fonts.cpp
        src/Commands.cpp
        src/Palette.cpp
        src/Shell.cpp
        src/Status.cpp
        src/List.cpp
        src/Projects.cpp
        src/StatusBar.cpp
        src/Dialogs.cpp
        src/Dock.cpp
        src/HistoryPanel.cpp
        src/Curve.cpp
        src/Gradient.cpp
        src/Timeline.cpp
        src/PropertyGrid.cpp
        src/Appearance.cpp
        src/Settings.cpp
        src/Table.cpp
        src/Thumbnails.cpp
        src/AssetPicker.cpp
        src/AssetDrag.cpp)
    target_link_libraries(mkkit_core PUBLIC mkkit_strings ${MKKIT_IMGUI_TARGET} Threads::Threads)
    if(EXISTS "${mkkit_contract_dir}/include/mkcontract/References.h") # 0.19.0; hosts without assets may keep an older copy
        target_sources(mkkit_core PRIVATE include/mkkit/AssetRename.h src/AssetRename.cpp)
    endif()

    if(MKKIT_IMNODES_DIR)
        add_library(mkkit_nodes STATIC EXCLUDE_FROM_ALL include/mkkit/NodeCanvas.h src/NodeCanvas.cpp ${MKKIT_IMNODES_DIR}/imnodes.cpp)
        target_include_directories(mkkit_nodes SYSTEM PRIVATE ${MKKIT_IMNODES_DIR})
        target_link_libraries(mkkit_nodes PUBLIC mkkit_core)
        set_source_files_properties(${MKKIT_IMNODES_DIR}/imnodes.cpp PROPERTIES COMPILE_OPTIONS "$<IF:$<BOOL:${MSVC}>,/W0,-w>")
        list(APPEND mkkit_targets mkkit_nodes)
    endif()

    # Built only where linked: they need SDL (a host with its own window code links mkkit_core)
    add_library(mkkit STATIC EXCLUDE_FROM_ALL include/mkkit/AppFrame.h include/mkkit/Caption.h include/mkkit/Launch.h include/mkkit/CrashNotice.h include/mkkit/FileDialog.h src/FileDialog.cpp src/CrashNotice.cpp src/AppFrame.cpp src/Caption.cpp src/Launch.cpp)
    target_link_libraries(mkkit PUBLIC mkkit_core)
    if(WIN32)
        target_link_libraries(mkkit PRIVATE dwmapi)
    endif()
    # A host with another renderer has no SDL_Renderer backend
    add_library(mkkit_sdl_app STATIC EXCLUDE_FROM_ALL include/mkkit/SdlApp.h include/mkkit/ProjectIcons.h src/SdlApp.cpp src/ProjectIcons.cpp)
    target_link_libraries(mkkit_sdl_app PUBLIC mkkit)
    list(APPEND mkkit_targets mkkit_core mkkit mkkit_sdl_app)
endif()

foreach(target ${mkkit_targets})
    if(MSVC)
        target_compile_options(${target} PRIVATE /W4 /permissive- /utf-8 /Zc:__cplusplus)
        target_compile_definitions(${target} PRIVATE _CRT_SECURE_NO_WARNINGS)
    else()
        target_compile_options(${target} PRIVATE -Wall -Wextra)
    endif()
endforeach()

if(MKKIT_BUILD_TESTS)
    enable_testing()
    add_executable(mkkit_tests tests/KitTests.cpp)
    target_link_libraries(mkkit_tests PRIVATE mkkit_strings)
    target_compile_definitions(mkkit_tests PRIVATE MKKIT_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/src" MKKIT_STRINGS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/strings"
        MKKIT_TEMPLATE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/template")
    if(MSVC)
        target_compile_options(mkkit_tests PRIVATE /W4 /permissive- /utf-8)
        target_compile_definitions(mkkit_tests PRIVATE _CRT_SECURE_NO_WARNINGS)
    endif()
    add_test(NAME mkkit_tests COMMAND mkkit_tests)

    # The test runs itself as the other program
    add_executable(mkkit_job_tests tests/JobTests.cpp)
    target_link_libraries(mkkit_job_tests PRIVATE mkkit_jobs)
    if(MSVC)
        target_compile_options(mkkit_job_tests PRIVATE /W4 /permissive- /utf-8)
        target_compile_definitions(mkkit_job_tests PRIVATE _CRT_SECURE_NO_WARNINGS)
    endif()
    add_test(NAME mkkit_job_tests COMMAND mkkit_job_tests)
    set_tests_properties(mkkit_job_tests PROPERTIES TIMEOUT 60)

    # So does this one, and crashes
    add_executable(mkkit_crash_tests tests/CrashTests.cpp)
    target_link_libraries(mkkit_crash_tests PRIVATE mkkit_strings mkkit_jobs)
    if(MSVC)
        target_compile_options(mkkit_crash_tests PRIVATE /W4 /permissive- /utf-8)
        target_compile_definitions(mkkit_crash_tests PRIVATE _CRT_SECURE_NO_WARNINGS)
    endif()
    add_test(NAME mkkit_crash_tests COMMAND mkkit_crash_tests)
    set_tests_properties(mkkit_crash_tests PROPERTIES TIMEOUT 60)

    # What needs Dear ImGui runs without a window: simulated mouse and keys
    if(MKKIT_IMGUI_TARGET)
        function(mkkit_window_test name)
            add_executable(${name} ${ARGN})
            target_link_libraries(${name} PRIVATE mkkit_core)
            target_compile_definitions(${name} PRIVATE MKKIT_TEST_ICON_FONT="${CMAKE_CURRENT_SOURCE_DIR}/tests/third_party/fluent-icons/FluentSystemIcons-Regular.ttf"
                MKKIT_STRINGS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/strings")
            if(MSVC)
                target_compile_options(${name} PRIVATE /utf-8 /Zc:__cplusplus)
                target_compile_definitions(${name} PRIVATE _CRT_SECURE_NO_WARNINGS)
            endif()
            add_test(NAME ${name} COMMAND ${name})
            set_tests_properties(${name} PROPERTIES TIMEOUT 120)
        endfunction()
        mkkit_window_test(mkkit_font_tests tests/FontTests.cpp)
        mkkit_window_test(mkkit_form_tests tests/FormTests.cpp)     # form rows in wide and narrow panels
        mkkit_window_test(mkkit_dock_tests tests/DockTests.cpp)     # maximizing a panel, layouts
        mkkit_window_test(mkkit_look_tests tests/LookTests.cpp)     # themes, sizes, the settings window, the manual
        mkkit_window_test(mkkit_asset_tests tests/AssetTests.cpp)   # large tables and trees, the asset picker, thumbnails, drags between programs
        mkkit_window_test(mkkit_editor_tests tests/EditorTests.cpp) # Curve.h, Gradient.h, Timeline.h, PropertyGrid.h, NodeCanvas.h
        target_link_libraries(mkkit_editor_tests PRIVATE mkkit_nodes)
        target_compile_definitions(mkkit_editor_tests PRIVATE MKKIT_TEST_NODES)
        target_include_directories(mkkit_editor_tests SYSTEM PRIVATE ${MKKIT_IMNODES_DIR})
    endif()
endif()

# In a vendored copy: the host's tests check that nobody edited it (added at the end of the host's top CMakeLists.txt, so
# the order of enable_testing and add_subdirectory doesn't matter)
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/MANIFEST.txt")
    cmake_language(EVAL CODE "cmake_language(DEFER DIRECTORY [[${CMAKE_SOURCE_DIR}]] CALL add_test NAME mkkit_vendor_test
        COMMAND [[${CMAKE_COMMAND}]] [[-DMKKIT_DIR=${CMAKE_CURRENT_SOURCE_DIR}]] -P [[${CMAKE_CURRENT_SOURCE_DIR}/cmake/CheckVendor.cmake]])")
endif()
