cmake_minimum_required(VERSION 3.20)
project(tlou_xbox_probe LANGUAGES C CXX)
if(NOT CMAKE_SYSTEM_NAME STREQUAL "WindowsStore")
  message(FATAL_ERROR "Configure with -DCMAKE_SYSTEM_NAME=WindowsStore and a Windows SDK.")
endif()
if(NOT CMAKE_C_COMPILER_ID STREQUAL "Clang" OR NOT CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
  message(FATAL_ERROR "Use the ClangCL toolset (-T ClangCL) for the original TLOU System V ABI.")
endif()
set(TLOU_ROOT "${CMAKE_CURRENT_LIST_DIR}/..")
add_library(tlou_runtime_smoke STATIC
  platform/runtime_smoke.c
  "${TLOU_ROOT}/gow3_pc/src/cpu_check.c"
  "${TLOU_ROOT}/.github/ci/abi/guest.c")
target_include_directories(tlou_runtime_smoke PRIVATE
  "${TLOU_ROOT}/gow3_pc/src" "${TLOU_ROOT}/.github/ci/abi")
target_compile_options(tlou_runtime_smoke PRIVATE /clang:-std=c11 /clang:-mno-red-zone)
target_compile_definitions(tlou_runtime_smoke PRIVATE _CRT_SECURE_NO_WARNINGS WIN32_LEAN_AND_MEAN NOMINMAX)
add_executable(tlou_uwp_probe WIN32 platform/probe.cpp)
target_compile_features(tlou_uwp_probe PRIVATE cxx_std_17)
target_compile_definitions(tlou_uwp_probe PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
target_compile_options(tlou_uwp_probe PRIVATE /EHsc /bigobj)
target_link_libraries(tlou_uwp_probe PRIVATE tlou_runtime_smoke WindowsApp d3d12 dxgi)
target_link_options(tlou_uwp_probe PRIVATE /APPCONTAINER)
set_target_properties(tlou_uwp_probe PROPERTIES VS_GLOBAL_AppxPackage false VS_GLOBAL_AppxPackageSigningEnabled false)
