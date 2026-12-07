# SWBF3 static recompilation: builds the wiikit-generated C++ (build/recomp,
# never committed) against wiikit's runtime (third_party/wiikit/runtime).
#
#   linkcheck  every recompiled function + dispatch table + wiikit_core +
#              wiikit_stub (no hardware). This is milestone M0.
#   wiiboot    the full runtime (OS, GX, IOS, audio, video). Only when SDL3 is
#              found (-DCMAKE_PREFIX_PATH=<SDL3>); target of M1.
cmake_minimum_required(VERSION 3.20)
project(swbf3_recomp C CXX)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Optimisation of everything (docs/perf.md): the build type's own flags come first, so these win. Release alone
# gave -O1 here before; SWBF3_OPT=-O1 reproduces that. SWBF3_LTO=ON adds -flto (needs gcc-ar/gcc-ranlib as
# CMAKE_AR/CMAKE_RANLIB, and drops -mbig-obj, which the LTO plugin cannot read).
set(SWBF3_OPT "-O3" CACHE STRING "optimisation flag for all targets")
option(SWBF3_LTO "link-time optimisation (gcc)" OFF)
# SWBF3_PGO=gen: instrumented build (set SWBF3_PGO_DUMP=<s> when running: the profile is written then, since the
# runtime ends with _Exit); then reconfigure the SAME build folder with SWBF3_PGO=use (the .gcda sit by the objects).
set(SWBF3_PGO "" CACHE STRING "gen | use | empty")
if(NOT MSVC)
  add_compile_options(${SWBF3_OPT})
  if(SWBF3_PGO STREQUAL "gen")
    add_compile_options(-fprofile-generate)
    add_link_options(-fprofile-generate)
    add_compile_definitions(SWBF3_PGO_GEN)
  elseif(SWBF3_PGO STREQUAL "use")
    add_compile_options(-fprofile-use -fprofile-correction -Wno-missing-profile)
    add_compile_definitions(SWBF3_PGO_GEN)   # same source as the gen build, or the profile does not match
    add_link_options(-fprofile-generate)   # only for libgcov (__gcov_dump)
  endif()
  if(SWBF3_LTO)
    add_compile_options(-flto=auto)
    add_link_options(-flto=auto)
  endif()
endif()

set(SWBF3_GEN_DIR "${CMAKE_CURRENT_SOURCE_DIR}/build/recomp" CACHE PATH "wiikit recompiler output")
set(WIIKIT_RUNTIME "${CMAKE_CURRENT_SOURCE_DIR}/third_party/wiikit/runtime")
# MEM2 size (wiikit mem.h; the console has 64 MiB)
set(SWBF3_MEM2_SIZE "0x10000000" CACHE STRING "emulated MEM2 bytes")
add_compile_definitions(WIIKIT_MEM2_SIZE=${SWBF3_MEM2_SIZE}u)

if(NOT EXISTS "${SWBF3_GEN_DIR}/funcs.h")
  message(FATAL_ERROR "No generated code in ${SWBF3_GEN_DIR}: run tools/recomp_swbf3.py first")
endif()

file(GLOB SWBF3_GEN_SRCS CONFIGURE_DEPENDS "${SWBF3_GEN_DIR}/recomp_*.cpp")
add_library(recomp STATIC ${SWBF3_GEN_SRCS}
  "${SWBF3_GEN_DIR}/table.cpp" "${SWBF3_GEN_DIR}/hooks.cpp" "${SWBF3_GEN_DIR}/rso.cpp")
target_include_directories(recomp PUBLIC "${WIIKIT_RUNTIME}" "${SWBF3_GEN_DIR}")
if(MSVC)
  target_compile_options(recomp PRIVATE /bigobj /wd4102 /wd4101)
else()
  target_compile_options(recomp PRIVATE -Wno-unused-label -Wno-unused-variable)
  if(WIN32 AND NOT SWBF3_LTO)
    target_compile_options(recomp PRIVATE -Wa,-mbig-obj)
  endif()
endif()

add_library(wiikit_core OBJECT ${WIIKIT_RUNTIME}/core.cpp ${WIIKIT_RUNTIME}/mem.cpp ${WIIKIT_RUNTIME}/rso.cpp)
add_library(wiikit_stub OBJECT ${WIIKIT_RUNTIME}/services_stub.cpp)
foreach(t wiikit_core wiikit_stub)
  target_include_directories(${t} PUBLIC ${WIIKIT_RUNTIME})
endforeach()

add_executable(linkcheck ${WIIKIT_RUNTIME}/linkcheck.cpp)
target_link_libraries(linkcheck wiikit_core wiikit_stub recomp)

