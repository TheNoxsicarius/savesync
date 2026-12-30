cmake_minimum_required(VERSION 3.22)
project(savesync C)
set(CORE ${CMAKE_CURRENT_SOURCE_DIR}/../../../../../core)
add_library(savesync SHARED jni.c ${CORE}/src/engine.c ${CORE}/src/manifest.c
    ${CORE}/src/fsutil.c ${CORE}/src/sha256.c ${CORE}/src/transport_http.c)
target_include_directories(savesync PRIVATE ${CORE}/include)
target_compile_definitions(savesync PRIVATE _GNU_SOURCE)
