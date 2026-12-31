# mkkit_golden_test(<test name> <tool target> <picture.png> [TOLERANCE <percent>] ARGS <arguments...>)
# Runs the tool without a display (SDL's dummy video driver and software renderer), saves its window and compares it with the approved
# picture. The test fails when more than TOLERANCE percent of the pixels differ (default 0.3; letters may move by a pixel between systems).
# The tool starts in the picture's folder with an empty user folder, so ARGS may name a project beside the picture ("--project ../data/demo").
# Approve what the tool draws now:  MKKIT_GOLDEN_UPDATE=1 ctest -R golden   and look at the pictures before committing them.
# On a failure the build folder has <test name>.png (now) and <test name>_diff.png (the differences in red).
include_guard(GLOBAL)
function(mkkit_golden_test name tool picture)
    cmake_parse_arguments(golden "" "TOLERANCE" "ARGS" ${ARGN})
    if(NOT golden_TOLERANCE)
        set(golden_TOLERANCE 0.3)
    endif()
    if(NOT TARGET mkkit_golden_compare)
        add_executable(mkkit_golden_compare "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/GoldenCompare.cpp")
        target_link_libraries(mkkit_golden_compare PRIVATE SDL3::SDL3-static)
        target_compile_features(mkkit_golden_compare PRIVATE cxx_std_20)
        if(MSVC)
            target_compile_options(mkkit_golden_compare PRIVATE /utf-8 /Zc:__cplusplus)
        endif()
    endif()
    get_filename_component(picture "${picture}" ABSOLUTE)
    string(JOIN "|" args ${golden_ARGS}) # a list doesn't survive the command line
    add_test(NAME ${name} COMMAND ${CMAKE_COMMAND} "-DTOOL=$<TARGET_FILE:${tool}>" "-DCOMPARE=$<TARGET_FILE:mkkit_golden_compare>" "-DPICTURE=${picture}"
        "-DOUT=${CMAKE_CURRENT_BINARY_DIR}/golden/${name}" "-DTOLERANCE=${golden_TOLERANCE}" "-DTOOL_ARGS=${args}" -P "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/RunGolden.cmake")
    set_tests_properties(${name} PROPERTIES TIMEOUT 120)
endfunction()