find_package(SDL3 CONFIG QUIET)
if(SDL3_FOUND)
  set(_rt ${WIIKIT_RUNTIME})
  add_library(wiikit_hw OBJECT ${_rt}/os.cpp ${_rt}/hw.cpp ${_rt}/gx.cpp ${_rt}/ios.cpp ${_rt}/sysconf.cpp
              ${_rt}/disc.cpp ${_rt}/boot.cpp ${_rt}/wpad.cpp ${_rt}/ax.cpp ${_rt}/audio.cpp
              ${_rt}/gxshader.cpp ${_rt}/gxtex.cpp
              # the renderer: wiikit's video.cpp split into a frontend and backends (docs/renderer_plan.md)
              src/render/video.cpp src/render/video_gl.cpp)
  target_include_directories(wiikit_hw PUBLIC ${_rt})
  target_include_directories(wiikit_hw PRIVATE src/render)   # gx.cpp includes gx_mesh.inc (P5)
  target_link_libraries(wiikit_hw PUBLIC SDL3::SDL3)
  if(NOT MSVC)
    # -g: host stacks in gdb when a boot hangs. -O2 for the runtime (the GX
    # decoder and texture hashing run on the game thread): the generated code
    # stays at the build type's -O1 (its size makes -O2 slow to build)
    target_compile_options(wiikit_hw PRIVATE -g -O2)
    target_compile_options(wiikit_core PRIVATE -g -O2)
  endif()
  # The Vulkan backend (docs/renderer_plan.md): NVRHI, glslang and Vulkan-Headers in deps/
  # (tools/get_render_deps.sh). NVRHI's D3D12 backend does not build with MinGW (its
  # d3d12.h methods that return structs), so D3D12 is off here.
  set(_deps ${CMAKE_CURRENT_SOURCE_DIR}/deps)
  if(EXISTS ${_deps}/nvrhi/CMakeLists.txt AND EXISTS ${_deps}/glslang/CMakeLists.txt AND EXISTS ${_deps}/Vulkan-Headers/CMakeLists.txt)
    set(NVRHI_WITH_DX12 OFF CACHE BOOL "" FORCE)
    set(NVRHI_WITH_VALIDATION OFF CACHE BOOL "" FORCE)
    set(NVRHI_INSTALL OFF CACHE BOOL "" FORCE)
    set(NVRHI_FETCH_VULKAN_HEADERS OFF CACHE BOOL "" FORCE)
    set(ENABLE_OPT OFF CACHE BOOL "" FORCE)
    set(ENABLE_HLSL OFF CACHE BOOL "" FORCE)
    set(ENABLE_GLSLANG_BINARIES OFF CACHE BOOL "" FORCE)
    set(GLSLANG_TESTS OFF CACHE BOOL "" FORCE)
    set(GLSLANG_ENABLE_INSTALL OFF CACHE BOOL "" FORCE)
    add_subdirectory(${_deps}/Vulkan-Headers ${CMAKE_BINARY_DIR}/deps/Vulkan-Headers EXCLUDE_FROM_ALL)
    add_subdirectory(${_deps}/nvrhi ${CMAKE_BINARY_DIR}/deps/nvrhi EXCLUDE_FROM_ALL)
    add_subdirectory(${_deps}/glslang ${CMAKE_BINARY_DIR}/deps/glslang EXCLUDE_FROM_ALL)
    target_sources(wiikit_hw PRIVATE src/render/video_vk.cpp)
    target_compile_definitions(wiikit_hw PRIVATE SWBF3_VULKAN=1)
    target_link_libraries(wiikit_hw PUBLIC nvrhi_vk nvrhi glslang glslang-default-resource-limits SPIRV Vulkan::Headers)
    message(STATUS "renderer: Vulkan backend on")
    # AMD FSR (R3): the FidelityFX SDK's ffx API headers (MIT) and its signed Vulkan DLLs (AMD's
    # binary licence, Kits/FidelityFX/docs/license.md), fetched by tools/get_render_deps.sh;
    # loaded at run time, copied next to wiiboot
    set(_ffx ${_deps}/FidelityFX-SDK/Kits/FidelityFX)
    if(EXISTS ${_ffx}/api/include/ffx_api.h AND EXISTS ${_ffx}/signedbin/amd_fidelityfx_loader_vk.dll)
      target_include_directories(wiikit_hw PRIVATE ${_ffx}/api/include ${_ffx}/upscalers/include)
      target_compile_definitions(wiikit_hw PRIVATE SWBF3_FFX=1)
      set(SWBF3_FFX_DLLS ${_ffx}/signedbin/amd_fidelityfx_loader_vk.dll ${_ffx}/signedbin/amd_fidelityfx_upscaler_vk.dll)
      message(STATUS "renderer: FSR on")
    else()
      message(STATUS "renderer: FSR off (run tools/get_render_deps.sh)")
    endif()
  else()
    message(STATUS "renderer: Vulkan backend off (run tools/get_render_deps.sh)")
  endif()
  add_executable(wiiboot ${_rt}/wiiboot.cpp ${CMAKE_CURRENT_SOURCE_DIR}/src/swbf3_layer.cpp
               ${CMAKE_CURRENT_SOURCE_DIR}/src/swbf3_audio.cpp ${CMAKE_CURRENT_SOURCE_DIR}/src/p5_native.cpp)
  target_link_libraries(wiiboot wiikit_core wiikit_hw recomp)
  if(WIN32)
    target_link_libraries(wiiboot winmm)
    add_custom_command(TARGET wiiboot POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different
                       $<TARGET_FILE:SDL3::SDL3> $<TARGET_FILE_DIR:wiiboot>)
    if(SWBF3_FFX_DLLS)
      add_custom_command(TARGET wiiboot POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different
                         ${SWBF3_FFX_DLLS} $<TARGET_FILE_DIR:wiiboot>)
    endif()
  endif()
else()
  message(STATUS "SDL3 not found: building linkcheck only (M0); wiiboot needs SDL3 (M1)")
endif()
