cmake_minimum_required(VERSION 3.22.1)
project(msifileviewer_native C)

set(LIBMSPACK_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../third_party/libmspack/mspack")

# libmspack.so: independent shared library from unmodified upstream sources.
add_library(mspack SHARED
        "${LIBMSPACK_DIR}/cabd.c"
        "${LIBMSPACK_DIR}/mszipd.c"
        "${LIBMSPACK_DIR}/lzxd.c"
        "${LIBMSPACK_DIR}/qtmd.c"
        "${LIBMSPACK_DIR}/crc32.c"
        "${LIBMSPACK_DIR}/system.c")
target_include_directories(mspack PUBLIC "${LIBMSPACK_DIR}")
target_compile_options(mspack PRIVATE -O2 -Wall -Wextra -Wno-unused-parameter)
target_link_options(mspack PRIVATE
        "-Wl,-soname,libmspack.so"
        "-Wl,--version-script=${CMAKE_CURRENT_SOURCE_DIR}/libmspack.map"
        "-Wl,-z,max-page-size=16384")

# libmsiaudit.so: JNI bridge, dynamically linked against libmspack.so.
add_library(msiaudit SHARED msiaudit_jni.c)
target_include_directories(msiaudit PRIVATE "${LIBMSPACK_DIR}")
target_compile_options(msiaudit PRIVATE -O2 -fvisibility=hidden -Wall -Wextra -Wno-unused-parameter)
target_link_options(msiaudit PRIVATE
        "-Wl,-soname,libmsiaudit.so"
        "-Wl,-z,max-page-size=16384")
target_link_libraries(msiaudit PRIVATE mspack log)
