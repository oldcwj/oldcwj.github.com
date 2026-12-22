# MSI File Viewer - libmspack corresponding source and relink materials

This directory provides the corresponding source and build materials for the
libmspack library used by MSI File Viewer (package `com.coobbi.msifileviewer`).

## Source archive

- File: `libmspack-4df0e3d2ba6557ff54574a7182888f8546815315.tar.gz`
- Upstream: https://github.com/kyz/libmspack
- Commit: `4df0e3d2ba6557ff54574a7182888f8546815315`
- Version: libmspack 0.12alpha (master snapshot)
- SHA-256: `f942686d4db52184933169820456770edf73c12fbf6df92f178a6737dd12f8ec`
- Modifications to libmspack: **None**. The archive is the unmodified upstream source snapshot.

## Library layout in the app

- `libmspack.so`: independent shared library built from unmodified upstream
  libmspack sources (`cabd.c`, `mszipd.c`, `lzxd.c`, `qtmd.c`, `crc32.c`, `system.c`).
- `libmsiaudit.so`: JNI bridge library that links dynamically against `libmspack.so`
  via `DT_NEEDED`; libmspack is not statically merged into the JNI library.

## Relink/build files for the current app version

- `native/msiaudit_jni.c`: JNI bridge for `com.coobbi.msifileviewer.core.NativeCab`
  (exports `Java_com_coobbi_msifileviewer_core_NativeCab_nativeExtractBatch`,
  `..._nativeRequestCancel`, and `..._nativeResetCancel`).
- `native/CMakeLists.txt`: builds `libmspack.so` and `libmsiaudit.so`.
- `native/libmspack.map`: version script exporting `mspack_create_cab_decompressor`
  and `mspack_destroy_cab_decompressor`.
- `COPYING.LIB`, `AUTHORS`, `README`: upstream license and notices.
- `NOTICE.txt`: third-party notice included with the app.

## Build environment

- Android NDK 26.1.10909125
- CMake 3.22.1
- Gradle 8.13 / Android Gradle Plugin 8.11.0
- Android minSdk 24, compileSdk/targetSdk 36
- ABIs: arm64-v8a, x86_64

## How to use these materials

Extract the unmodified upstream archive, copy or reference the three files under
`native/` alongside the upstream `mspack` source tree as configured in
`native/CMakeLists.txt`, and build with the Android NDK/CMake versions above.
You can also replace `libmspack.so` in a compatible build with a build produced
from the unmodified upstream sources.

The JNI bridge and version script are project-specific materials for MSI File
Viewer and are not modifications to libmspack itself.
