# mkcontract: the contract between MealKit tools (MealKit-Contract). Built standalone it includes tests; added by another project with
# add_subdirectory, only the libraries.
#   cmake -S . -B build/linux && cmake --build build/linux && ctest --test-dir build/linux   (build/<os>: windows, linux, macos)
# Targets:
#   mkcontract          text files, user folder, tool manifests, live connection info, module list, co-edit ops, writing asset files, asset references (standard library only)
#   mkcontract_client   live connection client (sockets). Tools link it; the engine doesn't
cmake_minimum_required(VERSION 3.25)
project(mkcontract VERSION 0.21.0 LANGUAGES CXX)

option(MKCONTRACT_BUILD_TESTS "Build mkcontract tests" ${PROJECT_IS_TOP_LEVEL})

add_library(mkcontract STATIC
    include/mkcontract/Text.h
    include/mkcontract/Files.h
    include/mkcontract/User.h
    include/mkcontract/Project.h
    include/mkcontract/Tool.h
    include/mkcontract/Json.h
    include/mkcontract/Live.h
    include/mkcontract/Modules.h
    include/mkcontract/Coedit.h
    include/mkcontract/CoeditPaint.h
    include/mkcontract/CoeditSession.h
    include/mkcontract/References.h
    include/mkcontract/Write.h
    include/mkcontract/Formats.h
    include/mkcontract/Fuzz.h
    src/Text.cpp
    src/Files.cpp
    src/User.cpp
    src/Project.cpp
    src/Tool.cpp
    src/Json.cpp
    src/Live.cpp
    src/Modules.cpp
    src/Coedit.cpp
    src/CoeditPaint.cpp
    src/CoeditSession.cpp
    src/References.cpp
    src/Write.cpp
    src/Formats.cpp)
target_include_directories(mkcontract PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>)
target_compile_features(mkcontract PUBLIC cxx_std_20)
target_compile_definitions(mkcontract PUBLIC MKCONTRACT_VERSION="${PROJECT_VERSION}")

find_package(Threads REQUIRED)
add_library(mkcontract_client STATIC include/mkcontract/Client.h src/Client.cpp src/Sockets.h include/mkcontract/Preview.h src/Preview.cpp
    include/mkcontract/Events.h src/Events.cpp include/mkcontract/CoeditNet.h src/CoeditNet.cpp)
target_link_libraries(mkcontract_client PUBLIC mkcontract Threads::Threads) # Preview.h and Events.h have a thread each
if(WIN32)
    target_link_libraries(mkcontract_client PRIVATE ws2_32)
endif()

foreach(target mkcontract mkcontract_client)
    if(MSVC)
        target_compile_options(${target} PRIVATE /W4 /permissive- /utf-8 /Zc:__cplusplus)
        target_compile_definitions(${target} PRIVATE _CRT_SECURE_NO_WARNINGS)
    else()
        target_compile_options(${target} PRIVATE -Wall -Wextra)
    endif()
endforeach()

if(MKCONTRACT_BUILD_TESTS)
    enable_testing()
    add_executable(mkcoedit_server tools/CoeditServer.cpp tools/SessionFiles.cpp tools/SessionFiles.h)
    target_link_libraries(mkcoedit_server PRIVATE mkcontract mkcontract_client)
    if(MSVC)
        target_compile_options(mkcoedit_server PRIVATE /W4 /permissive- /utf-8)
        target_compile_definitions(mkcoedit_server PRIVATE _CRT_SECURE_NO_WARNINGS)
    else()
        target_compile_options(mkcoedit_server PRIVATE -Wall -Wextra)
    endif()
    add_executable(mkcontract_tests tests/ContractTests.cpp tools/SessionFiles.cpp tools/SessionFiles.h)
    target_link_libraries(mkcontract_tests PRIVATE mkcontract mkcontract_client)
    if(MSVC)
        target_compile_options(mkcontract_tests PRIVATE /W4 /permissive- /utf-8)
        target_compile_definitions(mkcontract_tests PRIVATE _CRT_SECURE_NO_WARNINGS)
    else()
        target_compile_options(mkcontract_tests PRIVATE -Wall -Wextra)
    endif()
    add_test(NAME mkcontract_tests COMMAND mkcontract_tests WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
    add_executable(mkcontract_fuzz tests/FuzzTests.cpp)
    target_link_libraries(mkcontract_fuzz PRIVATE mkcontract mkcontract_client)
    if(MSVC)
        target_compile_options(mkcontract_fuzz PRIVATE /W4 /permissive- /utf-8)
        target_compile_definitions(mkcontract_fuzz PRIVATE _CRT_SECURE_NO_WARNINGS)
    else()
        target_compile_options(mkcontract_fuzz PRIVATE -Wall -Wextra)
    endif()
    add_test(NAME mkcontract_fuzz COMMAND mkcontract_fuzz WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
endif()
