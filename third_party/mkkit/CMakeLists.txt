# MkKit: the shared tool kit of the MealKit suite (look, widgets, language, window shell). Tools and the editor copy a tag into
# third_party/mkkit (tools/vendor.ps1) and add it with add_subdirectory, after the targets it builds on:
#   mkcontract            the host's copy (MealKit-Contract)
#   MKKIT_IMGUI_TARGET    the host's Dear ImGui library (with the SDL3 backend and SDL3); without it only mkkit_strings
# Targets:
#   mkkit_strings         string tables and the suite language (no window, for data libraries and tests)
#   mkkit                 theme, fonts, widgets, title bar, the Dear ImGui context (Dear ImGui + SDL3)
#   mkkit_sdl_app         the window and frame loop of apps on SDL_Renderer (also needs imgui_impl_sdlrenderer3)
# Standalone (the kit's own tests): cmake -S . -B build/linux -G Ninja && cmake --build build/linux && ctest --test-dir build/linux
cmake_minimum_required(VERSION 3.25)
project(mkkit VERSION 0.2.0 LANGUAGES CXX)

option(MKKIT_BUILD_TESTS "Build MkKit tests" ${PROJECT_IS_TOP_LEVEL})
set(MKKIT_IMGUI_VERSION "1.92.9b")

if(NOT TARGET mkcontract)
    set(MKKIT_MKCONTRACT_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../MealKit-Contract" CACHE PATH "mkcontract sources (standalone builds)")
    set(MKCONTRACT_BUILD_TESTS OFF)
    add_subdirectory(${MKKIT_MKCONTRACT_DIR} ${CMAKE_CURRENT_BINARY_DIR}/mkcontract)
endif()

add_library(mkkit_strings STATIC
    include/mkkit/Strings.h
    include/mkkit/Language.h
    include/mkkit/StringsTest.h
    src/Strings.cpp
    src/Language.cpp)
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

    add_library(mkkit STATIC
        include/mkkit/Tokens.h
        include/mkkit/Style.h
        include/mkkit/Form.h
        include/mkkit/ColorPicker.h
        include/mkkit/Controls.h
        include/mkkit/Caption.h
        include/mkkit/Fonts.h
        include/mkkit/AppFrame.h
        src/Style.cpp
        src/Controls.cpp
        src/Caption.cpp
        src/Fonts.cpp
        src/AppFrame.cpp)
    target_link_libraries(mkkit PUBLIC mkkit_strings ${MKKIT_IMGUI_TARGET})
    if(WIN32)
        target_link_libraries(mkkit PRIVATE dwmapi)
    endif()
    # Built only where it is linked: a host with another renderer has no SDL_Renderer backend
    add_library(mkkit_sdl_app STATIC EXCLUDE_FROM_ALL include/mkkit/SdlApp.h src/SdlApp.cpp)
    target_link_libraries(mkkit_sdl_app PUBLIC mkkit)
    list(APPEND mkkit_targets mkkit mkkit_sdl_app)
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
    if(MSVC)
        target_compile_options(mkkit_tests PRIVATE /W4 /permissive- /utf-8)
        target_compile_definitions(mkkit_tests PRIVATE _CRT_SECURE_NO_WARNINGS)
    endif()
    add_test(NAME mkkit_tests COMMAND mkkit_tests)
endif()
