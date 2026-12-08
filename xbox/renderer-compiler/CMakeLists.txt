# Compile the complete original shader recompiler as a native x64 static archive.
# Deliberately separate from the known-good UWP probe until the complete compiler
# can be linked and its resource walker / fault hooks adapted safely.
cmake_minimum_required(VERSION 3.24)
project(tlou_xbox_shader_compiler LANGUAGES C CXX)
if(NOT WIN32 OR NOT CMAKE_CXX_COMPILER_ID STREQUAL "Clang" OR NOT CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC")
    message(FATAL_ERROR "Use native x64 clang-cl with the VS developer environment")
endif()
get_filename_component(ROOT "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
set(GPU "${ROOT}/gow3_pc/gpu")
set(DEPS "${ROOT}/out")
set(SIRIT "${GPU}/third_party/sirit")
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreadedDLL")
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
foreach(header
    "${DEPS}/renderer-fmt/include/fmt/format.h"
    "${DEPS}/renderer-magic-enum/include/magic_enum/magic_enum.hpp"
    "${DEPS}/renderer-boost/include/boost/container/small_vector.hpp"
    "${DEPS}/renderer-xbyak/xbyak/xbyak.h"
    "${DEPS}/renderer-zydis/include/Zydis/Zydis.h"
    "${DEPS}/renderer-zycore/include/Zycore/Types.h"
    "${DEPS}/renderer-xxhash/xxhash.h"
    "${SIRIT}/include/sirit/sirit.h"
    "${SIRIT}/externals/SPIRV-Headers/include/spirv/unified1/spirv.hpp11")
    if(NOT EXISTS "${header}")
        message(FATAL_ERROR "Missing compiler dependency: ${header}")
    endif()
endforeach()
file(GLOB_RECURSE COMPILER_SOURCES CONFIGURE_DEPENDS "${GPU}/shadps4/shader_recompiler/*.cpp")
file(GLOB SIRIT_SOURCES CONFIGURE_DEPENDS "${SIRIT}/src/instructions/*.cpp")
list(LENGTH COMPILER_SOURCES SOURCE_COUNT)
message(STATUS "Original shader compiler translation units: ${SOURCE_COUNT}")
if(SOURCE_COUNT LESS 50)
    message(FATAL_ERROR "Incomplete original shader compiler source tree")
endif()
add_library(tlou_shader_compiler STATIC
    ${COMPILER_SOURCES}
    "${GPU}/shadps4/video_core/amdgpu/pixel_format.cpp"
    "${SIRIT}/src/sirit.cpp" ${SIRIT_SOURCES})
target_include_directories(tlou_shader_compiler PRIVATE
    "${GPU}/shim" "${GPU}/shadps4"
    "${GPU}/third_party/gcn/include" "${GPU}/third_party/half/include"
    "${DEPS}/renderer-fmt/include" "${DEPS}/renderer-magic-enum/include"
    "${DEPS}/renderer-boost/include" "${DEPS}/robin-map/include"
    "${DEPS}/renderer-xbyak" "${DEPS}/renderer-zydis/include"
    "${DEPS}/renderer-zycore/include" "${DEPS}/renderer-xxhash"
    "${DEPS}/vulkan-headers/include" "${SIRIT}/include" "${SIRIT}/src"
    "${SIRIT}/externals/SPIRV-Headers/include")
target_compile_definitions(tlou_shader_compiler PRIVATE
    TLOU_UWP=1 WINAPI_FAMILY=WINAPI_FAMILY_APP NOMINMAX WIN32_LEAN_AND_MEAN
    _CRT_SECURE_NO_WARNINGS FMT_HEADER_ONLY BOOST_ASIO_STANDALONE ZYDIS_STATIC_BUILD ZYCORE_STATIC_BUILD NDEBUG)
target_compile_options(tlou_shader_compiler PRIVATE
    /EHsc /bigobj /Zc:__cplusplus /clang:-fconstexpr-steps=10000000
    /FIoptional /FIbit /FIcstring
    "/FI${CMAKE_CURRENT_LIST_DIR}/compat.h")

# Hosted Windows link gate. The compiler archive retains UWP API-family
# definitions; the test executable uses the original desktop IO and path
# implementations solely to enumerate/link dependencies on a Windows runner.
# It is never packaged or treated as proof of Xbox API compatibility.
set(ZYAN_ZYCORE_PATH "${DEPS}/renderer-zycore" CACHE PATH "" FORCE)
foreach(flag ZYDIS_BUILD_SHARED_LIB ZYDIS_BUILD_EXAMPLES ZYDIS_BUILD_TOOLS
    ZYDIS_BUILD_TESTS ZYDIS_BUILD_MAN ZYDIS_BUILD_DOXYGEN ZYCORE_BUILD_SHARED_LIB
    ZYCORE_BUILD_EXAMPLES ZYCORE_BUILD_TESTS)
    set(${flag} OFF CACHE BOOL "" FORCE)
endforeach()
add_subdirectory("${DEPS}/renderer-zydis" "${CMAKE_BINARY_DIR}/zydis" EXCLUDE_FROM_ALL)
add_executable(tlou_shader_link_test
    "${CMAKE_CURRENT_LIST_DIR}/link_test.cpp"
    "${GPU}/shadps4/common/decoder.cpp"
    "${GPU}/shadps4/common/signal_context.cpp"
    "${GPU}/shadps4/common/io_file.cpp"
    "${GPU}/shadps4/common/ntapi.cpp"
    "${GPU}/shadps4/common/error.cpp"
    "${GPU}/shadps4/common/path_util.cpp"
    "${GPU}/shim/gow3_movie.cpp")
get_target_property(compiler_includes tlou_shader_compiler INCLUDE_DIRECTORIES)
target_include_directories(tlou_shader_link_test PRIVATE ${compiler_includes})
target_compile_definitions(tlou_shader_link_test PRIVATE
    NOMINMAX WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS FMT_HEADER_ONLY
    ZYDIS_STATIC_BUILD ZYCORE_STATIC_BUILD NDEBUG TLOU_HOSTED_SDK_HAS_APC_FLAGS=1 TLOU_HOSTED_COMPILER_TEST=1)
target_compile_options(tlou_shader_link_test PRIVATE
    /EHsc /bigobj /Zc:__cplusplus /clang:-fconstexpr-steps=10000000
    /FIoptional /FIbit /FIcstring
    "/FI${CMAKE_CURRENT_LIST_DIR}/compat.h")
# Xbyak compiled with the app API family uses VirtualProtectFromApp,
# supplied by WindowsApp. The hosted IOFile uses CreateFileMappingW.
# Keep the hosted-only desktop support libraries for this execution gate.
target_link_libraries(tlou_shader_link_test PRIVATE tlou_shader_compiler Zydis ntdll WindowsApp)

option(TLOU_BUILD_UWP_PROBE_SUPPORT "Build support archive for packaged compiler diagnostic" OFF)
if(TLOU_BUILD_UWP_PROBE_SUPPORT)
    target_compile_definitions(tlou_shader_compiler PRIVATE TLOU_UWP_COMPILER_PROBE=1)
    add_library(tlou_shader_probe_support STATIC
        "${CMAKE_CURRENT_LIST_DIR}/uwp_test.cpp"
        "${GPU}/shadps4/common/decoder.cpp"
        "${GPU}/shadps4/common/signal_context.cpp"
        "${GPU}/shadps4/common/io_file.cpp"
        "${GPU}/shadps4/common/error.cpp"
        "${GPU}/shim/gow3_movie.cpp")
    target_include_directories(tlou_shader_probe_support PRIVATE ${compiler_includes})
    target_compile_definitions(tlou_shader_probe_support PRIVATE
        TLOU_UWP=1 TLOU_UWP_COMPILER_PROBE=1 WINAPI_FAMILY=WINAPI_FAMILY_APP
        NOMINMAX WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS FMT_HEADER_ONLY
        ZYDIS_STATIC_BUILD ZYCORE_STATIC_BUILD NDEBUG)
    target_compile_options(tlou_shader_probe_support PRIVATE
        /EHsc /bigobj /Zc:__cplusplus /clang:-fconstexpr-steps=10000000
        /FIoptional /FIbit /FIcstring "/FI${CMAKE_CURRENT_LIST_DIR}/compat.h")
    target_link_libraries(tlou_shader_probe_support PRIVATE Zydis)
endif()
