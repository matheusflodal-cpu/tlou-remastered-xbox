cmake_minimum_required(VERSION 3.20)
project(tlou_xbox_probe LANGUAGES CXX)
if(NOT CMAKE_SYSTEM_NAME STREQUAL "WindowsStore")
  message(FATAL_ERROR "Configure with -DCMAKE_SYSTEM_NAME=WindowsStore and a Windows SDK.")
endif()
# The hosted VS UWP toolset is MSVC-only. Keep the already validated UWP
# host/linker, compiling guest ABI C objects with standalone clang-cl.
# Configure and build from a VS x64 developer command prompt.
find_program(TLOU_CLANG_CL NAMES clang-cl REQUIRED)
set(TLOU_ROOT "${CMAKE_CURRENT_LIST_DIR}/..")
set(runtime_dir "${CMAKE_CURRENT_BINARY_DIR}/runtime-objects/$<CONFIG>")
set(runtime_objects "")
foreach(source IN ITEMS
    "${CMAKE_CURRENT_LIST_DIR}/platform/runtime_smoke.c"
    "${CMAKE_CURRENT_LIST_DIR}/platform/low_map.c"
    "${CMAKE_CURRENT_LIST_DIR}/platform/memory_smoke_support.c"
    "${TLOU_ROOT}/gow3_pc/src/runtime_memory.c"
    "${TLOU_ROOT}/gow3_pc/src/runtime_thread.c"
    "${CMAKE_CURRENT_LIST_DIR}/platform/guest_jump.c"
    "${TLOU_ROOT}/gow3_pc/src/red_zone.c"
    "${TLOU_ROOT}/gow3_pc/src/cpu_check.c"
    "${TLOU_ROOT}/.github/ci/abi/guest.c")
  get_filename_component(stem "${source}" NAME_WE)
  set(obj "${runtime_dir}/${stem}.obj")
  add_custom_command(OUTPUT "${obj}"
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${runtime_dir}"
    COMMAND "${TLOU_CLANG_CL}" /nologo /TC /c /O2
      "$<IF:$<CONFIG:Debug>,/MDd,/MD>" /clang:-std=c11 /clang:-mno-red-zone /clang:-masm=att
      /DWINAPI_FAMILY=WINAPI_FAMILY_APP /DTLOU_UWP=1 /D_CRT_SECURE_NO_WARNINGS
      /DWIN32_LEAN_AND_MEAN /DNOMINMAX
      "/I${CMAKE_CURRENT_LIST_DIR}/platform" "/I${TLOU_ROOT}/gow3_pc/src" "/I${TLOU_ROOT}/.github/ci/abi"
      "/Fo${obj}" "${source}"
    DEPENDS "${source}" "${TLOU_ROOT}/gow3_pc/src/cpu_check.h"
      "${TLOU_ROOT}/.github/ci/abi/guest.h"
      "${TLOU_ROOT}/gow3_pc/src/rwlock_rp.h"
      "${TLOU_ROOT}/gow3_pc/src/runtime.h"
      "${TLOU_ROOT}/gow3_pc/src/boot_header.h"
      "${TLOU_ROOT}/gow3_pc/src/boot_tables.h"
      "${TLOU_ROOT}/gow3_pc/src/guest_tls.h"
      "${TLOU_ROOT}/gow3_pc/src/red_zone.h"
      "${TLOU_ROOT}/gow3_pc/src/compat_win.h"
      "${CMAKE_CURRENT_LIST_DIR}/platform/guest_memory.inc"
      "${CMAKE_CURRENT_LIST_DIR}/platform/guest_swap.inc"
      "${CMAKE_CURRENT_LIST_DIR}/platform/guest_memory_selftest.inc"
    VERBATIM)
  list(APPEND runtime_objects "${obj}")
endforeach()
set(runtime_lib "${runtime_dir}/tlou_runtime_smoke.lib")
add_custom_command(OUTPUT "${runtime_lib}"
  COMMAND "${CMAKE_AR}" /NOLOGO "/OUT:${runtime_lib}" ${runtime_objects}
  DEPENDS ${runtime_objects} VERBATIM)
add_custom_target(tlou_runtime_smoke_build DEPENDS "${runtime_lib}")
add_executable(tlou_uwp_probe WIN32 platform/probe.cpp platform/pager_host.cpp platform/fault_smoke.cpp)
add_dependencies(tlou_uwp_probe tlou_runtime_smoke_build)
target_compile_features(tlou_uwp_probe PRIVATE cxx_std_17)
target_compile_definitions(tlou_uwp_probe PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
target_compile_options(tlou_uwp_probe PRIVATE /EHsc /bigobj)
# Scoped native SEH must retain asynchronous exception handling metadata.
set_source_files_properties(platform/fault_smoke.cpp PROPERTIES COMPILE_OPTIONS "/EHa;/Od")
target_link_libraries(tlou_uwp_probe PRIVATE "${runtime_lib}" WindowsApp d3d12 dxgi)
target_link_options(tlou_uwp_probe PRIVATE /APPCONTAINER)
set_target_properties(tlou_uwp_probe PROPERTIES VS_GLOBAL_AppxPackage false VS_GLOBAL_AppxPackageSigningEnabled false)

# Optional direct Vulkan ICD diagnostic. CI compiles against pinned Khronos
# headers, but packages the driver only when explicitly supplied.
set(TLOU_VULKAN_HEADERS "" CACHE PATH "Vulkan-Headers repository root")
if(TLOU_VULKAN_HEADERS)
  if(NOT EXISTS "${TLOU_VULKAN_HEADERS}/include/vulkan/vulkan.h")
    message(FATAL_ERROR "Invalid TLOU_VULKAN_HEADERS")
  endif()
  target_sources(tlou_uwp_probe PRIVATE platform/dozen_probe.cpp)
  target_include_directories(tlou_uwp_probe PRIVATE "${TLOU_VULKAN_HEADERS}/include")
  target_compile_definitions(tlou_uwp_probe PRIVATE TLOU_DOZEN_PROBE=1)
endif()

set(TLOU_PROBE_SHADERS "" CACHE PATH "Directory containing generated probe_shaders.h")
if(TLOU_PROBE_SHADERS)
  if(NOT TLOU_VULKAN_HEADERS OR NOT EXISTS "${TLOU_PROBE_SHADERS}/probe_shaders.h")
    message(FATAL_ERROR "Missing generated probe shader header or Vulkan headers")
  endif()
  target_include_directories(tlou_uwp_probe PRIVATE "${TLOU_PROBE_SHADERS}")
  target_compile_definitions(tlou_uwp_probe PRIVATE TLOU_DOZEN_SHADERS=1)
endif()
