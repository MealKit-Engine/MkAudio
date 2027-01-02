# MkAudio authoring tool (MkAudio): SDL3 window + Dear ImGui (docking) + the mkaudio runtime. Build output goes to <build folder>/bin/
# with the executable and the manifest mealkit-tool.txt together → put that folder in %LOCALAPPDATA%\MealKit\tools\audio\, or
# open MkEditor with --tool-path <build folder>/bin and it appears in the [Tools] menu. cmake --install makes the same folder shape.

# SDL3 (static, without tests/examples)
set(SDL_SHARED OFF CACHE BOOL "" FORCE)
set(SDL_STATIC ON CACHE BOOL "" FORCE)
set(SDL_TEST_LIBRARY OFF CACHE BOOL "" FORCE)
set(SDL_TESTS OFF CACHE BOOL "" FORCE)
set(SDL_EXAMPLES OFF CACHE BOOL "" FORCE)
set(SDL_INSTALL OFF CACHE BOOL "" FORCE)
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/../third_party/SDL ${CMAKE_CURRENT_BINARY_DIR}/SDL EXCLUDE_FROM_ALL)

set(imgui_dir ${CMAKE_CURRENT_SOURCE_DIR}/../third_party/imgui)
add_library(mkaudio_imgui STATIC
    ${imgui_dir}/imgui.cpp ${imgui_dir}/imgui_draw.cpp ${imgui_dir}/imgui_tables.cpp ${imgui_dir}/imgui_widgets.cpp
    ${imgui_dir}/backends/imgui_impl_sdl3.cpp ${imgui_dir}/backends/imgui_impl_sdlrenderer3.cpp)
target_include_directories(mkaudio_imgui PUBLIC ${imgui_dir} ${imgui_dir}/backends)
target_link_libraries(mkaudio_imgui PUBLIC SDL3::SDL3-static)

# Tool contract (MealKit-Contract, copied into third_party/mkcontract with that repo's tools/vendor.ps1): live connection info + client
set(MKCONTRACT_BUILD_TESTS OFF)
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/../third_party/mkcontract ${CMAKE_CURRENT_BINARY_DIR}/mkcontract)

