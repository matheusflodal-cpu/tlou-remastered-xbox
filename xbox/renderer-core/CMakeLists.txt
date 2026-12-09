# Isolated compile gate: original renderer code, not a runnable Xbox renderer.
cmake_minimum_required(VERSION 3.24)
project(tlou_xbox_renderer_core LANGUAGES C CXX)
if(NOT WIN32 OR NOT CMAKE_CXX_COMPILER_ID STREQUAL "Clang" OR NOT CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC")
    message(FATAL_ERROR "Use native x64 clang-cl with the VS developer environment")
endif()
get_filename_component(ROOT "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
set(GPU "${ROOT}/gow3_pc/gpu")
set(DEPS "${ROOT}/out")
set(TLOU_CORE_VULKAN_HEADERS "${DEPS}/vulkan-headers" CACHE PATH "Renderer core Vulkan headers")
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_MSVC_RUNTIME_LIBRARY MultiThreadedDLL)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
# Compile the original draw/pipeline/synchronization and resource metadata path.
# Keep the window, presentation, full rasterizer, caches and HLE link gate separate.
set(SOURCES
    amdgpu/regs.cpp
    amdgpu/pixel_format.cpp
    amdgpu/tiling.cpp
    renderer_vulkan/liverpool_to_vk.cpp
    renderer_vulkan/vk_common.cpp
    renderer_vulkan/vk_barrier_tracker.cpp
    renderer_vulkan/vk_driver_pipeline_cache.cpp
    renderer_vulkan/vk_shader_util.cpp
    renderer_vulkan/vk_instance.cpp
    renderer_vulkan/vk_platform.cpp
    renderer_vulkan/vk_pipeline_common.cpp
    renderer_vulkan/vk_graphics_pipeline.cpp
    renderer_vulkan/vk_compute_pipeline.cpp
    renderer_vulkan/vk_pipeline_cache.cpp
    renderer_vulkan/vk_pipeline_serialization.cpp
    renderer_vulkan/vk_scheduler.cpp
    renderer_vulkan/vk_gpu_profiler.cpp
    renderer_vulkan/vk_semaphore.cpp
    renderer_vulkan/vk_resource_pool.cpp
    # Compile the original cache implementation before linking its guest/runtime
    # dependencies; the validated diagnostic does not instantiate these caches.
    buffer_cache/buffer.cpp
    buffer_cache/buffer_cache.cpp
    buffer_cache/fault_manager.cpp
    renderer_vulkan/vk_runtime.cpp
    renderer_vulkan/vk_staging_buffer_pool.cpp
    texture_cache/image.cpp
    texture_cache/aliasing.cpp
    texture_cache/texture_cache.cpp
    texture_cache/tile_manager.cpp
    texture_cache/blit_helper.cpp
    texture_cache/host_compatibility.cpp
    texture_cache/image_info.cpp
    texture_cache/image_view.cpp
    texture_cache/sampler.cpp
    cache_storage.cpp
    blob_pack.cpp)
list(TRANSFORM SOURCES PREPEND "${GPU}/shadps4/video_core/")
# Original numeric format conversion helpers used by liverpool_to_vk and pixel formats.
list(APPEND SOURCES
    "${GPU}/shadps4/common/number_utils.cpp"
    "${GPU}/shim/common/slot_vector_pages.cpp"
    "${GPU}/shim/gow3_copy.cpp")
# The isolated Runtime diagnostic has no scene-resolution proxy module.
set_source_files_properties(
    "${GPU}/shadps4/video_core/renderer_vulkan/vk_runtime.cpp"
    PROPERTIES COMPILE_DEFINITIONS TLOU_RENDERER_CORE_DIAGNOSTIC=1)
list(LENGTH SOURCES SOURCE_COUNT)
message(STATUS "Original renderer compile gate: ${SOURCE_COUNT} translation units")
# Use the exact original miniz submodule revision, including its generated export header.
set(BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(BUILD_FUZZERS OFF CACHE BOOL "" FORCE)
set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
set(INSTALL_PROJECT OFF CACHE BOOL "" FORCE)
add_subdirectory("${DEPS}/renderer-miniz" "${CMAKE_BINARY_DIR}/miniz" EXCLUDE_FROM_ALL)
target_compile_definitions(miniz PRIVATE WINAPI_FAMILY=WINAPI_FAMILY_APP _CRT_SECURE_NO_WARNINGS)
add_library(tlou_renderer_core STATIC ${SOURCES})
target_link_libraries(tlou_renderer_core PRIVATE miniz)
target_include_directories(tlou_renderer_core PRIVATE
    "${GPU}/shim" "${GPU}/shadps4"
    "${DEPS}/probe-shaders"
    "${GPU}/third_party/gcn/include" "${GPU}/third_party/half/include"
    "${GPU}/third_party/xess"
    "${GPU}/third_party/imgui" "${GPU}/third_party/imgui/backends"
    "${DEPS}/renderer-fmt/include" "${DEPS}/renderer-magic-enum/include"
    "${DEPS}/renderer-boost/include" "${DEPS}/robin-map/include"
    "${DEPS}/renderer-xbyak" "${DEPS}/renderer-zydis/include"
    "${DEPS}/renderer-zycore/include" "${DEPS}/renderer-xxhash"
    "${TLOU_CORE_VULKAN_HEADERS}/include" "${DEPS}/renderer-vma/include"
    "${DEPS}/renderer-sdl/include"
    "${GPU}/third_party/sirit/include"
    "${GPU}/third_party/sirit/externals/SPIRV-Headers/include")
target_compile_definitions(tlou_renderer_core PRIVATE
    TLOU_UWP=1 WINAPI_FAMILY=WINAPI_FAMILY_APP NOMINMAX WIN32_LEAN_AND_MEAN
    _CRT_SECURE_NO_WARNINGS FMT_HEADER_ONLY BOOST_ASIO_STANDALONE
    # Boost.Asio's own Windows App backend avoids desktop-only TerminateThread.
    BOOST_ASIO_WINDOWS_APP=1
    ZYDIS_STATIC_BUILD ZYCORE_STATIC_BUILD NDEBUG)
target_compile_options(tlou_renderer_core PRIVATE
    /EHsc /bigobj /Zc:__cplusplus /clang:-fconstexpr-steps=10000000
    /FIoptional /FIbit /FIcstring
    "/FI${ROOT}/xbox/renderer-compiler/compat.h")

# Real executable link gate for the UWP device/VMA path. This is intentionally
# not executed on the hosted desktop runner: it requires a packaged ICD.
set(renderer_probe_tests
    TLOU_SCHEDULER_LINK_TEST=1
    TLOU_DESCRIPTOR_LINK_TEST=1
    TLOU_BUFFER_LINK_TEST=1
    TLOU_STAGING_LINK_TEST=1
    TLOU_RUNTIME_LINK_TEST=1)
add_executable(tlou_renderer_device_link_test device_link_test.cpp)
get_target_property(renderer_includes tlou_renderer_core INCLUDE_DIRECTORIES)
get_target_property(renderer_definitions tlou_renderer_core COMPILE_DEFINITIONS)
get_target_property(renderer_options tlou_renderer_core COMPILE_OPTIONS)
target_include_directories(tlou_renderer_device_link_test PRIVATE ${renderer_includes})
target_compile_definitions(tlou_renderer_device_link_test PRIVATE ${renderer_definitions} ${renderer_probe_tests})
target_include_directories(tlou_renderer_device_link_test PRIVATE "${DEPS}/probe-shaders")
target_compile_options(tlou_renderer_device_link_test PRIVATE ${renderer_options} /Gy)
target_compile_options(tlou_renderer_core PRIVATE /Gy)
target_link_options(tlou_renderer_device_link_test PRIVATE /OPT:REF /OPT:ICF)
target_link_libraries(tlou_renderer_device_link_test PRIVATE tlou_renderer_core WindowsApp)

# Same test compiled as a C-ABI entry for the existing UWP diagnostic host.
add_library(tlou_renderer_device_probe STATIC device_link_test.cpp)
target_include_directories(tlou_renderer_device_probe PRIVATE ${renderer_includes})
target_compile_definitions(tlou_renderer_device_probe PRIVATE ${renderer_definitions} TLOU_PACKAGED_DEVICE_TEST=1 ${renderer_probe_tests})
target_include_directories(tlou_renderer_device_probe PRIVATE "${DEPS}/probe-shaders")
target_compile_options(tlou_renderer_device_probe PRIVATE ${renderer_options} /Gy)
