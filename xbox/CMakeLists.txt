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
    "${TLOU_ROOT}/gow3_pc/src/runtime_mutex.c"
    "${TLOU_ROOT}/gow3_pc/src/runtime_rwlock.c"
    "${TLOU_ROOT}/gow3_pc/src/runtime_sema.c"
    "${CMAKE_CURRENT_LIST_DIR}/platform/guest_clock.c"
    "${CMAKE_CURRENT_LIST_DIR}/platform/app0.c"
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
      "${TLOU_ROOT}/gow3_pc/src/sync_monitor.inc"
      "${TLOU_ROOT}/gow3_pc/src/sync_wait.h"
      "${TLOU_ROOT}/gow3_pc/src/runtime.h"
      "${TLOU_ROOT}/gow3_pc/src/boot_header.h"
      "${TLOU_ROOT}/gow3_pc/src/boot_tables.h"
      "${CMAKE_CURRENT_LIST_DIR}/platform/clock_calibration.h"
      "${TLOU_ROOT}/gow3_pc/src/guest_clock.h"
      "${TLOU_ROOT}/gow3_pc/src/guest_usage.inc"
      "${TLOU_ROOT}/gow3_pc/src/guest_timezone.inc"
      "${TLOU_ROOT}/gow3_pc/src/guest_calendar.inc"
      "${TLOU_ROOT}/gow3_pc/src/guest_rtc_now.inc"
      "${TLOU_ROOT}/gow3_pc/src/guest_rtc_text.inc"
      "${TLOU_ROOT}/gow3_pc/src/guest_signal_mask.h"
      "${TLOU_ROOT}/gow3_pc/src/guest_inet.inc"
      "${TLOU_ROOT}/gow3_pc/src/guest_png.inc"
      "${TLOU_ROOT}/gow3_pc/src/guest_file.h"
      "${TLOU_ROOT}/gow3_pc/src/guest_utimes.h"
      "${TLOU_ROOT}/gow3_pc/src/guest_directory.h"
      "${CMAKE_CURRENT_LIST_DIR}/platform/app0_directory.inc"
      "${CMAKE_CURRENT_LIST_DIR}/platform/directory_batch.h"
      "${TLOU_ROOT}/gow3_pc/src/file_read_abi.inc"
      "${TLOU_ROOT}/gow3_pc/src/file_write_abi.inc"
      "${CMAKE_CURRENT_LIST_DIR}/platform/temp0.inc"
      "${CMAKE_CURRENT_LIST_DIR}/platform/temp_paths.inc"
      "${TLOU_ROOT}/gow3_pc/src/guest_errno.inc"
      "${TLOU_ROOT}/gow3_pc/src/guest_sleep.inc"
      "${TLOU_ROOT}/gow3_pc/src/guest_tls.h"
      "${TLOU_ROOT}/gow3_pc/src/linked_tls.inc"
      "${TLOU_ROOT}/gow3_pc/src/main_module.inc"
      "${CMAKE_CURRENT_LIST_DIR}/platform/module_queries.inc"
      "${TLOU_ROOT}/gow3_pc/src/application_heap.inc"
      "${TLOU_ROOT}/gow3_pc/src/thread_keys.inc"
      "${CMAKE_CURRENT_LIST_DIR}/platform/thread_selftest.inc"
      "${TLOU_ROOT}/gow3_pc/src/import_symbols.inc"
      "${TLOU_ROOT}/gow3_pc/src/import_names.inc"
      "${CMAKE_CURRENT_LIST_DIR}/platform/boot_runtime.inc"
      "${CMAKE_CURRENT_LIST_DIR}/platform/user_events.inc"
      "${CMAKE_CURRENT_LIST_DIR}/platform/boot_initializers.h"
      "${CMAKE_CURRENT_LIST_DIR}/platform/boot_initializers.inc"
      "${CMAKE_CURRENT_LIST_DIR}/platform/packaged_imports.inc"
      "${TLOU_ROOT}/gow3_pc/src/heap_trace.inc"
      "${TLOU_ROOT}/gow3_pc/src/startup_imports.inc"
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
add_executable(tlou_uwp_probe WIN32 platform/game_image.cpp platform/probe.cpp platform/pager_host.cpp platform/fault_smoke.cpp)
add_dependencies(tlou_uwp_probe tlou_runtime_smoke_build)
target_compile_features(tlou_uwp_probe PRIVATE cxx_std_17)
target_compile_definitions(tlou_uwp_probe PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
target_compile_options(tlou_uwp_probe PRIVATE /EHsc /bigobj)
# Scoped native SEH must retain asynchronous exception handling metadata.
set_source_files_properties(platform/fault_smoke.cpp PROPERTIES COMPILE_OPTIONS "/EHa;/Od")
target_link_libraries(tlou_uwp_probe PRIVATE "${runtime_lib}" WindowsApp d3d12 dxgi bcrypt)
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

# First native C++ renderer milestone: original GCN instruction decoder and IR
# type implementation. Separate clang-cl objects preserve the PS4 ABI syntax;
# use the same MSVC UWP CRT/linker as the already tested C runtime.
set(TLOU_RENDERER_FMT "" CACHE PATH "Pinned fmt source root")
set(TLOU_RENDERER_MAGIC_ENUM "" CACHE PATH "Pinned magic_enum source root")
set(TLOU_RENDERER_BOOST "" CACHE PATH "Pinned Boost header root")
if(TLOU_RENDERER_FMT OR TLOU_RENDERER_MAGIC_ENUM)
  if(NOT EXISTS "${TLOU_RENDERER_FMT}/include/fmt/format.h" OR
     NOT EXISTS "${TLOU_RENDERER_MAGIC_ENUM}/include/magic_enum/magic_enum.hpp" OR
     NOT EXISTS "${TLOU_RENDERER_BOOST}/include/boost/container/small_vector.hpp")
    message(FATAL_ERROR "Both original renderer header dependencies are required")
  endif()
  set(renderer_root "${TLOU_ROOT}/gow3_pc/gpu")
  set(renderer_objects "")
  set(renderer_dir "${CMAKE_CURRENT_BINARY_DIR}/renderer-objects/$<CONFIG>")
  file(GLOB_RECURSE renderer_headers CONFIGURE_DEPENDS
    "${renderer_root}/shadps4/shader_recompiler/*.h"
    "${renderer_root}/shadps4/common/*.h"
    "${renderer_root}/shadps4/video_core/amdgpu/*.h"
    "${renderer_root}/shim/common/*.h")
  set(renderer_sources
      "${renderer_root}/shadps4/shader_recompiler/frontend/decode.cpp"
      "${renderer_root}/shadps4/shader_recompiler/frontend/format.cpp"
      "${renderer_root}/shadps4/shader_recompiler/frontend/instruction.cpp"
      "${renderer_root}/shadps4/shader_recompiler/frontend/control_flow_graph.cpp"
      "${renderer_root}/shadps4/shader_recompiler/ir/type.cpp"
      "${renderer_root}/shadps4/shader_recompiler/ir/attribute.cpp"
      "${renderer_root}/shadps4/shader_recompiler/ir/patch.cpp"
      "${renderer_root}/shadps4/shader_recompiler/ir/opcodes.cpp"
      "${renderer_root}/shadps4/shader_recompiler/ir/value.cpp"
      "${renderer_root}/shadps4/shader_recompiler/ir/microinstruction.cpp"
      "${renderer_root}/shadps4/shader_recompiler/ir/basic_block.cpp"
      "${renderer_root}/shadps4/shader_recompiler/ir/ir_emitter.cpp"
      "${renderer_root}/shadps4/shader_recompiler/ir/post_order.cpp"
      "${renderer_root}/shadps4/shader_recompiler/ir/dominance.cpp"
      "${renderer_root}/shadps4/shader_recompiler/ir/passes/constant_propagation_pass.cpp"
      "${renderer_root}/shadps4/video_core/amdgpu/pixel_format.cpp"
      "${CMAKE_CURRENT_LIST_DIR}/platform/original_gcn_probe.cpp")
  set(TLOU_FULL_COMPILER_DIR "" CACHE PATH "Prebuilt complete clang-cl compiler archives")
  if(TLOU_FULL_COMPILER_DIR)
    set(renderer_sources "${CMAKE_CURRENT_LIST_DIR}/platform/original_gcn_probe.cpp")
    foreach(lib tlou_shader_probe_support.lib tlou_shader_compiler.lib zydis/Zydis.lib zydis/zycore/Zycore.lib)
      if(NOT EXISTS "${TLOU_FULL_COMPILER_DIR}/${lib}")
        message(FATAL_ERROR "Missing complete compiler library: ${lib}")
      endif()
      target_link_libraries(tlou_uwp_probe PRIVATE "${TLOU_FULL_COMPILER_DIR}/${lib}")
    endforeach()
    target_compile_definitions(tlou_uwp_probe PRIVATE TLOU_FULL_COMPILER_PROBE=1)
  endif()
  foreach(source IN LISTS renderer_sources)
    get_filename_component(stem "${source}" NAME_WE)
    set(obj "${renderer_dir}/${stem}.obj")
    add_custom_command(OUTPUT "${obj}"
      COMMAND "${CMAKE_COMMAND}" -E make_directory "${renderer_dir}"
      COMMAND "${TLOU_CLANG_CL}" /nologo /TP /c /O2 /EHsc /std:c++latest
        /Zc:__cplusplus /bigobj /clang:-fconstexpr-steps=10000000
        "$<IF:$<CONFIG:Debug>,/MDd,/MD>" /DWINAPI_FAMILY=WINAPI_FAMILY_APP
        /DWIN32_LEAN_AND_MEAN /DNOMINMAX /D_CRT_SECURE_NO_WARNINGS /DFMT_HEADER_ONLY
        /FIoptional /FIbit /FIcstring
        "/I${renderer_root}/shim" "/I${renderer_root}/shadps4"
        "/I${TLOU_RENDERER_FMT}/include" "/I${TLOU_RENDERER_MAGIC_ENUM}/include"
        "/I${TLOU_RENDERER_BOOST}/include"
        "/Fo${obj}" "${source}"
      DEPENDS "${source}" ${renderer_headers} VERBATIM)
    list(APPEND renderer_objects "${obj}")
  endforeach()
  set(renderer_lib "${renderer_dir}/tlou_gcn_frontend.lib")
  add_custom_command(OUTPUT "${renderer_lib}"
    COMMAND "${CMAKE_AR}" /NOLOGO "/OUT:${renderer_lib}" ${renderer_objects}
    DEPENDS ${renderer_objects} VERBATIM)
  add_custom_target(tlou_gcn_frontend_build DEPENDS "${renderer_lib}")
  add_dependencies(tlou_uwp_probe tlou_gcn_frontend_build)
  target_link_libraries(tlou_uwp_probe PRIVATE "${renderer_lib}")
  target_compile_definitions(tlou_uwp_probe PRIVATE TLOU_ORIGINAL_GCN=1)
endif()

# Compile the vendored Sirit assembler with the same native UWP C++ compiler.
# No desktop loader or game data is required. Use the original SPIR-V headers.
if(TLOU_PROBE_SHADERS AND TLOU_RENDERER_FMT)
  set(sirit_root "${TLOU_ROOT}/gow3_pc/gpu/third_party/sirit")
  file(GLOB sirit_instructions CONFIGURE_DEPENDS "${sirit_root}/src/instructions/*.cpp")
  if(TLOU_FULL_COMPILER_DIR)
    target_include_directories(tlou_uwp_probe PRIVATE "${sirit_root}/include" "${sirit_root}/externals/SPIRV-Headers/include")
    target_compile_features(tlou_uwp_probe PRIVATE cxx_std_20)
  else()
  add_library(tlou_sirit STATIC "${sirit_root}/src/sirit.cpp" ${sirit_instructions})
  target_include_directories(tlou_sirit PUBLIC "${sirit_root}/include"
    "${sirit_root}/externals/SPIRV-Headers/include" PRIVATE "${sirit_root}/src")
  target_compile_features(tlou_sirit PUBLIC cxx_std_20)
  target_compile_definitions(tlou_sirit PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
  target_compile_options(tlou_sirit PRIVATE /EHsc /bigobj)
  target_link_libraries(tlou_uwp_probe PRIVATE tlou_sirit)
  endif()
  target_compile_definitions(tlou_uwp_probe PRIVATE TLOU_ORIGINAL_SIRIT=1)
endif()

set(TLOU_RENDERER_CORE_DIR "" CACHE PATH "Original renderer core prebuilt archives")
if(TLOU_RENDERER_CORE_DIR)
  if(NOT TLOU_FULL_COMPILER_DIR)
    message(FATAL_ERROR "Original device probe requires full compiler support")
  endif()
  foreach(lib tlou_renderer_device_probe.lib tlou_renderer_core.lib)
    if(NOT EXISTS "${TLOU_RENDERER_CORE_DIR}/${lib}")
      message(FATAL_ERROR "Missing original device library: ${lib}")
    endif()
    target_link_libraries(tlou_uwp_probe PRIVATE "${TLOU_RENDERER_CORE_DIR}/${lib}")
  endforeach()
  target_compile_definitions(tlou_uwp_probe PRIVATE TLOU_ORIGINAL_DEVICE_PROBE=1)
  target_link_options(tlou_uwp_probe PRIVATE /OPT:REF /OPT:ICF)
endif()