# Tool kit (MkKit, copied into third_party/mkkit with that repo's tools/vendor.ps1): look, widgets, language, window shell
set(MKKIT_IMGUI_TARGET mkaudio_imgui)
set(MKKIT_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../third_party/mkkit" CACHE PATH "MkKit sources (a checkout while working on both)")
add_subdirectory(${MKKIT_DIR} ${CMAKE_CURRENT_BINARY_DIR}/mkkit)

add_executable(MkAudio WIN32 main.cpp App.h AppShared.h Dialogue.h VoiceProgram.h LiveDrops.h LivePreview.h UserStore.h ToolState.h DropFiles.h Convert.h Convert.cpp Soundboard.h Shipping.h ProjectCheck.h ProjectCheck.cpp GameSession.h WaveEditor.h Shorthand.h Structure.h SynthEdit.h CurveEditor.h EffectEditor.h Markers.h Mixing.h MusicEdit.h Space.h Actions.cpp App.cpp ClipFiles.cpp CurveEditor.cpp Dialogue.cpp EffectEditor.cpp EventList.cpp EventParams.cpp EventPresets.cpp EventStructure.cpp GameSession.cpp LivePreview.cpp Markers.cpp MixPanel.cpp MixerView.cpp MusicPanel.cpp MusicTimeline.cpp Panels.cpp Recordings.cpp Rename.cpp SessionPanel.cpp Soundboard.cpp SpacePanel.cpp Spectrum.cpp SynthEditor.cpp Timeline.cpp TopView.cpp Transport.cpp Versions.cpp VoiceProgram.cpp WaveEditor.cpp Strings.h)
target_link_libraries(MkAudio PRIVATE mkaudio mkaudio_imgui mkkit_sdl_app mkcontract_client SDL3::SDL3-static)
target_include_directories(MkAudio SYSTEM PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../third_party/dr_libs)
if(TARGET mkaudio_steam) # directions for headphones, only in a build with Steam Audio
    target_link_libraries(MkAudio PRIVATE mkaudio_steam)
    target_compile_definitions(MkAudio PRIVATE MKAUDIO_TOOL_STEAM)
    # The measured ears, read from hrtf/ beside the executable, and the license of Steam Audio and its parts
    set(ears "${MKAUDIO_STEAMAUDIO_DIR}/data/cipic_124.sofa")
    if(EXISTS "${ears}" AND EXISTS "${MKAUDIO_STEAMAUDIO_DIR}/LICENSE")
        add_custom_command(TARGET MkAudio POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E make_directory $<TARGET_FILE_DIR:MkAudio>/hrtf
            COMMAND ${CMAKE_COMMAND} -E copy_if_different "${ears}" $<TARGET_FILE_DIR:MkAudio>/hrtf/cipic_124.sofa
            COMMAND ${CMAKE_COMMAND} -E copy_if_different "${MKAUDIO_STEAMAUDIO_DIR}/LICENSE" $<TARGET_FILE_DIR:MkAudio>/hrtf/LICENSE-SteamAudio.txt)
        install(FILES "${ears}" DESTINATION hrtf)
        install(FILES "${MKAUDIO_STEAMAUDIO_DIR}/LICENSE" DESTINATION hrtf RENAME LICENSE-SteamAudio.txt)
    endif()
endif()
if(TARGET mkaudio_opus) # to hear a clip as the export packs it
    target_link_libraries(MkAudio PRIVATE mkaudio_opus)
    target_compile_definitions(MkAudio PRIVATE MKAUDIO_TOOL_OPUS)
endif()
if(MSVC)
    target_compile_options(MkAudio PRIVATE /W4 /permissive- /utf-8)
else()
    target_compile_options(MkAudio PRIVATE -Wall -Wextra)
endif()
set_target_properties(MkAudio PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
if(MKAUDIO_BUILD_TESTS)
    # Every tr() text of the app has its line in every strings/<code>.txt (engine docs/TOOL_DESIGN.md section 4)
    add_executable(mkaudio_strings_test ../tests/StringsTest.cpp)
    target_include_directories(mkaudio_strings_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(mkaudio_strings_test PRIVATE mkaudio mkkit_strings)
    target_compile_definitions(mkaudio_strings_test PRIVATE TOOL_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}" STRINGS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../strings")
    if(MSVC)
        target_compile_options(mkaudio_strings_test PRIVATE /W4 /permissive- /utf-8)
    endif()
    add_test(NAME mkaudio_strings_test COMMAND mkaudio_strings_test)
    # MP3 and FLAC taken in as WAV (Convert.h, DropFiles.h)
    add_executable(mkaudio_convert_test ../tests/ConvertTests.cpp Convert.h Convert.cpp DropFiles.h)
    target_include_directories(mkaudio_convert_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_include_directories(mkaudio_convert_test SYSTEM PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../third_party/dr_libs)
    target_link_libraries(mkaudio_convert_test PRIVATE mkaudio)
    target_compile_definitions(mkaudio_convert_test PRIVATE MKAUDIO_TESTS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../tests")
    if(MSVC)
        target_compile_options(mkaudio_convert_test PRIVATE /W4 /permissive- /utf-8)
    else()
        target_compile_options(mkaudio_convert_test PRIVATE -Wall -Wextra)
    endif()
    add_test(NAME mkaudio_convert_test COMMAND mkaudio_convert_test WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
    # The drops of a running game (LiveDrops.h)
    add_executable(mkaudio_live_drops_test ../tests/LiveDropsTests.cpp LiveDrops.h)
    target_include_directories(mkaudio_live_drops_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(mkaudio_live_drops_test PRIVATE mkcontract_client)
    if(MSVC)
        target_compile_options(mkaudio_live_drops_test PRIVATE /W4 /permissive- /utf-8)
    else()
        target_compile_options(mkaudio_live_drops_test PRIVATE -Wall -Wextra)
    endif()
    add_test(NAME mkaudio_live_drops_test COMMAND mkaudio_live_drops_test)
    # What --write says about a new text (ProjectCheck.h)
    add_executable(mkaudio_write_check_test ../tests/WriteCheckTests.cpp ProjectCheck.h ProjectCheck.cpp)
    target_include_directories(mkaudio_write_check_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(mkaudio_write_check_test PRIVATE mkaudio mkcontract_client)
    target_compile_definitions(mkaudio_write_check_test PRIVATE MKAUDIO_TESTS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../tests")
    if(MSVC)
        target_compile_options(mkaudio_write_check_test PRIVATE /W4 /permissive- /utf-8)
    else()
        target_compile_options(mkaudio_write_check_test PRIVATE -Wall -Wextra)
    endif()
    add_test(NAME mkaudio_write_check_test COMMAND mkaudio_write_check_test)
    # The window as approved in tests/window (MkKit cmake/Golden.cmake; approve a change with MKKIT_GOLDEN_UPDATE=1)
    if(NOT CMAKE_CROSSCOMPILING) # RunGolden starts the program itself, past Wine
        mkkit_golden_test(mkaudio_window_dark MkAudio ../tests/window/dark.png ARGS --project project --select step --frames 60 --size 1300x820)
        mkkit_golden_test(mkaudio_window_light MkAudio ../tests/window/light.png ARGS --project project --select door --frames 60 --size 1300x820 --theme light --command Assets)
        mkkit_golden_test(mkaudio_window_mix MkAudio ../tests/window/mix.png ARGS --project project --select door --frames 60 --size 1300x820 --theme contrast --command Mix)
    endif()
endif()
foreach(config Debug Release RelWithDebInfo MinSizeRel)
    string(TOUPPER ${config} upper)
    set_target_properties(MkAudio PROPERTIES RUNTIME_OUTPUT_DIRECTORY_${upper} ${CMAKE_BINARY_DIR}/bin)
endforeach()

# Manifest (version from project(mkaudio VERSION ...)). exe is written without an extension, .exe is appended on Windows
set(MKAUDIO_VERSION ${PROJECT_VERSION})
configure_file(mealkit-tool.txt ${CMAKE_BINARY_DIR}/bin/mealkit-tool.txt @ONLY)
if(WIN32)
    file(READ ${CMAKE_BINARY_DIR}/bin/mealkit-tool.txt manifest)
    string(REPLACE "exe MkAudio\n" "exe MkAudio.exe\n" manifest "${manifest}")
    file(WRITE ${CMAKE_BINARY_DIR}/bin/mealkit-tool.txt "${manifest}")
endif()

install(TARGETS MkAudio RUNTIME DESTINATION .)
# Icon font (engine docs/TOOL_DESIGN.md section 2): read from beside the executable, so it is copied there and installed with it
add_custom_command(TARGET MkAudio POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different
    ${CMAKE_CURRENT_SOURCE_DIR}/../third_party/fluent-icons/FluentSystemIcons-Regular.ttf $<TARGET_FILE_DIR:MkAudio>)
install(FILES ${CMAKE_CURRENT_SOURCE_DIR}/../third_party/fluent-icons/FluentSystemIcons-Regular.ttf DESTINATION .)
# UI font (Pretendard), read from beside the icon font
add_custom_command(TARGET MkAudio POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different
    ${CMAKE_CURRENT_SOURCE_DIR}/../third_party/pretendard/Pretendard-Regular.ttf
    ${CMAKE_CURRENT_SOURCE_DIR}/../third_party/pretendard/Pretendard-SemiBold.ttf $<TARGET_FILE_DIR:MkAudio>)
install(FILES
    ${CMAKE_CURRENT_SOURCE_DIR}/../third_party/pretendard/Pretendard-Regular.ttf
    ${CMAKE_CURRENT_SOURCE_DIR}/../third_party/pretendard/Pretendard-SemiBold.ttf DESTINATION .)
install(FILES ${CMAKE_BINARY_DIR}/bin/mealkit-tool.txt DESTINATION .)
# Language files, read from beside the executable
mkkit_app_strings(MkAudio ../strings)

# App icon on the window outside Windows, and beside the exe for the Linux .desktop entry (engine docs/TOOL_DESIGN.md section 5)
mkkit_embed_file(MkAudio res/MkAudio.png kAppIconPng)
install(FILES ${CMAKE_CURRENT_SOURCE_DIR}/res/MkAudio.png DESTINATION .)
add_custom_command(TARGET MkAudio POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different ${CMAKE_CURRENT_SOURCE_DIR}/res/MkAudio.png $<TARGET_FILE_DIR:MkAudio>) # in the packaged bin folder
if(WIN32)
    target_sources(MkAudio PRIVATE res/MkAudio.rc) # app icon (engine docs/TOOL_DESIGN.md section 5)
    # rc.exe reports no dependencies: without this a regenerated icon never reaches the exe
    set_source_files_properties(res/MkAudio.rc PROPERTIES OBJECT_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/res/MkAudio.ico")
endif()

# Licenses of everything linked or bundled (tools/gen_notices.ps1 writes the file): beside the program, so every package has it
configure_file(${CMAKE_CURRENT_SOURCE_DIR}/../THIRD_PARTY_NOTICES.txt ${CMAKE_BINARY_DIR}/bin/THIRD_PARTY_NOTICES.txt COPYONLY)
install(FILES ${CMAKE_CURRENT_SOURCE_DIR}/../THIRD_PARTY_NOTICES.txt DESTINATION .)
if(MKAUDIO_BUILD_TESTS)
    find_program(MK_POWERSHELL NAMES pwsh powershell)
    if(MK_POWERSHELL) # fails when a dependency has no license entry or the file is out of date
        add_test(NAME mkaudio_notices COMMAND ${MK_POWERSHELL} -NoProfile -ExecutionPolicy Bypass -File ${CMAKE_CURRENT_SOURCE_DIR}/../tools/gen_notices.ps1 -Check)
    else()
        message(STATUS "No PowerShell: the mkaudio_notices test is left out")
    endif()
endif()
