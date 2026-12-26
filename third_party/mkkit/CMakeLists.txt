# MkKit: the shared tool kit of the MealKit suite (look, widgets, language, window shell). Tools and the editor copy a tag into
# third_party/mkkit (tools/vendor.ps1) and add it with add_subdirectory, after the targets it builds on:
#   mkcontract            the host's copy (MealKit-Contract)
#   MKKIT_IMGUI_TARGET    the host's Dear ImGui library (with the SDL3 backend and SDL3); without it only mkkit_strings
# Targets:
#   mkkit_strings         string tables, the suite language, fuzzy matching (no window, for data libraries and tests)
#   mkkit_core            theme, fonts, widgets, commands and palette (Dear ImGui)
#   mkkit                 mkkit_core plus the title bar and the Dear ImGui context (SDL3)
#   mkkit_sdl_app         the window and frame loop of apps on SDL_Renderer (also needs imgui_impl_sdlrenderer3)
# Functions: mkkit_embed_file(<target> <file> <symbol>) (cmake/EmbedFile.cmake), for the app icon PNG
# Standalone (the kit's own tests): cmake -S . -B build/linux -G Ninja && cmake --build build/linux && ctest --test-dir build/linux
cmake_minimum_required(VERSION 3.25)
project(mkkit VERSION 0.14.0 LANGUAGES CXX)

option(MKKIT_BUILD_TESTS "Build MkKit tests" ${PROJECT_IS_TOP_LEVEL})
set(MKKIT_IMGUI_VERSION "1.92.9b")
include(${CMAKE_CURRENT_SOURCE_DIR}/cmake/EmbedFile.cmake)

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
    include/mkkit/Recovery.h
    src/Recovery.cpp
    src/Strings.cpp
    src/Language.cpp
    src/KitText.cpp)
target_include_directories(mkkit_strings PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_compile_features(mkkit_strings PUBLIC cxx_std_20)
target_link_libraries(mkkit_strings PUBLIC mkcontract)
set(mkkit_targets mkkit_strings)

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
        src/MealKitLogo.h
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
        src/Dock.cpp)
    target_link_libraries(mkkit_core PUBLIC mkkit_strings ${MKKIT_IMGUI_TARGET})

    # Built only where linked: they need SDL (a host with its own window code links mkkit_core)
    add_library(mkkit STATIC EXCLUDE_FROM_ALL include/mkkit/AppFrame.h include/mkkit/Caption.h include/mkkit/Launch.h src/AppFrame.cpp src/Caption.cpp src/Launch.cpp)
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
    target_compile_definitions(mkkit_tests PRIVATE MKKIT_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/src")
    if(MSVC)
        target_compile_options(mkkit_tests PRIVATE /W4 /permissive- /utf-8)
        target_compile_definitions(mkkit_tests PRIVATE _CRT_SECURE_NO_WARNINGS)
    endif()
    add_test(NAME mkkit_tests COMMAND mkkit_tests)

    # The fonts need Dear ImGui: a sibling tool's copy (its core sources only, no window)
    set(MKKIT_TEST_IMGUI_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../MkAudio/third_party/imgui" CACHE PATH "Dear ImGui sources for the font test")
    if(EXISTS "${MKKIT_TEST_IMGUI_DIR}/imgui.cpp")
        add_executable(mkkit_font_tests tests/FontTests.cpp src/Fonts.cpp src/Controls.cpp src/Style.cpp ${MKKIT_TEST_IMGUI_DIR}/imgui.cpp
            ${MKKIT_TEST_IMGUI_DIR}/imgui_draw.cpp ${MKKIT_TEST_IMGUI_DIR}/imgui_tables.cpp ${MKKIT_TEST_IMGUI_DIR}/imgui_widgets.cpp)
        target_include_directories(mkkit_font_tests PRIVATE include ${MKKIT_TEST_IMGUI_DIR})
        target_link_libraries(mkkit_font_tests PRIVATE mkkit_strings)
        target_compile_definitions(mkkit_font_tests PRIVATE
            MKKIT_TEST_ICON_FONT="${MKKIT_TEST_IMGUI_DIR}/../fluent-icons/FluentSystemIcons-Regular.ttf")
        if(MSVC)
            target_compile_options(mkkit_font_tests PRIVATE /utf-8)
            target_compile_definitions(mkkit_font_tests PRIVATE _CRT_SECURE_NO_WARNINGS)
        endif()
        add_test(NAME mkkit_font_tests COMMAND mkkit_font_tests)

        # Form rows (Form.h) in wide and narrow panels, no window
        add_executable(mkkit_form_tests tests/FormTests.cpp ${MKKIT_TEST_IMGUI_DIR}/imgui.cpp
            ${MKKIT_TEST_IMGUI_DIR}/imgui_draw.cpp ${MKKIT_TEST_IMGUI_DIR}/imgui_tables.cpp ${MKKIT_TEST_IMGUI_DIR}/imgui_widgets.cpp)
        target_include_directories(mkkit_form_tests PRIVATE include ${MKKIT_TEST_IMGUI_DIR})
        target_compile_features(mkkit_form_tests PRIVATE cxx_std_20)
        if(MSVC)
            target_compile_options(mkkit_form_tests PRIVATE /utf-8)
        endif()
        add_test(NAME mkkit_form_tests COMMAND mkkit_form_tests)

        # Maximizing a panel (Dock.h) with simulated mouse and keys, no window
        add_executable(mkkit_dock_tests tests/DockTests.cpp src/Dock.cpp src/Shell.cpp src/Commands.cpp src/Palette.cpp src/Controls.cpp
            src/Style.cpp src/Fonts.cpp ${MKKIT_TEST_IMGUI_DIR}/imgui.cpp ${MKKIT_TEST_IMGUI_DIR}/imgui_draw.cpp
            ${MKKIT_TEST_IMGUI_DIR}/imgui_tables.cpp ${MKKIT_TEST_IMGUI_DIR}/imgui_widgets.cpp)
        target_include_directories(mkkit_dock_tests PRIVATE include ${MKKIT_TEST_IMGUI_DIR})
        target_link_libraries(mkkit_dock_tests PRIVATE mkkit_strings)
        if(MSVC)
            target_compile_options(mkkit_dock_tests PRIVATE /utf-8)
            target_compile_definitions(mkkit_dock_tests PRIVATE _CRT_SECURE_NO_WARNINGS)
        endif()
        add_test(NAME mkkit_dock_tests COMMAND mkkit_dock_tests)
    endif()
endif()

# In a vendored copy: the host's tests check that nobody edited it (added at the end of the host's top CMakeLists.txt, so
# the order of enable_testing and add_subdirectory doesn't matter)
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/MANIFEST.txt")
    cmake_language(EVAL CODE "cmake_language(DEFER DIRECTORY [[${CMAKE_SOURCE_DIR}]] CALL add_test NAME mkkit_vendor_test
        COMMAND [[${CMAKE_COMMAND}]] [[-DMKKIT_DIR=${CMAKE_CURRENT_SOURCE_DIR}]] -P [[${CMAKE_CURRENT_SOURCE_DIR}/cmake/CheckVendor.cmake]])")
endif()
