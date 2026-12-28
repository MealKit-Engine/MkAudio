# mkkit_app_strings(<target> <folder>): the app's language files (<folder>/<code>.txt, include/mkkit/Strings.h) and the kit's
# own go beside the program, into strings/ and strings/mkkit/, and are installed with it. A changed or added file is copied by
# the next build without linking the program again.
function(mkkit_app_strings target folder)
    get_filename_component(folder "${folder}" ABSOLUTE)
    set(kit "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../strings")
    file(GLOB own CONFIGURE_DEPENDS "${folder}/*.txt")
    file(GLOB shared CONFIGURE_DEPENDS "${kit}/*.txt")
    if(NOT own)
        message(FATAL_ERROR "mkkit_app_strings: no language files in ${folder}")
    endif()
    set(stamp "${CMAKE_CURRENT_BINARY_DIR}/${target}_strings.stamp")
    add_custom_command(OUTPUT "${stamp}"
        COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:${target}>/strings/mkkit"
        COMMAND ${CMAKE_COMMAND} -E copy ${own} "$<TARGET_FILE_DIR:${target}>/strings"
        COMMAND ${CMAKE_COMMAND} -E copy ${shared} "$<TARGET_FILE_DIR:${target}>/strings/mkkit"
        COMMAND ${CMAKE_COMMAND} -E touch "${stamp}"
        DEPENDS ${own} ${shared} VERBATIM)
    add_custom_target(${target}_strings DEPENDS "${stamp}")
    add_dependencies(${target} ${target}_strings)
    install(FILES ${own} DESTINATION strings)
    install(FILES ${shared} DESTINATION strings/mkkit)
endfunction()
