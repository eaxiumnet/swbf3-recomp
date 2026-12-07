# SWBF3 static recompilation: builds the wiikit-generated C++ (build/recomp,
# never committed) against wiikit's runtime (third_party/wiikit/runtime).
#
#   linkcheck  every recompiled function + dispatch table + wiikit_core +
#              wiikit_stub (no hardware). This is milestone M0.
#   wiiboot    the full runtime (OS, GX, IOS, audio, video). Only when SDL3 is
#              found (-DCMAKE_PREFIX_PATH=<SDL3>); target of M1.
cmake_minimum_required(VERSION 3.20)
project(swbf3_recomp CXX)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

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
  if(WIN32)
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
              ${_rt}/video.cpp ${_rt}/gxshader.cpp ${_rt}/gxtex.cpp)
  target_include_directories(wiikit_hw PUBLIC ${_rt})
  target_link_libraries(wiikit_hw PUBLIC SDL3::SDL3)
  if(NOT MSVC)
    # -g: host stacks in gdb when a boot hangs. -O2 for the runtime (the GX
    # decoder and texture hashing run on the game thread): the generated code
    # stays at the build type's -O1 (its size makes -O2 slow to build)
    target_compile_options(wiikit_hw PRIVATE -g -O2)
    target_compile_options(wiikit_core PRIVATE -g -O2)
  endif()
  add_executable(wiiboot ${_rt}/wiiboot.cpp ${CMAKE_CURRENT_SOURCE_DIR}/src/swbf3_layer.cpp
               ${CMAKE_CURRENT_SOURCE_DIR}/src/swbf3_audio.cpp)
  target_link_libraries(wiiboot wiikit_core wiikit_hw recomp)
  if(WIN32)
    target_link_libraries(wiiboot winmm)
    add_custom_command(TARGET wiiboot POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different
                       $<TARGET_FILE:SDL3::SDL3> $<TARGET_FILE_DIR:wiiboot>)
  endif()
else()
  message(STATUS "SDL3 not found: building linkcheck only (M0); wiiboot needs SDL3 (M1)")
endif()
