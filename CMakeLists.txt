cmake_minimum_required(VERSION 3.20)

project(Feather VERSION 0.1.0 LANGUAGES CXX RC)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(FEATHER_XP "Build a Windows XP SP3 compatible executable" ON)
option(FEATHER_STATIC_RUNTIME "Link the C/C++ runtime statically" ON)
option(FEATHER_BUILD_TESTS "Build the console test runner" ON)

add_compile_definitions(
  UNICODE
  _UNICODE
  WIN32_LEAN_AND_MEAN
  NOMINMAX
  _WIN32_WINNT=0x0501
  WINVER=0x0501
  _WIN32_IE=0x0600
  FEATHER_VERSION="${PROJECT_VERSION}"
)

if(MSVC)
  # C++ only: the XP build also assembles a small .asm file, and MASM rejects cl.exe switches.
  add_compile_options(
    $<$<COMPILE_LANGUAGE:CXX>:/W4>
    $<$<COMPILE_LANGUAGE:CXX>:/Zc:__cplusplus>
    $<$<COMPILE_LANGUAGE:CXX>:/utf-8>
    $<$<COMPILE_LANGUAGE:CXX>:/wd4996>
  )
  # The Windows 7.1A headers shipped for XP predate /permissive-, and objbase.h does not parse under it.
  if(NOT FEATHER_XP)
    add_compile_options($<$<COMPILE_LANGUAGE:CXX>:/permissive->)
  endif()
endif()

# The XP build masks the two runtime imports that only exist from XP SP2 on; see xpcompat.asm.
set(FEATHER_XP_COMPAT_SOURCES)
if(FEATHER_XP AND MSVC AND CMAKE_SIZEOF_VOID_P EQUAL 4)
  enable_language(ASM_MASM)
  set(FEATHER_XP_COMPAT_SOURCES src/common/xpcompat.asm)
endif()

add_library(feather_core STATIC
  src/common/json.cpp
  src/common/util.cpp
  src/core/appsettings.cpp
  src/core/config.cpp
  src/core/http.cpp
  src/core/paths.cpp
  src/core/pricing.cpp
  src/core/session.cpp
  src/core/shell.cpp
  src/core/providers.cpp
  src/core/agent.cpp
)

target_include_directories(feather_core PUBLIC src)

if(MSVC AND FEATHER_STATIC_RUNTIME)
  set_property(TARGET feather_core PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

add_executable(feather WIN32
  src/main.cpp
  ${FEATHER_XP_COMPAT_SOURCES}
  src/ui/chatview.cpp
  src/ui/mainwindow.cpp
  src/ui/settings.cpp
  src/ui/theme.cpp
  src/ui/resources.rc
)

target_link_libraries(feather PRIVATE
  feather_core
  comctl32
  comdlg32
  crypt32
  gdiplus
  ole32
  shell32
  shlwapi
  uxtheme
  version
  wininet
)

if(MSVC AND FEATHER_STATIC_RUNTIME)
  set_property(TARGET feather PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

set_target_properties(feather PROPERTIES OUTPUT_NAME "Feather")
if(MSVC AND FEATHER_XP)
  # SafeSEH came with XP SP2, and the tiny assembler shim has no handler table, so the XP image is built
  # without it rather than failing the link.
  target_link_options(feather PRIVATE /SUBSYSTEM:WINDOWS,5.01 /SAFESEH:NO)
endif()
if(MSVC)
  # The manifest is compiled from resources.rc (common controls v6 + XP-compatible
  # execution level); the linker's generated manifest would collide with it.
  target_link_options(feather PRIVATE /MANIFEST:NO)
endif()

if(FEATHER_BUILD_TESTS)
  add_executable(feather_tests tests/test_main.cpp)
  target_link_libraries(feather_tests PRIVATE feather_core wininet crypt32 shell32 ole32)
  if(MSVC AND FEATHER_STATIC_RUNTIME)
    set_property(TARGET feather_tests PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
  endif()
  enable_testing()
  add_test(NAME feather_tests COMMAND feather_tests)
endif()