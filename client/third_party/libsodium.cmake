# Vendored libsodium, fetched from a pinned upstream release and integrity-checked.
# 1.0.20-RELEASE tarball; SHA-256 below was verified against the upstream minisign signature
# (key RWQf6LRCGA9i53mlYecO4IzT51TGPpvWucNSCh1CBM0QTaLn73Y7GFO3) on 2026-12-02.
# Built from portable C sources only (no assembly / CPU-specific paths), so the same recipe
# works for MinGW, Linux, Android NDK and Apple toolchains. Only Windows MinGW is verified (docs/ISSUES.md I-6).
include_guard(GLOBAL)
enable_language(C)
include(FetchContent)
set(BC_SODIUM_URL "https://github.com/jedisct1/libsodium/releases/download/1.0.20-RELEASE/libsodium-1.0.20.tar.gz"
    CACHE STRING "libsodium source tarball (pinned)")
set(BC_SODIUM_SHA256 "ebb65ef6ca439333c2bb41a0c1990587288da07f6c7fd07cb3a18cc18d30ce19")
FetchContent_Declare(bc_libsodium URL ${BC_SODIUM_URL} URL_HASH SHA256=${BC_SODIUM_SHA256} DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
FetchContent_GetProperties(bc_libsodium)
if(NOT bc_libsodium_POPULATED)
  FetchContent_Populate(bc_libsodium)
endif()
set(_sd ${bc_libsodium_SOURCE_DIR}/src/libsodium)
set(VERSION 1.0.20)
set(SODIUM_LIBRARY_VERSION_MAJOR 26)
set(SODIUM_LIBRARY_VERSION_MINOR 2)
set(SODIUM_LIBRARY_MINIMAL_DEF "")
# version.h is generated next to export.h (it includes "export.h"); the source dir lives in the build tree (_deps)
configure_file(${_sd}/include/sodium/version.h.in ${_sd}/include/sodium/version.h @ONLY)
file(GLOB_RECURSE _sodium_src CONFIGURE_DEPENDS ${_sd}/*.c)
add_library(bc_sodium STATIC ${_sodium_src})
target_include_directories(bc_sodium
  PUBLIC ${_sd}/include
  PRIVATE ${_sd}/include/sodium)
target_compile_definitions(bc_sodium PUBLIC SODIUM_STATIC=1
  PRIVATE CONFIGURED=1 HAVE_STDINT_H=1 HAVE_INTTYPES_H=1)
if(CMAKE_C_BYTE_ORDER STREQUAL "BIG_ENDIAN")
  target_compile_definitions(bc_sodium PRIVATE NATIVE_BIG_ENDIAN=1)
else()
  target_compile_definitions(bc_sodium PRIVATE NATIVE_LITTLE_ENDIAN=1)
endif()
if(APPLE)
  target_compile_definitions(bc_sodium PRIVATE HAVE_ARC4RANDOM=1 HAVE_ARC4RANDOM_BUF=1)
elseif(UNIX)
  target_compile_definitions(bc_sodium PRIVATE _GNU_SOURCE=1 HAVE_PTHREAD=1)
endif()
if(NOT MSVC)
  target_compile_options(bc_sodium PRIVATE -w)   # third-party: do not inherit our warning policy
endif()
set_target_properties(bc_sodium PROPERTIES C_STANDARD 99 POSITION_INDEPENDENT_CODE ON)
add_library(blockclash::sodium ALIAS bc_sodium)
